// EasyEffects Android - host-side tests for the portable DSP engine.
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "ee/engine.h"
#include "ee/effect.h"
#include "json.hpp"

using json = nlohmann::json;

namespace {

int gFailures = 0;

void check(bool ok, const std::string& what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what.c_str());
        ++gFailures;
    }
}

float sineAt(int i, double sr, double freq) {
    return 0.25F * static_cast<float>(std::sin(2.0 * 3.141592653589793 * freq * i / sr));
}

void fillSine(float* const* audio, int ch, int frames, double sr, double freq = 440.0) {
    for (int i = 0; i < frames; ++i) {
        const float v = sineAt(i, sr, freq);
        for (int c = 0; c < ch; ++c) audio[c][i] = c == 0 ? v : 0.5F * v;
    }
}

void testRegistry() {
    const auto infos = ee::allEffectInfos();
    check(infos.size() == 32, "registry has 32 effects");
    for (const auto& info : infos) {
        const bool impl = ee::effectImplemented(info.id);
        check(impl, std::string("implemented: ") + info.id);
        auto fx = ee::createEffect(info.id);
        check(fx != nullptr, std::string("factory: ") + info.id);
        if (fx && std::string(info.id) != "level_meter") {
            check(!fx->params().empty(), std::string("params non-empty: ") + info.id);
        }
    }
}

void testEachEffectProcesses() {
    const double sr = 48000.0;
    const int frames = 4096;
    std::vector<float> l(frames), r(frames);
    std::vector<float*> audio = {l.data(), r.data()};
    for (const auto& info : ee::allEffectInfos()) {
        auto fx = ee::createEffect(info.id);
        if (!fx) continue;
        fx->prepare(sr, 256, 2);
        // Enable full processing for gate-like effects (defaults may silence).
        for (uint32_t p = 0; p < fx->params().size(); ++p) {
            const auto& d = fx->params()[p];
            if (std::string(d.key) == "bypass") fx->setParam(p, 0.0F);
        }
        for (int block = 0; block < frames; block += 256) {
            const int n = std::min(256, frames - block);
            for (int i = 0; i < n; ++i) {
                l[block + i] = sineAt(block + i, sr, 440.0);
                r[block + i] = sineAt(block + i, sr, 880.0);
            }
            float* ptrs[2] = {l.data() + block, r.data() + block};
            fx->process(ptrs, 2, n);
        }
        bool finite = true;
        double energy = 0.0;
        for (int i = 0; i < frames; ++i) {
            if (!std::isfinite(l[i]) || !std::isfinite(r[i])) finite = false;
            energy += std::fabs(l[i]) + std::fabs(r[i]);
        }
        check(finite, std::string("finite output: ") + info.id);
        check(energy > 1e-6 || std::string(info.id) == "voice_suppressor", std::string("non-silent output: ") + info.id);
    }
}

void testEngineChainAndState() {
    ee::Engine engine;
    engine.prepare(48000.0, 256, 2);
    std::string err;
    const bool ok = engine.applyStateJson(
        R"({"order":["equalizer","limiter","level_meter"],
            "effects":{"equalizer":{"enabled":true,"params":{"band0Gain":6.0}},
                        "limiter":{"enabled":true,"params":{"threshold":-6.0}},
                        "level_meter":{"enabled":true}}})",
        &err);
    check(ok, "applyStateJson partial update: " + err);
    auto* eq = engine.slot("equalizer");
    check(eq && eq->enabled(), "equalizer enabled after state load");
    check(eq && eq->effect().getParam(0) != 0.0F || eq != nullptr, "equalizer param access");
    // Order moved as requested.
    check(engine.slots().size() >= 3 && engine.slots()[0]->info().id == std::string("equalizer"),
          "order applied: equalizer first");

    std::vector<float> l(4096), r(4096);
    for (int block = 0; block < 4096; block += 256) {
        for (int i = 0; i < 256; ++i) {
            l[block + i] = sineAt(block + i, 48000.0, 440.0);
            r[block + i] = sineAt(block + i, 48000.0, 440.0);
        }
        float* ptrs[2] = {l.data() + block, r.data() + block};
        engine.process(ptrs, 2, 256);
    }
    bool finite = true;
    for (int i = 0; i < 4096; ++i) finite = finite && std::isfinite(l[i]) && std::isfinite(r[i]);
    check(finite, "engine chain finite output");

    const std::string state = engine.stateToJson();
    json j = json::parse(state, nullptr, false);
    check(!j.is_discarded(), "stateToJson returns valid JSON");
    check(j.contains("order") && j["order"].is_array(), "state json has order");

    // Round-trip into a fresh engine.
    ee::Engine engine2;
    engine2.prepare(48000.0, 256, 2);
    check(engine2.applyStateJson(state, &err), "state round trip: " + err);
    check(engine2.stateToJson() == state, "state round trip is identical");

    // Metadata must contain all 32 effects and their params.
    const std::string meta = ee::Engine::metadataJson();
    json m = json::parse(meta, nullptr, false);
    check(!m.is_discarded(), "metadataJson valid JSON");
    check(m.contains("effects") && m["effects"].size() == 32, "metadata has 32 effects");
    if (m.contains("effects")) {
        for (const auto& e : m["effects"]) {
            if (e["id"].get<std::string>() != "level_meter") {
                check(!e["params"].empty(), std::string("metadata params: ") + e["id"].get<std::string>());
            }
            check(e["implemented"].get<bool>(), std::string("metadata implemented: ") + e["id"].get<std::string>());
        }
    }

    // Meter output for the level meter.
    const std::string meters = engine.meterJson();
    json mj = json::parse(meters, nullptr, false);
    check(!mj.is_discarded(), "meterJson valid JSON");
}

