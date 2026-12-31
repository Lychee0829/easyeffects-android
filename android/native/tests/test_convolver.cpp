// EasyEffects Android - host tests for the Convolver (WAV/IRS/SOFA kernels).
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include <unistd.h>

#include "ee/effect.h"

#ifndef EE_CONVOLVER_TESTDATA_DIR
#define EE_CONVOLVER_TESTDATA_DIR ""
#endif

namespace {

int gFailures = 0;
std::string gSubDir;
constexpr int kLatency = 1024;
constexpr int kFrames = 1088;  // enough for latency + short kernels

void check(bool ok, const std::string& what) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", what.c_str());
        ++gFailures;
    }
}

void checkClose(float actual, float expected, const std::string& what, float tol = 5e-4F) {
    if (!(std::fabs(actual - expected) <= tol)) {
        std::fprintf(stderr, "FAIL: %s (got %.6f, expected %.6f)\n", what.c_str(),
                     static_cast<double>(actual), static_cast<double>(expected));
        ++gFailures;
    }
}

uint32_t paramIndex(const ee::Effect& fx, const char* key) {
    const auto params = fx.params();
    for (uint32_t i = 0; i < params.size(); ++i) {
        if (std::string(params[i].key) == key) return i;
    }
    std::fprintf(stderr, "FAIL: missing parameter %s\n", key);
    ++gFailures;
    return 0;
}

void setParam(ee::Effect& fx, const char* key, float value) {
    fx.setParam(paramIndex(fx, key), value);
}

void appendTag(std::vector<unsigned char>& v, const char* tag) {
    v.insert(v.end(), tag, tag + 4);
}

void append16(std::vector<unsigned char>& v, uint16_t x) {
    v.push_back(static_cast<unsigned char>(x & 0xFF));
    v.push_back(static_cast<unsigned char>((x >> 8) & 0xFF));
}

void append32(std::vector<unsigned char>& v, uint32_t x) {
    for (int i = 0; i < 4; ++i) v.push_back(static_cast<unsigned char>((x >> (8 * i)) & 0xFF));
}

