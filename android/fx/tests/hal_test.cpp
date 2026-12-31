// Host-side test of the legacy AudioEffect HAL using the same call sequence
// AudioFlinger uses (descriptor -> create -> set_config -> init -> enable ->
// process). Verifies JSON state updates, float/int16 buffers and the
// ACCUMULATE access mode convention.
#include "ae_abi.h"
#include "ee_uuids.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

extern "C" audio_effect_library_t AELI;

namespace {

int gFailures = 0;

void check(bool cond, const char* what) {
    if (!cond) {
        ++gFailures;
        std::fprintf(stderr, "FAIL: %s\n", what);
    } else {
        std::fprintf(stderr, "ok: %s\n", what);
    }
}

std::string statePath;

// Tiny mono 16-bit 48 kHz WAV containing a single impulse (used by convolver).
void writeImpulseWav(const std::string& path) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (f == nullptr) {
        std::perror("wav");
        std::exit(1);
    }
    const uint32_t frames = 64;
    const uint32_t dataBytes = frames * 2;
    auto w32 = [&](uint32_t v) { std::fwrite(&v, 4, 1, f); };
    auto w16 = [&](uint16_t v) { std::fwrite(&v, 2, 1, f); };
    std::fwrite("RIFF", 1, 4, f);
    w32(36 + dataBytes);
    std::fwrite("WAVE", 1, 4, f);
    std::fwrite("fmt ", 1, 4, f);
    w32(16);
    w16(1);
    w16(1);
    w32(48000);
    w32(48000 * 2);
    w16(2);
    w16(16);
    std::fwrite("data", 1, 4, f);
    w32(dataBytes);
    for (uint32_t i = 0; i < frames; ++i) {
        const int16_t v = (i == 0) ? 16384 : 0;
        std::fwrite(&v, 2, 1, f);
    }
    std::fclose(f);
}

void writeState(const std::string& json) {
    FILE* f = std::fopen(statePath.c_str(), "wb");
    if (f == nullptr) {
        std::perror("state");
        std::exit(1);
    }
    std::fwrite(json.data(), 1, json.size(), f);
    std::fclose(f);
}

const ee_hal::UuidDef* findDef(const char* id) {
    for (int i = 0; i < ee_hal::kUuidDefCount; ++i) {
        if (std::strcmp(ee_hal::kUuidDefs[i].id, id) == 0) return &ee_hal::kUuidDefs[i];
    }
    return nullptr;
}

effect_config_t makeConfig(int fmt, uint8_t accessMode, uint32_t frames) {
    effect_config_t cfg{};
    cfg.inputCfg.samplingRate = 48000;
    cfg.outputCfg.samplingRate = 48000;
    cfg.inputCfg.channels = 3;  // stereo
    cfg.outputCfg.channels = 3;
    cfg.inputCfg.format = static_cast<uint8_t>(fmt);
    cfg.outputCfg.format = static_cast<uint8_t>(fmt);
    cfg.inputCfg.accessMode = EFFECT_BUFFER_ACCESS_WRITE;
    cfg.outputCfg.accessMode = accessMode;
    cfg.inputCfg.buffer.frameCount = frames;
    cfg.outputCfg.buffer.frameCount = frames;
    return cfg;
}

int32_t sendSetConfig(effect_handle_t h, const effect_config_t& cfg) {
    int32_t status = -12345;
    uint32_t replySize = sizeof(status);
    const int32_t ret = (*h)->command(h, EFFECT_CMD_SET_CONFIG, sizeof(cfg), const_cast<effect_config_t*>(&cfg),
                                      &replySize, &status);
    check(ret == 0, "SET_CONFIG command return 0");
    return status;
}

int32_t sendStatusCmd(effect_handle_t h, uint32_t cmd) {
    int32_t status = -12345;
    uint32_t replySize = sizeof(status);
    const int32_t ret = (*h)->command(h, cmd, 0, nullptr, &replySize, &status);
    check(ret == 0 && replySize == sizeof(status) && status == 0, "status command ok");
    (void)cmd;
    return ret;
}