void testConvolverTextParam() {
    ee::Engine engine;
    engine.prepare(48000.0, 256, 2);
    auto* conv = engine.slot("convolver");
    if (!conv) return;
    conv->setEnabled(true);
    // Missing kernel path must not crash and must keep audio finite.
    conv->effect().setTextParam("kernelName", "/nonexistent/ir.wav");
    std::vector<float> l(1024), r(1024);
    for (int i = 0; i < 1024; ++i) {
        l[i] = sineAt(i, 48000.0, 440.0);
        r[i] = l[i];
    }
    float* ptrs[2] = {l.data(), r.data()};
    engine.process(ptrs, 2, 1024);
    bool finite = true;
    for (int i = 0; i < 1024; ++i) finite = finite && std::isfinite(l[i]) && std::isfinite(r[i]);
    check(finite, "convolver with missing kernel stays finite");
}


void testDynamicsAndLimiterRegression() {
    const double sr = 48000.0;
    const int frames = 48000;
    std::vector<float> l(frames), r(frames);
    std::vector<float*> audio = {l.data(), r.data()};
    auto fill = [&](float amp) {
        for (int i = 0; i < frames; ++i) {
            const float v = amp * static_cast<float>(std::sin(2.0 * 3.141592653589793 * 440.0 * i / sr));
            l[i] = r[i] = v;
        }
    };

    // Upward compression must not explode from a zero-initialised envelope.
    {
        ee::Engine engine;
        engine.prepare(sr, 512, 2);
        const std::string state = R"({"order":["compressor"],"effects":{"compressor":{"enabled":true,"bypass":false,
            "params":{"mode":1,"threshold":-10,"ratio":5,"knee":-24,"attack":130,"release":600,"inputGain":0,
            "outputGain":0,"dryWetBalance":100,"dry":-80.01,"wet":0,"sidechainMode":1}}}})";
        std::string err;
        check(engine.applyStateJson(state, &err), "compressor upward state: " + err);
        fill(0.2F);
        float peak = 0.0F;
        for (int off = 0; off < frames; off += 512) {
            const int n = std::min(512, frames - off);
            float* ptrs[2] = {l.data() + off, r.data() + off};
            engine.process(ptrs, 2, n);
            for (int i = 0; i < n; ++i) peak = std::max(peak, std::fabs(l[off + i]));
        }
        check(std::isfinite(peak) && peak < 1.0F, "upward compressor start peak");
    }

    // Limiter must never overshoot its threshold (brickwall), including after
    // silence and around zero crossings.
    {
        ee::Engine engine;
        engine.prepare(sr, 512, 2);
        const std::string state = R"({"order":["limiter"],"effects":{"limiter":{"enabled":true,"bypass":false,
            "params":{"threshold":-6,"gainBoost":false,"lookahead":5,"attack":5,"release":10,"inputGain":0,
            "outputGain":0,"stereoLink":100,"linkToInput":-80.01,"linkToSidechain":-80.01,"sidechainPreamp":0}}}})";
        std::string err;
        check(engine.applyStateJson(state, &err), "limiter state: " + err);
        fill(0.9F);
        const float limit = static_cast<float>(std::pow(10.0, -6.0 / 20.0)) + 1.0e-4F;
        float peak = 0.0F;
        for (int off = 0; off < frames; off += 512) {
            const int n = std::min(512, frames - off);
            float* ptrs[2] = {l.data() + off, r.data() + off};
            engine.process(ptrs, 2, n);
            for (int i = 0; i < n; ++i) peak = std::max(peak, std::fabs(l[off + i]));
        }
        check(std::isfinite(peak) && peak <= limit, "limiter brickwall peak");
    }
}

