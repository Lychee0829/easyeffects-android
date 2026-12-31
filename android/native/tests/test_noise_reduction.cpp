// EasyEffects Android - host-side tests for the RNNoise noise_reduction effect.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include <unistd.h>

#include "ee/effect.h"

extern "C" {
#include "nnet.h"
}
extern "C" const WeightArray rnnoise_arrays[];

namespace {

int gFailures = 0;

void check(bool ok, const std::string& what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what.c_str());
        ++gFailures;
    }
}

constexpr int kFrame = 480;

float noiseAt(int i) {
    // Deterministic white-ish noise plus a bit of tone.
    uint32_t x = static_cast<uint32_t>(i) * 1664525u + 1013904223u;
    x ^= x >> 16;
    x *= 2246822519u;
    x ^= x >> 13;
    const float n = (static_cast<float>(x & 0xFFFFu) / 32768.0F - 1.0F);
    return 0.10F * n + 0.08F * static_cast<float>(std::sin(2.0 * 3.141592653589793 * 300.0 * i / 48000.0));
}

uint32_t paramIndex(const ee::Effect& fx, const char* key) {
    for (uint32_t i = 0; i < fx.params().size(); ++i) {
        if (std::strcmp(fx.params()[i].key, key) == 0) return i;
    }
    return UINT32_MAX;
}

void setParam(ee::Effect& fx, const char* key, float v) {
    const uint32_t ix = paramIndex(fx, key);
    if (ix != UINT32_MAX) fx.setParam(ix, v);
}

float getParam(const ee::Effect& fx, const char* key) {
    const uint32_t ix = paramIndex(fx, key);
    return ix == UINT32_MAX ? 0.0F : fx.getParam(ix);
}

bool allFinite(const std::vector<float>& v) {
    for (float x : v) {
        if (!std::isfinite(x)) return false;
    }
    return true;
}

double energy(const std::vector<float>& v, size_t begin, size_t end) {
    if (begin > v.size()) return 0.0;
    end = std::min(end, v.size());
    double e = 0.0;
    for (size_t i = begin; i < end; ++i) e += static_cast<double>(v[i]) * v[i];
    return e;
}

// Runs a mono signal through an effect in fixed blocks and returns channel 0.
std::vector<float> runMono(ee::Effect& fx, const std::vector<float>& in, int block, int channels = 1) {
    fx.prepare(48000.0, 256, channels);
    std::vector<float> out(in.size(), 0.0F);
    std::vector<std::vector<float>> buf(static_cast<size_t>(channels), std::vector<float>(static_cast<size_t>(block)));
    std::vector<float*> ptrs(static_cast<size_t>(channels));
    for (int c = 0; c < channels; ++c) ptrs[static_cast<size_t>(c)] = buf[static_cast<size_t>(c)].data();
    size_t pos = 0;
    while (pos < in.size()) {
        const int n = static_cast<int>(std::min<size_t>(static_cast<size_t>(block), in.size() - pos));
        for (int i = 0; i < n; ++i) {
            for (int c = 0; c < channels; ++c) buf[static_cast<size_t>(c)][static_cast<size_t>(i)] = in[pos + static_cast<size_t>(i)];
        }
        for (int c = 0; c < channels; ++c) std::fill(buf[static_cast<size_t>(c)].begin() + n, buf[static_cast<size_t>(c)].end(), 0.0F);
        fx.process(ptrs.data(), channels, n);
        for (int i = 0; i < n; ++i) out[pos + static_cast<size_t>(i)] = buf[0][static_cast<size_t>(i)];
        pos += static_cast<size_t>(n);
    }
    return out;
}