double rms(const std::vector<float>& v, size_t from, size_t to) {
    double acc = 0.0;
    for (size_t i = from; i < to; ++i) acc += static_cast<double>(v[i]) * v[i];
    return std::sqrt(acc / static_cast<double>(to - from));
}

const char* kStateEqOn = R"({
  "order": ["equalizer"],
  "effects": {
    "equalizer": {
      "enabled": true,
      "bypass": false,
      "params": {"numBands": 1, "band0Gain": 6.0, "band0Frequency": 1000.0, "band0Q": 1.0}
    }
  }
})";

const char* kStateEqOffCompressorOn = R"({
  "order": ["equalizer", "compressor"],
  "effects": {
    "equalizer": {"enabled": false, "params": {"numBands": 1, "band0Gain": 6.0, "band0Frequency": 1000.0, "band0Q": 1.0}},
    "compressor": {"enabled": true}
  }
})";

const char* kStateEqOff = R"({
  "order": ["equalizer", "compressor"],
  "effects": {
    "equalizer": {"enabled": false, "params": {"numBands": 1, "band0Gain": 6.0, "band0Frequency": 1000.0, "band0Q": 1.0}},
    "compressor": {"enabled": false}
  }
})";

void processSineFloat(effect_handle_t h, uint8_t accessMode, bool accumulateInput, double* ratioOut,
                      double amp = 0.25) {
    const uint32_t frames = 480;
    effect_config_t cfg = makeConfig(AE_AUDIO_FORMAT_PCM_FLOAT, accessMode, frames);
    check(sendSetConfig(h, cfg) == 0, "set_config float accepted");
    sendStatusCmd(h, EFFECT_CMD_INIT);
    sendStatusCmd(h, EFFECT_CMD_ENABLE);

    std::vector<float> in(frames * 2), out(frames * 2);
    std::vector<float> tailIn, tailOut;
    const double pi = 3.14159265358979323846;
    size_t phase = 0;
    for (int block = 0; block < 12; ++block) {
        for (uint32_t i = 0; i < frames; ++i) {
            const float s = static_cast<float>(amp) * static_cast<float>(std::sin(2.0 * pi * 1000.0 * static_cast<double>(phase + i) / 48000.0));
            in[2 * i] = s;
            in[2 * i + 1] = s;
        }
        phase += frames;
        if (accumulateInput) {
            std::memcpy(out.data(), in.data(), in.size() * sizeof(float));
        } else {
            std::fill(out.begin(), out.end(), 0.0F);
        }
        audio_buffer_t ib{}, ob{};
        ib.frameCount = frames;
        ib.f32 = in.data();
        ob.frameCount = frames;
        ob.f32 = out.data();
        check((*h)->process(h, &ib, &ob) == 0, "process ok");
        if (block >= 6) {
            for (uint32_t i = 0; i < frames; ++i) {
                tailIn.push_back(in[2 * i]);
                tailOut.push_back(out[2 * i]);
            }
        }
    }
    *ratioOut = rms(tailOut, 0, tailOut.size()) / rms(tailIn, 0, tailIn.size());
}

}  // namespace