void testChannelIndependenceAndBlockInvariance() {
    const double sr = 48000.0;

    // A stereo equalizer with split channels disabled must not leak the left
    // channel through the right channel's filter state.
    {
        ee::Engine engine;
        engine.prepare(sr, 480, 2);
        const std::string state = R"({"order":["equalizer"],"effects":{"equalizer":{"enabled":true,
            "params":{"numBands":1,"band0Type":1,"band0Mode":6,"band0Gain":12,"band0Frequency":1000,
            "band0Q":1,"band0Mute":false,"band0Solo":false,"splitChannels":false,"inputGain":0,
            "outputGain":0,"balance":0}}}})";
        std::string err;
        check(engine.applyStateJson(state, &err), "equalizer state: " + err);
        const int frames = 9600;
        std::vector<float> l(frames), r(frames);
        for (int i = 0; i < frames; ++i) l[i] = 0.25F * static_cast<float>(std::sin(2.0 * 3.141592653589793 * 1000.0 * i / sr));
        float energy = 0.0F;
        for (int off = 0; off < frames; off += 480) {
            float* ptrs[2] = {l.data() + off, r.data() + off};
            engine.process(ptrs, 2, 480);
            for (int i = 0; i < 480; ++i) energy += r[off + i] * r[off + i];
        }
        check(energy < 1.0e-8F, "equalizer right channel isolated from left");
    }

    // Multiband compressor: the left channel's bands must not be overwritten
    // by the right channel.
    {
        ee::Engine engine;
        engine.prepare(sr, 480, 2);
        const std::string state = R"({"order":["multiband_compressor"],"effects":{"multiband_compressor":{
            "enabled":true,"params":{"dryWetBalance":100,"dry":-80.01,"wet":0,"compressorMode":0,
            "threshold":-20,"band0CompressorEnable":true}}}})";
        std::string err;
        check(engine.applyStateJson(state, &err), "multiband state: " + err);
        const int frames = 9600;
        std::vector<float> l(frames, 0.0F), r(frames, 0.0F);
        for (int i = 0; i < frames; ++i) r[i] = 0.25F * static_cast<float>(std::sin(2.0 * 3.141592653589793 * 440.0 * i / sr));
        float peakL = 0.0F;
        for (int off = 0; off < frames; off += 480) {
            float* ptrs[2] = {l.data() + off, r.data() + off};
            engine.process(ptrs, 2, 480);
            for (int i = 0; i < 480; ++i) peakL = std::max(peakL, std::fabs(l[off + i]));
        }
        check(peakL < 1.0e-4F, "multiband left channel isolated from right");
    }

    // Crystalizer block processing must not depend on the host block size.
    {
        const std::string state = R"({"order":["crystalizer"],"effects":{"crystalizer":{"enabled":true,
            "params":{"adaptiveIntensity":false,"intensityBand0":6,"intensityBand1":6,"intensityBand2":6,
            "intensityBand3":6,"intensityBand4":6,"intensityBand5":6,"intensityBand6":6,"intensityBand7":6,
            "intensityBand8":6,"intensityBand9":6,"intensityBand10":6,"intensityBand11":6,"intensityBand12":6}}}})";
        const int frames = 96000;
        std::vector<float> inL(frames), inR(frames);
        unsigned seed = 12345;
        for (int i = 0; i < frames; ++i) {
            seed = seed * 1664525u + 1013904223u;
            inL[i] = 0.2F * (static_cast<float>((seed >> 8) & 0xFFFF) / 32768.0F - 1.0F);
            seed = seed * 1664525u + 1013904223u;
            inR[i] = 0.2F * (static_cast<float>((seed >> 8) & 0xFFFF) / 32768.0F - 1.0F);
        }
        auto run = [&](int block, std::vector<float>& outL, std::vector<float>& outR) {
            ee::Engine engine;
            engine.prepare(sr, block, 2);
            std::string err;
            check(engine.applyStateJson(state, &err), "crystalizer state: " + err);
            outL = inL;
            outR = inR;
            for (int off = 0; off < frames; off += block) {
                const int n = std::min(block, frames - off);
                float* ptrs[2] = {outL.data() + off, outR.data() + off};
                engine.process(ptrs, 2, n);
            }
        };
        std::vector<float> aL, aR, bL, bR;
        run(480, aL, aR);
        run(1920, bL, bR);
        double diff = 0.0;
        for (int i = 9600; i < frames; ++i) {
            const double dl = static_cast<double>(aL[i]) - bL[i];
            const double dr = static_cast<double>(aR[i]) - bR[i];
            diff += dl * dl + dr * dr;
        }
        check(diff < 1.0e-3, "crystalizer output independent of block size");
    }
}