void writeModelBlob(const std::string& path, bool modify) {
    std::FILE* f = std::fopen(path.c_str(), "wb");
    check(f != nullptr, "create blob file");
    if (!f) return;
    for (const WeightArray* a = rnnoise_arrays; a->name != nullptr; ++a) {
        WeightHead h;
        std::memset(&h, 0, sizeof(h));
        std::memcpy(h.head, "DNNw", 4);
        h.version = WEIGHT_BLOB_VERSION;
        h.type = a->type;
        h.size = a->size;
        h.block_size = ((a->size + WEIGHT_BLOCK_SIZE - 1) / WEIGHT_BLOCK_SIZE) * WEIGHT_BLOCK_SIZE;
        std::strncpy(h.name, a->name, sizeof(h.name) - 1);
        std::fwrite(&h, 1, WEIGHT_BLOCK_SIZE, f);
        std::vector<uint8_t> data(static_cast<size_t>(h.size));
        if (h.size > 0) std::memcpy(data.data(), a->data, static_cast<size_t>(h.size));
        if (modify && std::strcmp(a->name, "conv1_bias") == 0 && a->type == WEIGHT_TYPE_float &&
            h.size >= static_cast<int>(sizeof(float))) {
            float v = 0.0F;
            std::memcpy(&v, data.data(), sizeof(v));
            v += 0.25F;
            std::memcpy(data.data(), &v, sizeof(v));
        }
        if (!data.empty()) std::fwrite(data.data(), 1, data.size(), f);
        std::vector<uint8_t> pad(static_cast<size_t>(h.block_size - h.size), 0);
        if (!pad.empty()) std::fwrite(pad.data(), 1, pad.size(), f);
    }
    std::fclose(f);
}

std::string uniqueBase() {
    char tmpl[] = "/tmp/ee_rnnoise_XXXXXX";
    const int fd = mkstemp(tmpl);
    if (fd >= 0) close(fd);
    unlink(tmpl);  // keep the unique name but not an empty placeholder file
    return std::string(tmpl);
}

void testMetadataAndParams() {
    auto fx = ee::createEffect("noise_reduction");
    check(fx != nullptr, "noise_reduction exists");
    if (!fx) return;
    check(std::string(fx->info().id) == "noise_reduction", "id noise_reduction");
    check(std::string(fx->info().category) == "Noise Removal", "category Noise Removal");

    check(getParam(*fx, "useStandardModel") == 1.0F, "useStandardModel default true");
    check(getParam(*fx, "enableVad") == 0.0F, "enableVad default false");
    check(getParam(*fx, "vadThres") == 50.0F, "vadThres default 50");
    check(getParam(*fx, "wet") == 0.0F, "wet default 0 dB");
    check(getParam(*fx, "release") == 20.0F, "release default 20 ms");

    auto findDesc = [&](const char* key) -> const ee::ParamDesc* {
        for (const auto& d : fx->params()) {
            if (std::strcmp(d.key, key) == 0) return &d;
        }
        return nullptr;
    };
    const auto* wt = findDesc("vadThres");
    const auto* wet = findDesc("wet");
    const auto* rel = findDesc("release");
    check(wt && wt->min == 0.0F && wt->max == 100.0F, "vadThres range 0..100");
    check(wet && wet->min == -100.0F && wet->max == 20.0F, "wet range -100..20");
    check(rel && rel->min == 0.0F && rel->max == 20000.0F, "release range 0..20000");

    const auto names = fx->textParamNames();
    check(names.size() == 1 && std::string(names[0]) == "modelName", "text param modelName");
    fx->setTextParam("modelName", "/some/model.rnnn");
    check(fx->getTextParam("modelName") == "/some/model.rnnn", "text param roundtrip");
    fx->setTextParam("bogus", "x");
    check(fx->getTextParam("bogus").empty(), "unknown text param ignored");
}

void testFixedLatencyAt48k() {
    const int n = 4800;
    std::vector<float> in(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) in[static_cast<size_t>(i)] = noiseAt(i);
    auto fx = ee::createEffect("noise_reduction");
    if (!fx) return;
    setParam(*fx, "wet", -100.0F);  // fully dry, isolates buffering/latency
    const auto out = runMono(*fx, in, 256, 1);
    double maxErr = 0.0;
    for (int i = kFrame; i < n; ++i) {
        const double err = std::fabs(static_cast<double>(out[static_cast<size_t>(i)]) - in[static_cast<size_t>(i - kFrame)]);
        maxErr = std::max(maxErr, err);
    }
    check(maxErr < 1e-6, "48k dry path delayed by exactly 480 samples");
    check(energy(out, 0, kFrame) == 0.0, "48k latency primed with silence");
}

