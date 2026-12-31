#!/usr/bin/env bash
# Deploy the EasyEffects system effects to a rooted Android device over ADB.
#
#   ./android/deploy.sh [--magisk] [--skip-build]
#
# What it does (the device must be connected with USB debugging authorized
# and `su` available):
#   1. pushes the HAL library and a default state file to /data/local/tmp/easyeffects
#   2. reads the vendor audio_effects.xml, merges the EasyEffects library /
#      effects / postprocess entries, pushes it back and bind-mounts it over
#      the vendor file (the vendor file itself is never modified)
#   3. restarts audioserver so the XML and the HAL library are reloaded
#   4. installs the control app (easyeffects.apk)
#   5. with --magisk, also installs a tiny Magisk module so the bind mount is
#      restored on every boot
#
# Set ADB=/path/to/adb to use a different adb binary.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
TOOLS="$ROOT/.tools"
ADB="${ADB:-$TOOLS/platform-tools/adb}"
HAL64="$ROOT/android/build-android/libeasyeffects_hal.so"
HAL32="$ROOT/android/build-android32/libeasyeffects_hal.so"
APK="$ROOT/android/build-app/easyeffects.apk"
META="$ROOT/android/app/assets/metadata.json"
UUIDS="$ROOT/android/fx/src/ee_uuids.h"
MERGE="$ROOT/android/tools/merge_audio_effects.py"
DEPLOY="$ROOT/android/build-deploy"
REMOTE_DIR="/data/local/tmp/easyeffects"
XML_CANDIDATES="/vendor/etc/audio_effects.xml /odm/etc/audio_effects.xml /system/etc/audio_effects.xml /product/etc/audio_effects.xml /system_ext/etc/audio_effects.xml"
STREAMS="music,ring,alarm,notification,voice_call"
WITH_MAGISK=0
SKIP_BUILD=0
for arg in "$@"; do
    case "$arg" in
        --magisk) WITH_MAGISK=1 ;;
        --skip-build) SKIP_BUILD=1 ;;
        -h|--help) sed -n '2,22p' "$0"; exit 0 ;;
        *) echo "unknown argument: $arg" >&2; exit 2 ;;
    esac
done

# adb keeps its state in $HOME; the login home may be read-only on this host.
export HOME="$TOOLS/home"
mkdir -p "$HOME"

if [ ! -x "$ADB" ]; then
    echo "adb not found at $ADB (set ADB=...)" >&2
    exit 1
fi
adb() { "$ADB" "$@"; }

if [ ! -f "$HAL64" ] || [ ! -f "$HAL32" ] || [ ! -f "$APK" ]; then
    if [ "$SKIP_BUILD" = 1 ]; then
        echo "missing one of $HAL64 / $HAL32 / $APK" >&2
        exit 1
    fi
    echo "== building artifacts first"
    "$ROOT/android/build.sh"
fi

echo "== waiting for a device"
adb start-server >/dev/null 2>&1 || true
adb wait-for-device
STATE=$(adb devices | awk 'NR>1 && $2=="device"{print $1":"$2}' | head -n1)
if [ -z "$STATE" ]; then
    echo "no authorized ADB device. Enable USB debugging, unlock the phone and accept the RSA prompt." >&2
    adb devices >&2
    exit 1
fi
SERIAL=${STATE%%:*}
echo "   device: $SERIAL ($(adb get-state))"
MODEL=$(adb shell getprop ro.product.model | tr -d '\r')
REL=$(adb shell getprop ro.build.version.release | tr -d '\r')
echo "   model: $MODEL, Android $REL"
if ! adb shell "su -c id" | grep -q 'uid=0'; then
    echo "root shell (su) is not available on this device" >&2
    exit 1
fi
echo "   root shell OK"
GOT=$(adb shell getenforce | tr -d '\r')
if [ "$GOT" != "Permissive" ]; then
    echo "   SELinux is $GOT; switching to Permissive so audioserver may dlopen the HAL"
    adb shell "su -c 'setenforce 0'" || true
    GOT2=$(adb shell getenforce | tr -d '\r')
    if [ "$GOT2" != "Permissive" ]; then
        echo "could not switch SELinux to Permissive (now $GOT2); the HAL may still work, continuing" >&2
    fi