int main() {
    statePath = "/tmp/ee_hal_state_test.json";
    setenv("EE_STATE_FILE", statePath.c_str(), 1);
    writeState(kStateEqOn);

    const ee_hal::UuidDef* master = findDef("master");
    const ee_hal::UuidDef* eqDef = findDef("equalizer");
    check(master != nullptr && eqDef != nullptr, "uuid defs present");

    effect_descriptor_t desc{};
    check(AELI.get_descriptor(&master->uuid, &desc) == 0, "master descriptor found");
    check(desc.flags == (EFFECT_FLAG_TYPE_INSERT | EFFECT_FLAG_INSERT_LAST), "descriptor flags insert|last");
    check(std::strcmp(desc.name, "EasyEffects DSP") == 0, "master name");
    effect_uuid_t unknown{};
    unknown.timeLow = 0xdeadbeef;
    check(AELI.get_descriptor(&unknown, &desc) == -ENOENT, "unknown uuid -> -ENOENT");
    check(AELI.get_descriptor(nullptr, &desc) == -EINVAL, "null uuid -> -EINVAL");

    effect_handle_t masterHandle = nullptr;
    check(AELI.create_effect(&master->uuid, 1, 2, &masterHandle) == 0 && masterHandle != nullptr,
          "create master effect");

    double ratio = 0.0;
    processSineFloat(masterHandle, EFFECT_BUFFER_ACCESS_WRITE, false, &ratio);
    std::fprintf(stderr, "EQ +6 dB ratio = %.4f (expected ~2.0)\n", ratio);
    check(ratio > 1.85 && ratio < 2.15, "float WRITE equalizer gain +6 dB");

    processSineFloat(masterHandle, EFFECT_BUFFER_ACCESS_ACCUMULATE, true, &ratio);
    std::fprintf(stderr, "EQ ACCUMULATE ratio = %.4f (expected ~3.0)\n", ratio);
    check(ratio > 2.8 && ratio < 3.2, "float ACCUMULATE adds processed signal");

    // int16 path.
    {
        const uint32_t frames = 480;
        effect_config_t cfg = makeConfig(AE_AUDIO_FORMAT_PCM_16_BIT, EFFECT_BUFFER_ACCESS_WRITE, frames);
        check(sendSetConfig(masterHandle, cfg) == 0, "set_config int16 accepted");
        sendStatusCmd(masterHandle, EFFECT_CMD_INIT);
        sendStatusCmd(masterHandle, EFFECT_CMD_ENABLE);
        std::vector<int16_t> in(frames * 2), out(frames * 2);
        std::vector<double> tailIn, tailOut;
        const double pi = 3.14159265358979323846;
        size_t phase = 0;
        for (int block = 0; block < 12; ++block) {
            for (uint32_t i = 0; i < frames; ++i) {
                const int16_t s = static_cast<int16_t>(8000.0 * std::sin(2.0 * pi * 1000.0 * static_cast<double>(phase + i) / 48000.0));
                in[2 * i] = s;
                in[2 * i + 1] = s;
            }
            phase += frames;
            std::fill(out.begin(), out.end(), 0);
            audio_buffer_t ib{}, ob{};
            ib.frameCount = frames;
            ib.s16 = in.data();
            ob.frameCount = frames;
            ob.s16 = out.data();
            check((*masterHandle)->process(masterHandle, &ib, &ob) == 0, "int16 process ok");
            if (block >= 6) {
                for (uint32_t i = 0; i < frames; ++i) {
                    tailIn.push_back(in[2 * i]);
                    tailOut.push_back(out[2 * i]);
                }
            }
        }
        double inAcc = 0.0, outAcc = 0.0;
        for (size_t i = 0; i < tailIn.size(); ++i) {
            inAcc += tailIn[i] * tailIn[i];
            outAcc += tailOut[i] * tailOut[i];
        }
        const double r = std::sqrt(outAcc / inAcc);
        std::fprintf(stderr, "int16 ratio = %.4f (expected ~2.0)\n", r);
        check(r > 1.85 && r < 2.15, "int16 equalizer gain +6 dB");
    }

    // Single-effect instance: equalizer is disabled in the state file but the
    // dedicated equalizer effect must still process.
    {
        writeState(kStateEqOffCompressorOn);
        std::this_thread::sleep_for(std::chrono::milliseconds(450));
        effect_handle_t eqHandle = nullptr;
        check(AELI.create_effect(&eqDef->uuid, 1, 2, &eqHandle) == 0 && eqHandle != nullptr,
              "create equalizer effect");
        double eqRatio = 0.0;
        processSineFloat(eqHandle, EFFECT_BUFFER_ACCESS_WRITE, false, &eqRatio);
        std::fprintf(stderr, "single equalizer ratio = %.4f (expected ~2.0)\n", eqRatio);
        check(eqRatio > 1.85 && eqRatio < 2.15, "single-effect instance forces target enabled");
        check(AELI.release_effect(eqHandle) == 0, "release equalizer effect");
    }

    // Master chain follows state file order/enable flags: equalizer disabled
    // so gain must be ~1.
    {
        writeState(kStateEqOff);
        std::this_thread::sleep_for(std::chrono::milliseconds(450));
        double masterRatio = 0.0;
        processSineFloat(masterHandle, EFFECT_BUFFER_ACCESS_WRITE, false, &masterRatio);
        std::fprintf(stderr, "master with eq disabled ratio = %.4f (expected ~1.0)\n", masterRatio);
        check(masterRatio > 0.95 && masterRatio < 1.05, "master respects enabled=false");
    }

    // Master loudness compensation: a preset preamp (-12 dB input gain on the
    // enabled equalizer) is made up at the output, so a low-level tone keeps
    // the dry loudness.
    {
        const char* kStateComp = R"({
  "order": ["equalizer"],
  "effects": {
    "equalizer": {"enabled": true, "params": {"inputGain": -12.0, "numBands": 1,
      "band0Gain": 0.0, "band0Frequency": 1000.0, "band0Q": 1.0}}
  }
})";
        writeState(kStateComp);
        std::this_thread::sleep_for(std::chrono::milliseconds(450));
        double ratio = 0.0;
        processSineFloat(masterHandle, EFFECT_BUFFER_ACCESS_WRITE, false, &ratio, 0.1);
        std::fprintf(stderr, "loudness compensation ratio = %.4f (expected ~1.0, dry was 0.25)\n", ratio);
        check(ratio > 0.94 && ratio < 1.06, "master compensates static preamp attenuation");
    }

    // A bypassed effect must neither attenuate nor trigger compensation.
    {
        const char* kStateBypassed = R"({
  "order": ["equalizer"],
  "effects": {
    "equalizer": {"enabled": true, "bypass": true, "params": {"inputGain": -12.0, "numBands": 1,
      "band0Gain": 0.0, "band0Frequency": 1000.0, "band0Q": 1.0}}
  }
})";
        writeState(kStateBypassed);
        std::this_thread::sleep_for(std::chrono::milliseconds(450));
        double ratio = 0.0;
        processSineFloat(masterHandle, EFFECT_BUFFER_ACCESS_WRITE, false, &ratio, 0.1);
        std::fprintf(stderr, "bypassed effect ratio = %.4f (expected ~1.0)\n", ratio);
        check(ratio > 0.95 && ratio < 1.05, "bypassed effect gets no loudness compensation");
    }

    // Safety limiter: even with a +12 dB net boost, tone peaks stay below the
    // ceiling instead of clipping.
    {
        const char* kStateBoost = R"({
  "order": ["equalizer"],
  "effects": {
    "equalizer": {"enabled": true, "bypass": false, "params": {"inputGain": 12.0, "numBands": 1,
      "band0Gain": 0.0, "band0Frequency": 1000.0, "band0Q": 1.0}}
  }
})";
        writeState(kStateBoost);
        std::this_thread::sleep_for(std::chrono::milliseconds(450));
        double ratio = 0.0;
        processSineFloat(masterHandle, EFFECT_BUFFER_ACCESS_WRITE, false, &ratio, 0.25);
        std::fprintf(stderr, "safety limiter ratio = %.4f (boost 3.98, ceiling 0.97 -> ~3.88)\n", ratio);
        check(ratio > 3.70 && ratio < 3.95, "master safety limiter caps boosted peaks");
    }

    // Every effect enabled at its default parameters (the dedicated-effect
    // instances AudioFlinger may create for each UUID, as well as the master
    // chain). Must stay finite and audible.
    {
        const std::string irPath = "/tmp/ee_hal_test_ir.wav";
        writeImpulseWav(irPath);
        std::string json = "{\"order\":[";
        bool first = true;
        for (int i = 0; i < ee_hal::kUuidDefCount; ++i) {
            if (std::strcmp(ee_hal::kUuidDefs[i].id, "master") == 0) continue;
            if (!first) json += ",";
            first = false;
            json += "\"";
            json += ee_hal::kUuidDefs[i].id;
            json += "\"";
        }
        json += "],\"effects\":{";
        first = true;
        for (int i = 0; i < ee_hal::kUuidDefCount; ++i) {
            if (std::strcmp(ee_hal::kUuidDefs[i].id, "master") == 0) continue;
            if (!first) json += ",";
            first = false;
            json += "\"";
            json += ee_hal::kUuidDefs[i].id;
            if (std::strcmp(ee_hal::kUuidDefs[i].id, "convolver") == 0) {
                // Without an impulse response the convolver (dry=-100 dB by
                // default) legitimately outputs silence, so give it one.
                json += "\":{\"enabled\":true,\"texts\":{\"kernelName\":\"" + irPath + "\"}}";
            } else {
                json += "\":{\"enabled\":true}";
            }
        }
        json += "}}";
        writeState(json);
        std::this_thread::sleep_for(std::chrono::milliseconds(450));

        const uint32_t frames = 480;
        effect_config_t cfg = makeConfig(AE_AUDIO_FORMAT_PCM_FLOAT, EFFECT_BUFFER_ACCESS_WRITE, frames);
        check(sendSetConfig(masterHandle, cfg) == 0, "all-effects set_config accepted");
        sendStatusCmd(masterHandle, EFFECT_CMD_INIT);
        sendStatusCmd(masterHandle, EFFECT_CMD_ENABLE);
        std::vector<float> in(frames * 2), out(frames * 2);
        const double pi = 3.14159265358979323846;
        size_t phase = 0;
        bool finite = true;
        bool nonzero = false;
        for (int block = 0; block < 40; ++block) {
            for (uint32_t i = 0; i < frames; ++i) {
                // Different L/R content so a centre-channel voice suppressor
                // cannot legitimately erase the whole signal.
                in[2 * i] = 0.2F * static_cast<float>(
                    std::sin(2.0 * pi * 440.0 * static_cast<double>(phase + i) / 48000.0));
                in[2 * i + 1] = 0.2F * static_cast<float>(
                    std::sin(2.0 * pi * 660.0 * static_cast<double>(phase + i) / 48000.0));
            }
            phase += frames;
            std::fill(out.begin(), out.end(), 0.0F);
            audio_buffer_t ib{}, ob{};
            ib.frameCount = frames;
            ib.f32 = in.data();
            ob.frameCount = frames;
            ob.f32 = out.data();
            check((*masterHandle)->process(masterHandle, &ib, &ob) == 0, "all-effects process ok");
            for (float v : out) {
                if (!std::isfinite(v)) finite = false;
                // Adaptive effects (gate/expander/noise removers) may need a
                // few blocks to settle; judge audibility on the tail.
                if (block >= 20 && std::fabs(v) > 1e-6F) nonzero = true;
            }
        }
        check(finite, "all 32 effects enabled -> finite output");
        check(nonzero, "all 32 effects enabled -> non-silent output");
    }

    check(AELI.release_effect(masterHandle) == 0, "release master effect");
    std::fprintf(stderr, gFailures == 0 ? "All HAL tests passed.\n" : "%d HAL test(s) failed.\n", gFailures);
    return gFailures == 0 ? 0 : 1;
}