void testBlockSizeIndependence() {
    const int n = 4800;
    std::vector<float> in(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) in[static_cast<size_t>(i)] = noiseAt(i);

    auto a = ee::createEffect("noise_reduction");
    auto b = ee::createEffect("noise_reduction");
    if (!a || !b) return;
    // Stereo input, identical signal on both channels, different block sizes.
    const auto outA = runMono(*a, in, 1, 2);
    const auto outB = runMono(*b, in, 257, 2);
    double maxDiff = 0.0;
    for (int i = 0; i < n; ++i) {
        maxDiff = std::max(maxDiff, std::fabs(static_cast<double>(outA[static_cast<size_t>(i)]) -
                                             outB[static_cast<size_t>(i)]));
    }
    check(maxDiff < 1e-6, "output independent of block size (1 vs 257)");
    check(allFinite(outA), "wet output finite");
    check(energy(outA, 0, n) > 1e-9, "wet output non-silent");
}

void testResampledRates() {
    for (double sr : {44100.0, 96000.0, 22050.0, 8000.0}) {
        const int n = 4800;
        std::vector<float> in(static_cast<size_t>(n));
        for (int i = 0; i < n; ++i) in[static_cast<size_t>(i)] = noiseAt(i);
        auto fx = ee::createEffect("noise_reduction");
        if (!fx) return;
        setParam(*fx, "wet", -100.0F);
        fx->prepare(sr, 256, 1);
        std::vector<float> out(static_cast<size_t>(n), 0.0F);
        std::vector<float> buf(256);
        float* ptr = buf.data();
        size_t pos = 0;
        while (pos < in.size()) {
            const int blk = static_cast<int>(std::min<size_t>(256, in.size() - pos));
            for (int i = 0; i < blk; ++i) buf[static_cast<size_t>(i)] = in[pos + static_cast<size_t>(i)];
            fx->process(&ptr, 1, blk);
            for (int i = 0; i < blk; ++i) out[pos + static_cast<size_t>(i)] = buf[static_cast<size_t>(i)];
            pos += static_cast<size_t>(blk);
        }
        check(allFinite(out), "resampled output finite at " + std::to_string(static_cast<int>(sr)));
        const double inE = energy(in, 0, static_cast<size_t>(n));
        const double outE = energy(out, 0, static_cast<size_t>(n));
        check(outE > 0.2 * inE && outE < 5.0 * inE,
              "resampled dry output energy plausible at " + std::to_string(static_cast<int>(sr)));
    }
}

void testVadGate() {
    const int n = 9600;
    std::vector<float> in(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) in[static_cast<size_t>(i)] = noiseAt(i);

    auto gated = ee::createEffect("noise_reduction");
    auto open = ee::createEffect("noise_reduction");
    if (!gated || !open) return;
    setParam(*gated, "enableVad", 1.0F);
    setParam(*gated, "vadThres", 100.0F);  // only accept probability 1.0
    setParam(*gated, "release", 0.0F);     // no hold
    const auto outGated = runMono(*gated, in, 256, 1);
    const auto outOpen = runMono(*open, in, 256, 1);

    double tailMax = 0.0;
    for (size_t i = static_cast<size_t>(n - 4096); i < static_cast<size_t>(n); ++i) {
        tailMax = std::max(tailMax, std::fabs(static_cast<double>(outGated[i])));
    }
    check(tailMax < 1e-9, "VAD gate silences tail when threshold unreachable");
    check(energy(outOpen, static_cast<size_t>(n - 4096), static_cast<size_t>(n)) > 1e-9,
          "VAD-disabled output stays non-silent");
}