// Minimal RIFF/WAVE writer covering PCM 8/16/24/32, IEEE float 32/64 and
// WAVE_FORMAT_EXTENSIBLE for mono, stereo and 4-channel (true stereo) files.
void writeWav(const std::string& path, const std::vector<std::vector<float>>& channels,
              int bits, bool isFloat, bool extensible, int rate = 48000) {
    const int channelCount = static_cast<int>(channels.size());
    const int bytesPerSample = bits / 8;
    const size_t frames = channels.empty() ? 0 : channels[0].size();
    std::vector<unsigned char> payload;
    payload.reserve(frames * static_cast<size_t>(channelCount) * static_cast<size_t>(bytesPerSample));
    for (size_t i = 0; i < frames; ++i) {
        for (int c = 0; c < channelCount; ++c) {
            const double x = static_cast<double>(channels[c][i]);
            if (isFloat) {
                if (bits == 32) {
                    const float f = static_cast<float>(x);
                    const unsigned char* p = reinterpret_cast<const unsigned char*>(&f);
                    payload.insert(payload.end(), p, p + 4);
                } else {
                    const double d = x;
                    const unsigned char* p = reinterpret_cast<const unsigned char*>(&d);
                    payload.insert(payload.end(), p, p + 8);
                }
                continue;
            }
            if (bits == 8) {
                long v = std::lround(x * 128.0) + 128;
                v = std::clamp<long>(v, 0, 255);
                payload.push_back(static_cast<unsigned char>(v));
            } else if (bits == 16) {
                long v = std::lround(x * 32768.0);
                v = std::clamp<long>(v, -32768, 32767);
                const uint16_t u = static_cast<uint16_t>(static_cast<int16_t>(v));
                payload.push_back(static_cast<unsigned char>(u & 0xFF));
                payload.push_back(static_cast<unsigned char>((u >> 8) & 0xFF));
            } else if (bits == 24) {
                long v = std::lround(x * 8388608.0);
                v = std::clamp<long>(v, -8388608, 8388607);
                payload.push_back(static_cast<unsigned char>(v & 0xFF));
                payload.push_back(static_cast<unsigned char>((v >> 8) & 0xFF));
                payload.push_back(static_cast<unsigned char>((v >> 16) & 0xFF));
            } else {  // 32-bit PCM
                long long v = std::llround(x * 2147483648.0);
                v = std::clamp<long long>(v, -2147483648LL, 2147483647LL);
                const uint32_t u = static_cast<uint32_t>(static_cast<int32_t>(v));
                for (int b = 0; b < 4; ++b)
                    payload.push_back(static_cast<unsigned char>((u >> (8 * b)) & 0xFF));
            }
        }
    }

    std::vector<unsigned char> fmt;
    append16(fmt, extensible ? 0xFFFE : static_cast<uint16_t>(isFloat ? 3 : 1));
    append16(fmt, static_cast<uint16_t>(channelCount));
    append32(fmt, static_cast<uint32_t>(rate));
    append32(fmt, static_cast<uint32_t>(rate * channelCount * bytesPerSample));
    append16(fmt, static_cast<uint16_t>(channelCount * bytesPerSample));
    append16(fmt, static_cast<uint16_t>(bits));
    if (extensible) {
        append16(fmt, 22);  // cbSize
        append16(fmt, static_cast<uint16_t>(bits));  // wValidBitsPerSample
        append32(fmt, 0);  // dwChannelMask
        const uint16_t subFormat = static_cast<uint16_t>(isFloat ? 3 : 1);
        append16(fmt, subFormat);
        append16(fmt, 0);
        append16(fmt, 0);
        append16(fmt, 0x0010);
        const unsigned char tail[8] = {0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71};
        fmt.insert(fmt.end(), tail, tail + 8);
    }

    std::vector<unsigned char> file;
    appendTag(file, "RIFF");
    const uint32_t riffSize =
        4 + 8 + static_cast<uint32_t>(fmt.size()) + 8 +
        static_cast<uint32_t>(payload.size()) + static_cast<uint32_t>(payload.size() & 1);
    append32(file, riffSize);
    appendTag(file, "WAVE");
    appendTag(file, "fmt ");
    append32(file, static_cast<uint32_t>(fmt.size()));
    file.insert(file.end(), fmt.begin(), fmt.end());
    appendTag(file, "data");
    append32(file, static_cast<uint32_t>(payload.size()));
    file.insert(file.end(), payload.begin(), payload.end());
    if (payload.size() & 1) file.push_back(0);

    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(file.data()), static_cast<std::streamsize>(file.size()));
}