fi

echo "== detecting the effect HAL architecture"
# On Android 12 the process that parses audio_effects.xml and dlopens the effect
# libraries is the audio HAL service (not audioserver). Its bitness decides which
# soundfx directory is searched and which of our two libraries is needed.
HAL_BITS=$(adb shell "su -c 'pid=\$(pidof android.hardware.audio.service 2>/dev/null); if [ -n \"\$pid\" ] && grep -q \"/lib64/\" /proc/\$pid/maps 2>/dev/null; then echo 64; else echo 32; fi'" | tr -d '\r' | head -n1)
if [ "$HAL_BITS" = "64" ]; then
    HAL="$HAL64"
    SFX_DIR="/vendor/lib64/soundfx"
else
    HAL="$HAL32"
    SFX_DIR="/vendor/lib/soundfx"
fi
if ! adb shell "su -c 'test -d $SFX_DIR && echo ok'" | grep -q ok; then
    echo "soundfx directory $SFX_DIR not found on device" >&2
    exit 1
fi
echo "   audio HAL is ${HAL_BITS}-bit, using $SFX_DIR"

echo "== locating audio_effects.xml"
XMLPATH=$(adb shell "su -c 'for f in $XML_CANDIDATES; do [ -f \$f ] && echo \$f && break; done'" | tr -d '\r' | head -n1)
if [ -z "$XMLPATH" ]; then
    echo "no audio_effects.xml found in: $XML_CANDIDATES" >&2
    echo "this device may use the legacy audio_effects.conf; inspect /vendor/etc and adapt deploy.sh" >&2
    exit 1
fi
echo "   xml: $XMLPATH"

mkdir -p "$DEPLOY"
adb shell "mkdir -p $REMOTE_DIR/presets" >/dev/null
echo "== pulling and merging the audio effects config"
adb exec-out "su -c 'cat $XMLPATH'" > "$DEPLOY/audio_effects_orig.xml"
if ! grep -q audio_effects_conf "$DEPLOY/audio_effects_orig.xml"; then
    echo "failed to read $XMLPATH" >&2
    exit 1
fi
adb shell "su -c 'cp -f $XMLPATH $REMOTE_DIR/audio_effects_orig.xml'" >/dev/null 2>&1 || true
python3 "$MERGE" "$DEPLOY/audio_effects_orig.xml" "$DEPLOY/audio_effects_merged.xml" \
    --uuids "$UUIDS" --streams "$STREAMS"

echo "== generating the default state (all effects off)"
python3 - "$META" "$DEPLOY/state_default.json" <<'PY'
import json, sys
meta = json.load(open(sys.argv[1], encoding="utf-8"))
effs = meta["effects"]
order = [e["id"] for e in effs]
out = {"order": order, "effects": {}}
for e in effs:
    params = {}
    for p in e.get("params", []):
        kind, d = p.get("kind", "float"), p.get("def", 0.0)
        if kind == "bool":
            params[p["key"]] = bool(d >= 0.5)
        elif kind in ("int", "enum"):
            params[p["key"]] = int(round(d))
        else:
            params[p["key"]] = d
    texts = {t: "" for t in e.get("textParams", [])}
    out["effects"][e["id"]] = {"enabled": False, "bypass": False, "params": params, "texts": texts}
json.dump(out, open(sys.argv[2], "w", encoding="utf-8"), separators=(",", ":"))
PY

echo "== pushing files"
adb push "$HAL" "$REMOTE_DIR/libeasyeffects_hal.so" >/dev/null
adb push "$DEPLOY/audio_effects_merged.xml" "$REMOTE_DIR/audio_effects.xml" >/dev/null
HASSTATE=$( (adb shell "su -c 'test -f $REMOTE_DIR/state.json && echo yes'" || true) | tr -d '\r')
if [ "$HASSTATE" != "yes" ]; then
    adb push "$DEPLOY/state_default.json" "$REMOTE_DIR/state.json" >/dev/null
    echo "   pushed default state.json"
else
    echo "   keeping existing state.json"