void testCustomModelAndFallback() {
    const std::string base = uniqueBase();
    const std::string modelPath = base + ".rnnn";
    writeModelBlob(modelPath, true);
    const std::string corruptPath = base + ".corrupt.rnnn";
    {
        std::FILE* f = std::fopen(corruptPath.c_str(), "wb");
        if (f) {
            std::fwrite("not an rnnoise model", 1, 20, f);
            std::fclose(f);
        }
    }

    const int n = 9600;
    std::vector<float> in(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) in[static_cast<size_t>(i)] = noiseAt(i);

    auto stdFx = ee::createEffect("noise_reduction");
    if (!stdFx) return;
    const auto outStd = runMono(*stdFx, in, 256, 1);

    // Pass the name without ".rnnn": the effect must resolve name + ".rnnn".
    auto customFx = ee::createEffect("noise_reduction");
    customFx->setTextParam("modelName", base);
    setParam(*customFx, "useStandardModel", 0.0F);
    const auto outCustom = runMono(*customFx, in, 256, 1);
    check(allFinite(outCustom), "custom model output finite");
    double diff = 0.0;
    for (int i = 0; i < n; ++i) {
        diff = std::max(diff, std::fabs(static_cast<double>(outCustom[static_cast<size_t>(i)]) -
                                       outStd[static_cast<size_t>(i)]));
    }
    check(diff > 1e-7, "custom .rnnn model is actually used");

    // Missing file -> logged and falls back to the standard model.
    auto missingFx = ee::createEffect("noise_reduction");
    missingFx->setTextParam("modelName", base + "_does_not_exist");
    setParam(*missingFx, "useStandardModel", 0.0F);
    const auto outMissing = runMono(*missingFx, in, 256, 1);
    double missDiff = 0.0;
    for (int i = 0; i < n; ++i) {
        missDiff = std::max(missDiff, std::fabs(static_cast<double>(outMissing[static_cast<size_t>(i)]) -
                                                outStd[static_cast<size_t>(i)]));
    }
    check(missDiff < 1e-9, "missing model falls back to standard model");

    // Corrupt file -> falls back to the standard model.
    auto corruptFx = ee::createEffect("noise_reduction");
    corruptFx->setTextParam("modelName", corruptPath);
    setParam(*corruptFx, "useStandardModel", 0.0F);
    const auto outCorrupt = runMono(*corruptFx, in, 256, 1);
    double corruptDiff = 0.0;
    for (int i = 0; i < n; ++i) {
        corruptDiff = std::max(corruptDiff, std::fabs(static_cast<double>(outCorrupt[static_cast<size_t>(i)]) -
                                                     outStd[static_cast<size_t>(i)]));
    }
    check(corruptDiff < 1e-9, "corrupt model falls back to standard model");

    // Toggle useStandardModel at runtime: back to standard should match.
    setParam(*customFx, "useStandardModel", 1.0F);
    const auto outBack = runMono(*customFx, in, 256, 1);
    double backDiff = 0.0;
    for (int i = 0; i < n; ++i) {
        backDiff = std::max(backDiff, std::fabs(static_cast<double>(outBack[static_cast<size_t>(i)]) -
                                                outStd[static_cast<size_t>(i)]));
    }
    check(backDiff < 1e-9, "switching back to standard model works");

    unlink(modelPath.c_str());
    unlink(corruptPath.c_str());
}

void testConcurrentTextParam() {
    // Smoke test for setTextParam() racing with process(): must not crash and
    // must always produce finite output.
    auto fx = ee::createEffect("noise_reduction");
    if (!fx) return;
    setParam(*fx, "useStandardModel", 0.0F);
    fx->prepare(48000.0, 256, 2);

    std::vector<float> l(256), r(256);
    for (int i = 0; i < 256; ++i) {
        l[static_cast<size_t>(i)] = r[static_cast<size_t>(i)] = noiseAt(i);
    }
    float* ptrs[2] = {l.data(), r.data()};

    std::thread writer([&] {
        for (int i = 0; i < 200; ++i) {
            fx->setTextParam("modelName", "/tmp/ee_rnnoise_missing_" + std::to_string(i) + ".rnnn");
            (void)fx->getTextParam("modelName");
        }
    });
    bool ok = true;
    for (int b = 0; b < 400; ++b) {
        for (int i = 0; i < 256; ++i) {
            l[static_cast<size_t>(i)] = r[static_cast<size_t>(i)] = noiseAt(b * 256 + i);
        }
        fx->process(ptrs, 2, 256);
        for (int i = 0; i < 256; ++i) {
            if (!std::isfinite(l[static_cast<size_t>(i)]) || !std::isfinite(r[static_cast<size_t>(i)])) ok = false;
        }
    }
    writer.join();
    check(ok, "concurrent setTextParam/process stays finite");
}

}  // namespace

int main() {
    testMetadataAndParams();
    testFixedLatencyAt48k();
    testBlockSizeIndependence();
    testResampledRates();
    testVadGate();
    testCustomModelAndFallback();
    testConcurrentTextParam();

    if (gFailures == 0) {
        std::printf("all rnnoise tests passed\n");
        return 0;
    }
    std::fprintf(stderr, "%d rnnoise test(s) failed\n", gFailures);
    return 1;
}
