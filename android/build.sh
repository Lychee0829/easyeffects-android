#!/usr/bin/env bash
# Build all EasyEffects Android artifacts:
#   1. host DSP engine + tests (plus the HAL simulation test)
#   2. regenerated app metadata asset
#   3. AudioEffect HAL libraries: arm64-v8a (build-android) and
#      armeabi-v7a (build-android32; LG G8's audio HAL service is 32-bit)
#   4. signed control app APK
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
TOOLS="$ROOT/.tools"
SDK="$TOOLS/android-sdk"
NDK="$SDK/ndk/27.2.12479018"
BT="$SDK/build-tools/34.0.0"
PLATFORM_JAR="$SDK/platforms/android-34/android.jar"
export JAVA_HOME="$TOOLS/jdk17"
export PATH="$JAVA_HOME/bin:$BT:$PATH"

for p in "$NDK" "$BT" "$PLATFORM_JAR" "$JAVA_HOME/bin/javac"; do
    if [ ! -e "$p" ]; then
        echo "missing toolchain path: $p" >&2
        echo "run .tools/bootstrap.sh (or fetch SDK/NDK) first" >&2
        exit 1
    fi
done

echo "== 1/4 host engine + tests"
cmake -S "$ROOT/android/native" -B "$ROOT/android/build-host" -DEE_BUILD_TESTS=ON >/dev/null
cmake --build "$ROOT/android/build-host" -j"$(nproc)" >/dev/null
ctest --test-dir "$ROOT/android/build-host" --output-on-failure

echo "== 2/4 HAL host simulation test"
cmake -S "$ROOT/android/fx" -B "$ROOT/android/build-fx-host" -DEE_BUILD_HAL_TESTS=ON >/dev/null
cmake --build "$ROOT/android/build-fx-host" -j"$(nproc)" >/dev/null
mkdir -p "$ROOT/android/build-fx-host/testtmp"
cat > "$ROOT/android/build-fx-host/testtmp/state.json" <<'EOF'
{
  "order": ["equalizer"],
  "effects": {
    "equalizer": {
      "enabled": true,
      "bypass": false,
      "params": {"numBands": 1, "band0Gain": 6.0, "band0Frequency": 1000.0, "band0Q": 1.0}
    }
  }
}
EOF
EE_STATE_FILE="$ROOT/android/build-fx-host/testtmp/state.json" \
    "$ROOT/android/build-fx-host/ee_hal_test"

echo "== metadata asset"
"$ROOT/android/build-host/ee_meta" > "$ROOT/android/app/assets/metadata.json"

echo "== 3/4 HAL (arm64-v8a)"
cmake -S "$ROOT/android/fx" -B "$ROOT/android/build-android" \
    -DCMAKE_TOOLCHAIN_FILE="$NDK/build/cmake/android.toolchain.cmake" \
    -DANDROID_ABI=arm64-v8a \
    -DANDROID_PLATFORM=android-31 \
    -DANDROID_STL=c++_static \
    -DEE_BUILD_TESTS=OFF \
    -DEE_BUILD_HAL_TESTS=OFF >/dev/null
cmake --build "$ROOT/android/build-android" --target easyeffects_hal -j"$(nproc)" >/dev/null
HAL="$ROOT/android/build-android/libeasyeffects_hal.so"
if [ ! -f "$HAL" ]; then
    echo "HAL library was not produced: $HAL" >&2
    exit 1
fi
echo "   $HAL"

echo "== 3b/4 HAL (armeabi-v7a)"
cmake -S "$ROOT/android/fx" -B "$ROOT/android/build-android32" \
    -DCMAKE_TOOLCHAIN_FILE="$NDK/build/cmake/android.toolchain.cmake" \
    -DANDROID_ABI=armeabi-v7a \
    -DANDROID_PLATFORM=android-31 \
    -DANDROID_STL=c++_static \
    -DEE_BUILD_TESTS=OFF \
    -DEE_BUILD_HAL_TESTS=OFF >/dev/null
cmake --build "$ROOT/android/build-android32" --target easyeffects_hal -j"$(nproc)" >/dev/null
HAL32="$ROOT/android/build-android32/libeasyeffects_hal.so"
if [ ! -f "$HAL32" ]; then
    echo "HAL32 library was not produced: $HAL32" >&2
    exit 1
fi
echo "   $HAL32"

echo "== 4/4 APK (Gradle + Android Gradle Plugin)"
APP="$ROOT/android/app"
BUILD="$ROOT/android/build-app"
GRADLE="$TOOLS/gradle/gradle-8.7/bin/gradle"
export GRADLE_USER_HOME="$TOOLS/gradle-home"
export ANDROID_HOME="$SDK"
export ANDROID_SDK_ROOT="$SDK"
export ANDROID_USER_HOME="$TOOLS/android-home"
mkdir -p "$GRADLE_USER_HOME" "$TOOLS/home" "$TOOLS/android-home"
if [ ! -x "$GRADLE" ]; then
    echo "gradle not found at $GRADLE (set up .tools/gradle/gradle-8.7)" >&2
    exit 1
fi
KEYSTORE="$TOOLS/keys/debug.keystore"
if [ ! -f "$KEYSTORE" ]; then
    mkdir -p "$TOOLS/keys"
    "$JAVA_HOME/bin/keytool" -genkeypair -keystore "$KEYSTORE" \
        -storepass android -keypass android -alias androiddebugkey \
        -keyalg RSA -keysize 2048 -validity 10000 \
        -dname "CN=Android Debug,O=Android,C=US" >/dev/null 2>&1
fi
# The Gradle/AGP project lives in android/app (settings.gradle + build.gradle),
# with the debug keystore wired into both build types. Once the dependency cache
# in .tools/gradle-home is populated the build runs with --offline; set
# GRADLE_ONLINE=1 to force a networked build (e.g. after changing dependencies).
GRADLE_ARGS=(assembleRelease --no-daemon --console=plain --project-dir "$APP")
if [ -d "$GRADLE_USER_HOME/caches/modules-2/files-2.1/com.android.tools.build/gradle" ] \
        && [ "${GRADLE_ONLINE:-0}" != 1 ]; then
    GRADLE_ARGS+=(--offline)
fi
# Gradle reads/writes $HOME for a few user-level files; keep that inside .tools.
HOME="$TOOLS/home" "$GRADLE" "${GRADLE_ARGS[@]}"
GRADLE_APK="$APP/build/outputs/apk/release/easyeffects-release.apk"
if [ ! -f "$GRADLE_APK" ]; then
    echo "Gradle did not produce $GRADLE_APK" >&2
    exit 1
fi
rm -rf "$BUILD"
mkdir -p "$BUILD"
cp -f "$GRADLE_APK" "$BUILD/easyeffects.apk"
"$BT/apksigner" verify "$BUILD/easyeffects.apk"
echo "   $BUILD/easyeffects.apk"
echo "build complete."
