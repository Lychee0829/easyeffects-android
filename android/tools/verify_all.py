#!/usr/bin/env python3
"""Quiet on-device smoke test: enable each effect alone through the HAL at media volume 1,
play the app's 440/660 Hz test tone, and read the HAL's input/output RMS log line."""
import json, os, re, struct, subprocess, sys, time, wave, math

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
os.chdir(ROOT)
ADB = ".tools/platform-tools/adb"
ENV = dict(os.environ)
ENV["HOME"] = os.path.join(ROOT, ".tools/home")
TMP = os.path.join(ROOT, ".tools/tmp")
os.makedirs(TMP, exist_ok=True)
STATE_LOCAL = os.path.join(TMP, "verify_state.json")
STATE_DEV = "/data/local/tmp/easyeffects/state.json"
IR_DEV = "/data/local/tmp/easyeffects/ir.wav"

meta = json.load(open("android/app/assets/metadata.json"))["effects"]
by_id = {e["id"]: e for e in meta}
order = [e["id"] for e in meta]

def run(args, inp=None, check=False):
    r = subprocess.run(args, env=ENV, capture_output=True, text=True, input=inp)
    if check and r.returncode != 0:
        raise SystemExit(f"command failed: {args}\n{r.stderr}")
    return r.stdout

# ---------- IR wav (mono, 48 kHz, 128 samples, simple decaying noise)
ir = os.path.join(TMP, "ir.wav")
with wave.open(ir, "wb") as w:
    w.setnchannels(1); w.setsampwidth(2); w.setframerate(48000)
    frames = []
    for i in range(128):
        frames.append(struct.pack("<h", int(12000 * math.exp(-i / 24.0) * (1 if i == 0 else (0.5 if i % 2 else -0.5)))))
    w.writeframes(b"".join(frames))
run([ADB, "push", ir, IR_DEV], check=True)
run([ADB, "shell", "chmod 644 " + IR_DEV], check=True)

def set_never_active(state, p):
    # keep the state safe: an effect that might otherwise silence is not used for gain
    pass

def overrides(eid, P):
    """Make params non-neutral where needed so the effect demonstrably processes."""
    if "inputGain" in P:
        P["inputGain"] = 30.0
    if eid == "equalizer":
        # pick the band whose default frequency is nearest 500 Hz
        best, bestd = None, 1e9
        for p in by_id[eid]["params"]:
            k = p["key"]
            if k.startswith("band") and k.endswith("Frequency"):
                idx = k[len("band"):-len("Frequency")]
                if idx.isdigit():
                    d = abs(p["def"] - 500.0)
                    if d < bestd:
                        best, bestd = idx, d
        P[f"band{best}Frequency"] = 500.0
        P[f"band{best}Gain"] = 12.0
    elif eid == "filter":
        P["type"] = 0.0; P["mode"] = 0.0; P["frequency"] = 500.0
    elif eid == "compressor":
        P["makeup"] = 30.0; P["threshold"] = -60.0
    elif eid == "gate":
        P["makeup"] = 30.0
    elif eid == "expander":
        P["makeup"] = 30.0; P["threshold"] = -60.0
    elif eid == "limiter":
        P["threshold"] = -48.0
    elif eid == "maximizer":
        P["threshold"] = -30.0
    elif eid == "bass_enhancer":
        P["amount"] = 12.0
    elif eid == "bass_loudness":
        pass
    elif eid == "exciter":
        P["amount"] = 12.0
    elif eid == "crystalizer":
        for i in range(13):
            P[f"intensityBand{i}"] = 12.0
    elif eid == "deesser":
        P["threshold"] = -50.0; P["ratio"] = 20.0
    elif eid == "delay":
        P["timeL"] = 300.0; P["timeR"] = 300.0
    elif eid == "reverb":
        P["amount"] = 0.0; P["dry"] = -6.0
    elif eid == "pitch_shift":
        P["semitones"] = 12.0
    elif eid == "autotune":
        P["correction"] = 1.0
    elif eid == "crusher":
        P["bitReduction"] = 1.0; P["sampleReduction"] = 10.0
    elif eid == "stereo_tools":
        P["mutel"] = 1.0
    elif eid == "loudness":
        P["mode"] = 0.0; P["volume"] = 0.0
    elif eid == "voice_suppressor":
        P["correlation"] = 1.0
    elif eid == "multiband_compressor":
        pass
    elif eid == "multiband_gate":
        pass

def build_state(target):
    fx = {}
    for e in meta:
        eid = e["id"]
        P = {p["key"]: p["def"] for p in e["params"]}
        if eid == target:
            overrides(eid, P)
        texts = {t: "" for t in (e.get("textParams") or [])}
        if eid == target and eid == "convolver":
            texts["kernelName"] = IR_DEV
        fx[eid] = {"enabled": eid == target, "bypass": False, "params": P, "texts": texts}
    return {"order": order, "effects": fx}

results = []
for eid in order:
    state = build_state(eid)
    with open(STATE_LOCAL, "w") as f:
        json.dump(state, f)
    run([ADB, "push", STATE_LOCAL, STATE_DEV], check=True)
    run([ADB, "shell", "cmd media_session volume --stream 3 --set 1"], check=False)
    run([ADB, "shell", "am force-stop com.lychee0829.easyeffects"], check=False)
    # A SAF picker left on top of the app task would receive the launch instead of MainActivity.
    run([ADB, "shell", "am force-stop com.google.android.documentsui"], check=False)
    run([ADB, "logcat", "-c"], check=False)
    run([ADB, "shell", "am start -n com.lychee0829.easyeffects/.MainActivity --ez test_tone true"], check=False)
    time.sleep(4.3)
    log = run([ADB, "logcat", "-d", "-v", "time"])
    proc = [l for l in log.splitlines() if "EasyEffectsHAL" in l and "processed rms" in l]
    created = [l for l in log.splitlines() if "EasyEffectsHAL" in l and "created effect" in l]
    last = proc[-1] if proc else ""
    m = re.search(r"in=([0-9.]+) out=([0-9.]+)", last)
    if m:
        i, o = float(m.group(1)), float(m.group(2))
        ratio = o / i if i > 0 else 0.0
    else:
        i = o = None; ratio = None
    results.append({"id": eid, "in": i, "out": o, "ratio": ratio,
                    "processed": bool(proc), "created": bool(created), "line": last.strip()})
    print(f"{eid:22s} created={bool(created)} processed={bool(proc)} in={i} out={o} ratio={ratio if ratio is None else round(ratio, 3)}", flush=True)

# leave everything disabled at the end
state = build_state("__none__")
with open(STATE_LOCAL, "w") as f:
    json.dump(state, f)
run([ADB, "push", STATE_LOCAL, STATE_DEV], check=True)
json.dump(results, open(os.path.join(TMP, "verify_all_results.json"), "w"), indent=1)
bad = [r for r in results if not r["processed"] or not r["created"]]
print("SUMMARY: %d/%d created+processed; bad=%s" % (len(results) - len(bad), len(results), [r["id"] for r in bad]))
sys.exit(0 if not bad else 1)