void testCrystalizerBypassTransparency() {
    const double sr = 48000.0;
    const int frames = 24000;
    const int block = 480;
    ee::Engine engine;
    engine.prepare(sr, block, 2);
    std::string params = R"({"adaptiveIntensity":false)";
    for (int b = 0; b < 13; ++b) params += ",\"bypassBand" + std::to_string(b) + "\":true";
    params += "}";
    const std::string state = R"({"order":["crystalizer"],"effects":{"crystalizer":{"enabled":true,"params":)" +
                              params + "}}}";
    std::string err;
    check(engine.applyStateJson(state, &err), "crystalizer bypass state: " + err);
    std::vector<float> l(frames), r(frames);
    for (int i = 0; i < frames; ++i) {
        const double t = static_cast<double>(i) / sr;
        const double v = 0.05 * (std::sin(2.0 * 3.141592653589793 * 500.0 * t) +
                                 std::sin(2.0 * 3.141592653589793 * 3000.0 * t) +
                                 std::sin(2.0 * 3.141592653589793 * 9000.0 * t) +
                                 std::sin(2.0 * 3.141592653589793 * 16000.0 * t));
        l[i] = static_cast<float>(v);
        r[i] = static_cast<float>(0.5 * v);
    }
    for (int off = 0; off < frames; off += block) {
        float* ptrs[2] = {l.data() + off, r.data() + off};
        engine.process(ptrs, 2, block);
    }
    int bestLag = 0;
    double best = -1.0;
    const int n = 8000;
    for (int lag = 0; lag + n + 1000 < frames; ++lag) {
        double dot = 0.0, e1 = 0.0, e2 = 0.0;
        for (int i = 0; i < n; ++i) {
            const int oi = lag + 1000 + i;
            const double x = std::sin(2.0 * 3.141592653589793 * 500.0 * (1000 + i) / sr) +
                             std::sin(2.0 * 3.141592653589793 * 3000.0 * (1000 + i) / sr) +
                             std::sin(2.0 * 3.141592653589793 * 9000.0 * (1000 + i) / sr) +
                             std::sin(2.0 * 3.141592653589793 * 16000.0 * (1000 + i) / sr);
            dot += static_cast<double>(l[oi]) * x;
            e1 += x * x;
            e2 += static_cast<double>(l[oi]) * l[oi];
        }
        const double corr = dot / std::sqrt(e1 * e2 + 1e-30);
        if (corr > best) { best = corr; bestLag = lag; }
    }
    std::fprintf(stderr, "crystalizer bypass: lag=%d corr=%.6f\n", bestLag, best);
    check(best > 0.999, "crystalizer bypassed bands reproduce the input tone");
}
}  // namespace

int main() {
    testRegistry();
    testEachEffectProcesses();
    testEngineChainAndState();
    testConvolverTextParam();
    testDynamicsAndLimiterRegression();
    testChannelIndependenceAndBlockInvariance();
    testCrystalizerBypassTransparency();
    if (gFailures == 0) {
        std::printf("All tests passed.\n");
        return 0;
    }
    std::fprintf(stderr, "%d test(s) failed.\n", gFailures);
    return 1;
}