fi
# /data/local/tmp is 0771 root:shell on Android; audioserver (other) must be
# able to traverse it to dlopen the HAL library and read state.json.
adb shell "su -c 'chmod 755 $REMOTE_DIR; chmod 755 $REMOTE_DIR/presets; chmod 644 $REMOTE_DIR/libeasyeffects_hal.so $REMOTE_DIR/audio_effects.xml $REMOTE_DIR/state.json'"
# Live meter values written by the HAL (running as audioserver): the file must
# already exist with write permission for "other", the directory stays 0755.
adb shell "su -c 'echo {} > $REMOTE_DIR/meters.json && chmod 666 $REMOTE_DIR/meters.json'"

echo "== bind-mounting the merged XML"
# A file bind-mount cannot be stacked over itself on this kernel (ENOENT), so
# drop any previous EasyEffects binds before mounting the fresh files.
adb shell "su -c 'umount -l $XMLPATH 2>/dev/null; umount -l $SFX_DIR 2>/dev/null; true'" || true
adb shell "su -c 'mount -o bind $REMOTE_DIR/audio_effects.xml $XMLPATH'"
if ! adb shell "su -c 'grep -q easyeffects_master $XMLPATH && echo ok'" | grep -q ok; then
    echo "bind mount did not take effect" >&2
    exit 1
fi
echo "   mounted over $XMLPATH"

echo "== bind-mounting the soundfx directory with the EasyEffects HAL"
# /vendor is read-only, so a new library cannot simply be created there. Build a
# complete copy of the vendor soundfx directory (plus our library) under
# /data/local/tmp and bind-mount that directory over the vendor one.
adb shell "su -c 'rm -rf $REMOTE_DIR/soundfx && mkdir -p $REMOTE_DIR/soundfx && cp -r -p $SFX_DIR/. $REMOTE_DIR/soundfx/ && cp -f $REMOTE_DIR/libeasyeffects_hal.so $REMOTE_DIR/soundfx/libeasyeffects_hal.so && chmod 755 $REMOTE_DIR/soundfx && chmod 644 $REMOTE_DIR/soundfx/* && mount -o bind $REMOTE_DIR/soundfx $SFX_DIR'"
if ! adb shell "su -c 'ls $SFX_DIR/libeasyeffects_hal.so >/dev/null 2>&1 && echo ok'" | grep -q ok; then
    echo "soundfx overlay did not take effect" >&2
    exit 1
fi
echo "   mounted over $SFX_DIR"

echo "== restarting audio HAL and audioserver"
# The audio HAL service reads audio_effects.xml and loads the effect libraries.
adb shell "su -c 'setprop ctl.restart vendor.audio-hal'" || true
sleep 2
adb shell "su -c 'setprop ctl.restart audioserver'" || true
sleep 3
adb shell "su -c 'dumpsys media.audio_flinger'" > "$DEPLOY/audio_flinger_dump.txt" 2>/dev/null || true
adb shell "su -c 'dumpsys media.audio_policy'" > "$DEPLOY/audio_policy_dump.txt" 2>/dev/null || true
if grep -qi easyeffects "$DEPLOY/audio_flinger_dump.txt" "$DEPLOY/audio_policy_dump.txt"; then
    echo "   EasyEffects shows up in the audio service dumps (see $DEPLOY/)"
else
    echo "   NOTE: easyeffects not seen yet in the dumps. After enabling an effect in the app,"
    echo "         check: adb shell su -c 'dumpsys media.audio_flinger | grep -i -C2 easyeffects'"
    echo "         and logcat: adb logcat -d -s EasyEffectsHAL"
fi
echo "   HAL log: adb logcat -d -s EasyEffectsHAL"

echo "== installing the control app"
if ! adb install -r "$APK" >/dev/null 2>&1; then
    adb push "$APK" "$REMOTE_DIR/easyeffects.apk" >/dev/null
    adb shell "su -c 'pm install -r $REMOTE_DIR/easyeffects.apk'"
fi
echo "   installed com.lychee0829.easyeffects"

if [ "$WITH_MAGISK" = 1 ]; then
    echo "== installing the Magisk boot module"
    MAG="$DEPLOY/magisk"
    mkdir -p "$MAG"
    cat > "$MAG/module.prop" <<EOF