std::string readFile(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

void writeFile(const std::string& path, const std::string& content) {
    std::ofstream f(path, std::ios::binary);
    f.write(content.data(), static_cast<std::streamsize>(content.size()));
}

struct Output {
    std::vector<float> l;
    std::vector<float> r;
};

Output runConvolver(const std::string& path, float width, bool autogain,
                    const std::vector<float>& inL, const std::vector<float>& inR,
                    int frames, float az = 0.0F, float el = 0.0F, float rad = 1.0F,
                    std::string* note = nullptr) {
    auto fx = ee::createEffect("convolver");
    Output out;
    if (!fx) {
        check(false, "createEffect(convolver)");
        return out;
    }
    fx->prepare(48000.0, 256, 2);
    setParam(*fx, "irWidth", width);
    setParam(*fx, "autogain", autogain ? 1.0F : 0.0F);
    setParam(*fx, "dry", -100.0F);
    setParam(*fx, "wet", 0.0F);
    setParam(*fx, "targetSofaAzimuth", az);
    setParam(*fx, "targetSofaElevation", el);
    setParam(*fx, "targetSofaRadius", rad);
    fx->setTextParam("kernelName", path);
    out.l.assign(static_cast<size_t>(frames), 0.0F);
    out.r.assign(static_cast<size_t>(frames), 0.0F);
    for (size_t i = 0; i < inL.size() && i < static_cast<size_t>(frames); ++i) out.l[i] = inL[i];
    for (size_t i = 0; i < inR.size() && i < static_cast<size_t>(frames); ++i) out.r[i] = inR[i];
    float* ptrs[2] = {out.l.data(), out.r.data()};
    fx->process(ptrs, 2, frames);
    if (note != nullptr) {
        const char* n = fx->note();
        *note = n ? n : "";
    }
    return out;
}

std::vector<float> impulse(int frames) {
    std::vector<float> v(static_cast<size_t>(frames), 0.0F);
    v[0] = 1.0F;
    return v;
}

std::vector<float> zeros(int frames) { return std::vector<float>(static_cast<size_t>(frames), 0.0F); }

void testWavFormats() {
    struct Format {
        int bits;
        bool isFloat;
        bool extensible;
        const char* tag;
    };
    const Format formats[] = {
        {8, false, false, "pcm8"},     {16, false, false, "pcm16"},
        {24, false, false, "pcm24"},   {32, false, false, "pcm32"},
        {32, true, false, "float32"},  {64, true, false, "float64"},
        {16, false, true, "pcm16ext"}, {32, true, true, "float32ext"},
    };
    for (const auto& f : formats) {
        const std::string path = gSubDir + "/fmt_" + f.tag + ".wav";
        std::vector<std::vector<float>> ch(2, std::vector<float>(8, 0.0F));
        ch[0][0] = 0.5F;
        ch[1][1] = 0.25F;
        writeWav(path, ch, f.bits, f.isFloat, f.extensible);
        const auto out =
            runConvolver(path, 100.0F, false, impulse(kFrames), impulse(kFrames), kFrames);
        checkClose(out.l[static_cast<size_t>(kLatency)], 0.5F, path + " left tap");
        checkClose(out.r[static_cast<size_t>(kLatency) + 1], 0.25F, path + " right tap");
        checkClose(out.l[static_cast<size_t>(kLatency) + 1], 0.0F, path + " left crosstalk");
        checkClose(out.r[static_cast<size_t>(kLatency)], 0.0F, path + " right crosstalk");
    }
}

void testMonoAndIrs() {
    {
        const std::string path = gSubDir + "/mono.wav";
        std::vector<std::vector<float>> ch(1, std::vector<float>(4, 0.0F));
        ch[0][0] = 0.5F;
        writeWav(path, ch, 16, false, false);
        const auto out =
            runConvolver(path, 100.0F, false, impulse(kFrames), impulse(kFrames), kFrames);
        checkClose(out.l[static_cast<size_t>(kLatency)], 0.5F, "mono duplicated to left");
        checkClose(out.r[static_cast<size_t>(kLatency)], 0.5F, "mono duplicated to right");
    }
    {
        // .irs files are WAV containers; extension matching must be
        // case-insensitive and .irs needs no special reader beyond WAV.
        const std::string path = gSubDir + "/kernel.IRS";
        std::vector<std::vector<float>> ch(2, std::vector<float>(8, 0.0F));
        ch[0][2] = 0.375F;
        ch[1][0] = 0.25F;
        writeWav(path, ch, 16, false, false);
        const auto out =
            runConvolver(path, 100.0F, false, impulse(kFrames), impulse(kFrames), kFrames);
        checkClose(out.l[static_cast<size_t>(kLatency) + 2], 0.375F, ".irs left tap");
        checkClose(out.r[static_cast<size_t>(kLatency)], 0.25F, ".irs right tap");
    }
}

void testTrueStereoRouting() {
    const std::string path = gSubDir + "/true_stereo.wav";
    // Channel order is L, LR (input L -> output R), RL (input R -> output L), R.
    std::vector<std::vector<float>> ch(4, std::vector<float>(8, 0.0F));
    ch[0][0] = 0.5F;
    ch[1][1] = 0.25F;
    ch[2][2] = 0.125F;
    ch[3][3] = 0.375F;
    writeWav(path, ch, 24, false, false);

    auto inL = zeros(kFrames);
    inL[0] = 1.0F;
    auto inR = zeros(kFrames);
    {
        const auto out = runConvolver(path, 100.0F, false, inL, inR, kFrames);
        checkClose(out.l[static_cast<size_t>(kLatency) + 0], 0.5F, "true stereo L->L tap");
        checkClose(out.r[static_cast<size_t>(kLatency) + 1], 0.25F, "true stereo L->R tap");
        checkClose(out.l[static_cast<size_t>(kLatency) + 2], 0.0F, "true stereo R->L silent for L input");
        checkClose(out.r[static_cast<size_t>(kLatency) + 3], 0.0F, "true stereo R->R silent for L input");
    }
    inR[0] = 1.0F;
    {
        const auto out = runConvolver(path, 100.0F, false, zeros(kFrames), inR, kFrames);
        checkClose(out.l[static_cast<size_t>(kLatency) + 2], 0.125F, "true stereo R->L tap");
        checkClose(out.r[static_cast<size_t>(kLatency) + 3], 0.375F, "true stereo R->R tap");
        checkClose(out.l[static_cast<size_t>(kLatency) + 0], 0.0F, "true stereo L->L silent for R input");
        checkClose(out.r[static_cast<size_t>(kLatency) + 1], 0.0F, "true stereo L->R silent for R input");
    }
}

void testWidth() {
    // Stereo mid/side width, matching the original Android effect.
    const std::string stereoPath = gSubDir + "/width_stereo.wav";
    std::vector<std::vector<float>> st(2, std::vector<float>(2, 0.0F));
    st[0] = {0.5F, 0.25F};
    st[1] = {0.25F, 0.5F};
    writeWav(stereoPath, st, 16, false, false);
    {
        const auto out = runConvolver(stereoPath, 200.0F, false, impulse(kFrames),
                                      impulse(kFrames), kFrames);
        checkClose(out.l[static_cast<size_t>(kLatency) + 0], 0.625F, "width 200% L tap 0");
        checkClose(out.l[static_cast<size_t>(kLatency) + 1], 0.125F, "width 200% L tap 1");
        checkClose(out.r[static_cast<size_t>(kLatency) + 0], 0.125F, "width 200% R tap 0");
        checkClose(out.r[static_cast<size_t>(kLatency) + 1], 0.625F, "width 200% R tap 1");
    }
    {
        const auto out = runConvolver(stereoPath, 0.0F, false, impulse(kFrames),
                                      impulse(kFrames), kFrames);
        checkClose(out.l[static_cast<size_t>(kLatency) + 0], 0.375F, "width 0% L tap 0");
        checkClose(out.l[static_cast<size_t>(kLatency) + 1], 0.375F, "width 0% L tap 1");
        checkClose(out.r[static_cast<size_t>(kLatency) + 0], 0.375F, "width 0% R tap 0");
        checkClose(out.r[static_cast<size_t>(kLatency) + 1], 0.375F, "width 0% R tap 1");
    }

    // True-stereo width uses zita's 2x2 matrix: x = (1-w)/(1+w). At 0% width
    // x=1, so LL'=LL+RR, RR'=RR+LL, LR'=LR-RL, RL'=RL-LR.
    const std::string tsPath = gSubDir + "/width_true_stereo.wav";
    std::vector<std::vector<float>> ts(4, std::vector<float>(1, 0.0F));
    ts[0][0] = 0.5F;
    ts[1][0] = 0.25F;
    ts[2][0] = 0.125F;
    ts[3][0] = 0.375F;
    writeWav(tsPath, ts, 32, false, false);
    {
        auto inL = zeros(kFrames);
        inL[0] = 1.0F;
        const auto out = runConvolver(tsPath, 0.0F, false, inL, zeros(kFrames), kFrames);
        checkClose(out.l[static_cast<size_t>(kLatency)], 0.875F, "true stereo width 0 L->L");
        checkClose(out.r[static_cast<size_t>(kLatency)], 0.125F, "true stereo width 0 L->R");
    }
    {
        auto inR = zeros(kFrames);
        inR[0] = 1.0F;
        const auto out = runConvolver(tsPath, 0.0F, false, zeros(kFrames), inR, kFrames);
        checkClose(out.l[static_cast<size_t>(kLatency)], -0.125F, "true stereo width 0 R->L");
        checkClose(out.r[static_cast<size_t>(kLatency)], 0.875F, "true stereo width 0 R->R");
    }
}

void testAutogainAndResampling() {
    {
        const std::string path = gSubDir + "/autogain.wav";
        std::vector<std::vector<float>> ch(2, std::vector<float>(8, 0.0F));
        ch[0][0] = 0.5F;
        ch[1][1] = 0.25F;
        writeWav(path, ch, 32, true, false);
        const auto out =
            runConvolver(path, 100.0F, true, impulse(kFrames), impulse(kFrames), kFrames);
        checkClose(out.l[static_cast<size_t>(kLatency)], 1.0F, "autogain left channel normalized");
        checkClose(out.r[static_cast<size_t>(kLatency) + 1], 1.0F, "autogain right channel normalized");
    }
    {
        const std::string path = gSubDir + "/rate24k.wav";
        std::vector<std::vector<float>> ch(2, std::vector<float>(3, 0.0F));
        ch[0] = {0.5F, 0.25F, 0.0F};
        ch[1] = {0.0F, 0.0F, 0.0F};
        writeWav(path, ch, 16, false, false, 24000);
        const auto out =
            runConvolver(path, 100.0F, false, impulse(kFrames), zeros(kFrames), kFrames);
        const float expected[] = {0.5F, 0.375F, 0.25F, 0.125F, 0.0F, 0.0F};
        for (int i = 0; i < 6; ++i) {
            checkClose(out.l[static_cast<size_t>(kLatency) + static_cast<size_t>(i)], expected[i],
                       "24k->48k resampled tap " + std::to_string(i));
        }
        checkClose(out.l[static_cast<size_t>(kLatency) + 6], 0.0F, "24k->48k tail zero");
    }
}

void testLongKernel() {
    const std::string path = gSubDir + "/long.wav";
    const int length = 1500;
    std::vector<std::vector<float>> ch(2, std::vector<float>(static_cast<size_t>(length), 0.0F));
    ch[0][1499] = 0.5F;
    writeWav(path, ch, 16, false, false);
    const int frames = 2600;
    auto inL = zeros(frames);
    inL[0] = 1.0F;
    const auto out = runConvolver(path, 100.0F, false, inL, zeros(frames), frames);
    checkClose(out.l[static_cast<size_t>(kLatency) + 1499], 0.5F, "multi-partition kernel tap");
    checkClose(out.l[static_cast<size_t>(kLatency) + 1498], 0.0F, "multi-partition kernel gap");
}

void testSofaE1() {
    const std::string path = std::string(EE_CONVOLVER_TESTDATA_DIR) + "/synthetic_hrtf_e1.sofa";
    std::string note;
    {
        const auto out = runConvolver(path, 100.0F, false, impulse(kFrames), impulse(kFrames),
                                      kFrames, 0.0F, 0.0F, 1.0F, &note);
        checkClose(out.l[static_cast<size_t>(kLatency) + 1], 1.0F, "SOFA E1 m0 left");
        checkClose(out.r[static_cast<size_t>(kLatency) + 2], 2.0F, "SOFA E1 m0 right");
        checkClose(out.l[static_cast<size_t>(kLatency) + 2], 0.0F, "SOFA E1 m0 left crosstalk");
        checkClose(out.r[static_cast<size_t>(kLatency) + 1], 0.0F, "SOFA E1 m0 right crosstalk");
        check(note.find("SOFA") != std::string::npos, "SOFA E1 note mentions SOFA");
        check(note.find("measurement 1/4") != std::string::npos, "SOFA E1 note reports measurement 1/4");
        check(note.find("stereo (2 channels)") != std::string::npos, "SOFA E1 note reports stereo");
    }
    {
        std::string n2;
        const auto out = runConvolver(path, 100.0F, false, impulse(kFrames), impulse(kFrames),
                                      kFrames, 90.0F, 0.0F, 1.0F, &n2);
        checkClose(out.l[static_cast<size_t>(kLatency) + 1], 2.0F, "SOFA E1 m1 left");
        checkClose(out.r[static_cast<size_t>(kLatency) + 2], 4.0F, "SOFA E1 m1 right");
        check(n2.find("measurement 2/4") != std::string::npos, "SOFA E1 note reports measurement 2/4");
    }
    {
        // Changing the target coordinates must reload the SOFA measurement.
        auto fx = ee::createEffect("convolver");
        check(fx != nullptr, "SOFA E1 factory");
        if (!fx) return;
        fx->prepare(48000.0, 256, 2);
        setParam(*fx, "irWidth", 100.0F);
        setParam(*fx, "autogain", 0.0F);
        setParam(*fx, "targetSofaAzimuth", 0.0F);
        setParam(*fx, "targetSofaElevation", 0.0F);
        setParam(*fx, "targetSofaRadius", 1.0F);
        fx->setTextParam("kernelName", path);
        std::vector<float> l(static_cast<size_t>(kFrames), 0.0F), r(static_cast<size_t>(kFrames), 0.0F);
        l[0] = 1.0F;
        r[0] = 1.0F;
        float* ptrs[2] = {l.data(), r.data()};
        fx->process(ptrs, 2, kFrames);
        checkClose(l[static_cast<size_t>(kLatency) + 1], 1.0F, "SOFA E1 reload m0 left");
        checkClose(r[static_cast<size_t>(kLatency) + 2], 2.0F, "SOFA E1 reload m0 right");

        fx->reset();
        setParam(*fx, "targetSofaAzimuth", 90.0F);
        std::fill(l.begin(), l.end(), 0.0F);
        std::fill(r.begin(), r.end(), 0.0F);
        l[0] = 1.0F;
        r[0] = 1.0F;
        fx->process(ptrs, 2, kFrames);
        checkClose(l[static_cast<size_t>(kLatency) + 1], 2.0F, "SOFA E1 reload m1 left");
        checkClose(r[static_cast<size_t>(kLatency) + 2], 4.0F, "SOFA E1 reload m1 right");
    }
    {
        // Extension detection must be case-insensitive.
        const std::string upper = gSubDir + "/UPPER.SOFA";
        writeFile(upper, readFile(path));
        const auto out = runConvolver(upper, 100.0F, false, impulse(kFrames), impulse(kFrames),
                                      kFrames, 0.0F, 0.0F, 1.0F, nullptr);
        checkClose(out.l[static_cast<size_t>(kLatency) + 1], 1.0F, "uppercase .SOFA left");
        checkClose(out.r[static_cast<size_t>(kLatency) + 2], 2.0F, "uppercase .SOFA right");
    }
}

void testSofaE2TrueStereo() {
    const std::string path =
        std::string(EE_CONVOLVER_TESTDATA_DIR) + "/synthetic_true_stereo_e2.sofa";
    std::string note;
    {
        const auto out = runConvolver(path, 100.0F, false, impulse(kFrames), impulse(kFrames),
                                      kFrames, 0.0F, 0.0F, 1.0F, &note);
        checkClose(out.l[static_cast<size_t>(kLatency) + 1], 1.0F, "SOFA E2 m0 LL");
        checkClose(out.r[static_cast<size_t>(kLatency) + 2], 2.0F, "SOFA E2 m0 LR");
        checkClose(out.l[static_cast<size_t>(kLatency) + 3], 3.0F, "SOFA E2 m0 RL");
        checkClose(out.r[static_cast<size_t>(kLatency) + 4], 4.0F, "SOFA E2 m0 RR");
        check(note.find("true stereo (4 channels)") != std::string::npos,
              "SOFA E2 note reports true stereo");
    }
    {
        std::string n2;
        const auto out = runConvolver(path, 100.0F, false, impulse(kFrames), impulse(kFrames),
                                      kFrames, 90.0F, 0.0F, 1.0F, &n2);
        checkClose(out.l[static_cast<size_t>(kLatency) + 1], 2.0F, "SOFA E2 m1 LL");
        checkClose(out.r[static_cast<size_t>(kLatency) + 2], 4.0F, "SOFA E2 m1 LR");
        checkClose(out.l[static_cast<size_t>(kLatency) + 3], 6.0F, "SOFA E2 m1 RL");
        checkClose(out.r[static_cast<size_t>(kLatency) + 4], 8.0F, "SOFA E2 m1 RR");
    }
}

void testBadKernelAndMetadata() {
    {
        const std::string path = gSubDir + "/bad.SOFA";
        writeFile(path, "this is not a SOFA file");
        std::string note;
        const auto out = runConvolver(path, 100.0F, false, zeros(kFrames), zeros(kFrames),
                                      kFrames, 0.0F, 0.0F, 1.0F, &note);
        bool finite = true;
        for (int i = 0; i < kFrames; ++i)
            finite = finite && std::isfinite(out.l[static_cast<size_t>(i)]) &&
                     std::isfinite(out.r[static_cast<size_t>(i)]);
        check(finite, "invalid SOFA keeps output finite");
        check(note.find("No impulse response loaded") != std::string::npos,
              "invalid SOFA note reports failure");
    }
    {
        const std::string path = gSubDir + "/bad.wav";
        writeFile(path, "not a wave file");
        std::string note;
        const auto out = runConvolver(path, 100.0F, false, zeros(kFrames), zeros(kFrames),
                                      kFrames, 0.0F, 0.0F, 1.0F, &note);
        bool finite = true;
        for (int i = 0; i < kFrames; ++i)
            finite = finite && std::isfinite(out.l[static_cast<size_t>(i)]) &&
                     std::isfinite(out.r[static_cast<size_t>(i)]);
        check(finite, "invalid WAV keeps output finite");
        check(note.find("No impulse response loaded") != std::string::npos,
              "invalid WAV note reports failure");
    }
    {
        auto fx = ee::createEffect("convolver");
        check(fx != nullptr, "metadata factory");
        if (!fx) return;
        const auto names = fx->textParamNames();
        check(names.size() == 1 && std::string(names[0]) == "kernelName",
              "kernelName is the Convolver text parameter");
        const auto keys = {"irWidth", "autogain", "dry", "wet", "targetSofaAzimuth",
                           "targetSofaElevation", "targetSofaRadius"};
        for (const char* key : keys) {
            bool found = false;
            for (const auto& p : fx->params())
                if (std::string(p.key) == key) found = true;
            check(found, std::string("param present: ") + key);
        }
        const char* note = fx->note();
        check(note != nullptr && std::string(note).find("WAV") != std::string::npos,
              "initial note mentions WAV/IRS/SOFA");
    }
}

}  // namespace

int main() {
    gSubDir = (std::filesystem::temp_directory_path() /
               ("ee_convolver_test_" + std::to_string(static_cast<long long>(getpid()))))
                  .string();
    std::error_code ec;
    std::filesystem::remove_all(gSubDir, ec);
    std::filesystem::create_directories(gSubDir, ec);

    testWavFormats();
    testMonoAndIrs();
    testTrueStereoRouting();
    testWidth();
    testAutogainAndResampling();
    testLongKernel();
    testSofaE1();
    testSofaE2TrueStereo();
    testBadKernelAndMetadata();

    std::filesystem::remove_all(gSubDir, ec);
    if (gFailures == 0) {
        std::printf("All Convolver tests passed.\n");
        return 0;
    }
    std::fprintf(stderr, "%d Convolver test(s) failed.\n", gFailures);
    return 1;
}