id=easyeffects
name=EasyEffects System Effects
version=$(cat "$ROOT/VERSION" 2>/dev/null || echo 0.1.0)
versionCode=1
author=Lychee0829
description=Bind-mounts the EasyEffects audio_effects.xml and soundfx library overlay before the audio HAL starts, so the native DSP chain survives reboots. Files live in /data/local/tmp/easyeffects.
EOF
    cat > "$MAG/post-fs-data.sh" <<EOF
#!/system/bin/sh
# EasyEffects: mount the merged XML and the soundfx overlay before the audio HAL starts.
MODDIR=\${0%/*}
SRC=$REMOTE_DIR/audio_effects.xml
XML=$XMLPATH
SFX=$SFX_DIR
OVERLAY=$REMOTE_DIR/soundfx
chmod 755 $REMOTE_DIR $REMOTE_DIR/presets \$OVERLAY 2>/dev/null
chmod 644 $REMOTE_DIR/libeasyeffects_hal.so $REMOTE_DIR/audio_effects.xml $REMOTE_DIR/state.json \$OVERLAY/* 2>/dev/null
chmod 666 $REMOTE_DIR/meters.json 2>/dev/null
setenforce 0 2>/dev/null
for i in 1 2 3 4 5 6 7 8 9 10; do
    [ -f "\$SRC" ] && [ -f "\$XML" ] && [ -d "\$OVERLAY" ] && break
    sleep 0.5
done
if [ -f "\$SRC" ] && [ -f "\$XML" ]; then
    mount -o bind "\$SRC" "\$XML"
fi
if [ -d "\$OVERLAY" ] && [ -d "\$SFX" ]; then
    mount -o bind "\$OVERLAY" "\$SFX"
fi
EOF
    cat > "$MAG/service.sh" <<EOF
#!/system/bin/sh
# Fallback: if a bind mount was not in place at post-fs-data time, retry once.
MODDIR=\${0%/*}
SRC=$REMOTE_DIR/audio_effects.xml
XML=$XMLPATH
SFX=$SFX_DIR
OVERLAY=$REMOTE_DIR/soundfx
sleep 15
NEED=0
if [ -f "\$SRC" ] && [ -f "\$XML" ] && ! grep -q easyeffects_master "\$XML" 2>/dev/null; then
    mount -o bind "\$SRC" "\$XML"
    NEED=1
fi
if [ -d "\$OVERLAY" ] && [ -d "\$SFX" ] && ! grep -q " \$SFX " /proc/mounts 2>/dev/null; then
    mount -o bind "\$OVERLAY" "\$SFX"
    NEED=1
fi
if [ "\$NEED" = "1" ]; then
    setprop ctl.restart vendor.audio-hal
    sleep 2
    setprop ctl.restart audioserver
fi
EOF
    chmod +x "$MAG/post-fs-data.sh" "$MAG/service.sh"
    adb shell "mkdir -p $REMOTE_DIR/magisk" >/dev/null
    adb push "$MAG/." "$REMOTE_DIR/magisk/" >/dev/null
    adb shell "su -c 'mkdir -p /data/adb/modules/easyeffects && cp -f $REMOTE_DIR/magisk/module.prop $REMOTE_DIR/magisk/post-fs-data.sh $REMOTE_DIR/magisk/service.sh /data/adb/modules/easyeffects/ && chmod 644 /data/adb/modules/easyeffects/module.prop && chmod 755 /data/adb/modules/easyeffects/post-fs-data.sh /data/adb/modules/easyeffects/service.sh'"
    echo "   Magisk module installed (active after next reboot)"
fi

cat <<EOF

Deployment finished.
  * Open the EasyEffects app, enable the effects you want and tune them.
  * State file: adb shell su -c 'cat $REMOTE_DIR/state.json'
  * HAL log:    adb logcat -d -s EasyEffectsHAL
  * Meters:     adb shell cat $REMOTE_DIR/meters.json
  * Verify:     adb shell su -c 'dumpsys media.audio_flinger | grep -i -C2 easyeffects'
  * Re-run with --magisk to make the bind mount survive reboots.
EOF
