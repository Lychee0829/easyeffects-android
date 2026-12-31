// EasyEffects Android - spatial effects: convolver, crossfeed, crosstalk
// canceller and stereo tools.
#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <limits>
#include <mutex>
#include <memory>
#include <string>
#include <vector>

#include <mysofa.h>

#include "common.h"
#include "ee/dsp.h"
#include "ee/effect_base.h"
#include "effects/effects.h"
#include "fft.h"

namespace ee {
namespace {

using namespace fx;

// ---------------------------------------------------------------------------
// Impulse response loaders: WAV/IRS containers and SOFA files.
//
// Upstream EasyEffects reads .irs files through libsndfile as WAV container
// files and treats 4-channel kernels as true stereo with channel order
// [L, LR, RL, R], where LR feeds input left into output right and RL feeds
// input right into output left (see zita-convolver impdata_create calls in
// src/convolver_zita.cpp). SOFA files are loaded through libmysofa and the
// measurement nearest to targetSofaAzimuth/Elevation/Radius is selected.
// ---------------------------------------------------------------------------
struct KernelSet {
    // 0 = L  (input left  -> output left)   / SOFA E==1 receiver 0
    // 1 = LR (input left  -> output right)  / SOFA E==2 emitter 0, receiver 1
    // 2 = RL (input right -> output left)   / SOFA E==2 emitter 1, receiver 0
    // 3 = R  (input right -> output right)  / SOFA E==1 receiver 1
    std::vector<float> ch[4];
    int channels = 0;          // 2 (L/R) or 4 (true stereo)
    double sampleRate = 48000.0;
    bool valid = false;
    bool isSofa = false;
    int sofaMeasurements = 0;
    int sofaSelected = 0;
    double sofaAzimuth = 0.0;
    double sofaElevation = 0.0;
    double sofaRadius = 0.0;
    double targetAzimuth = 0.0;
    double targetElevation = 0.0;
    double targetRadius = 1.0;
    bool sofaCheckOk = false;
    std::string sofaDatabase;
};

std::string lowercaseExtension(const std::string& path) {
    const size_t slash = path.find_last_of("/\\");
    const size_t dot = path.find_last_of('.');
    if (dot == std::string::npos || (slash != std::string::npos && dot < slash)) return {};
    std::string ext = path.substr(dot);
    for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return ext;
}

uint32_t readLe32(const unsigned char* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

uint16_t readLe16(const unsigned char* p) {
    return static_cast<uint16_t>(static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8));
}

float decodeWavSample(const unsigned char* p, uint16_t format, uint16_t bits) {
    if (format == 3) {
        if (bits == 32) {
            const uint32_t u = readLe32(p);
            float f = 0.0F;
            std::memcpy(&f, &u, sizeof(f));
            return f;
        }
        if (bits == 64) {
            uint64_t u = 0;
            for (int i = 0; i < 8; ++i) u |= static_cast<uint64_t>(p[i]) << (8 * i);
            double d = 0.0;
            std::memcpy(&d, &u, sizeof(d));
            return static_cast<float>(d);
        }
        return 0.0F;
    }
    switch (bits) {
        case 8:
            return (static_cast<int>(p[0]) - 128) / 128.0F;
        case 16: {
            const int16_t s = static_cast<int16_t>(readLe16(p));
            return static_cast<float>(s) / 32768.0F;
        }
        case 24: {
            int32_t s = static_cast<int32_t>(p[0]) | (static_cast<int32_t>(p[1]) << 8) |
                        (static_cast<int32_t>(p[2]) << 16);
            if (s & 0x800000) s |= ~0xFFFFFF;
            return static_cast<float>(s) / 8388608.0F;
        }
        case 32: {
            const uint32_t u = readLe32(p);
            int32_t s = 0;
            std::memcpy(&s, &u, sizeof(s));
            return static_cast<float>(s) / 2147483648.0F;
        }
        default:
            return 0.0F;
    }
}

// WAV / WAVE_FORMAT_EXTENSIBLE reader. PCM 8/16/24/32, IEEE float 32/64,
// mono/stereo/4-channel. .irs files are WAV-container files upstream, so the
// caller just feeds them here. 4-channel order is [L, LR, RL, R].
bool loadWav(const std::string& path, KernelSet& out, std::string* error = nullptr) {
    auto fail = [&](const std::string& msg) {
        if (error) *error = msg;
        return false;
    };
    std::ifstream f(path, std::ios::binary);
    if (!f) return fail("cannot open file");
    f.seekg(0, std::ios::end);
    const std::streamoff endPos = f.tellg();
    if (endPos < 12) return fail("not a RIFF/WAVE file");
    const uint64_t fileSize = static_cast<uint64_t>(endPos);
    f.seekg(0);
    unsigned char riff[12] = {0};
    if (!f.read(reinterpret_cast<char*>(riff), 12) || std::memcmp(riff, "RIFF", 4) != 0 ||
        std::memcmp(riff + 8, "WAVE", 4) != 0)
        return fail("not a RIFF/WAVE file");

    bool haveFmt = false, haveData = false;
    uint16_t format = 0, channels = 0, bits = 0, validBits = 0, blockAlign = 0;
    uint32_t rate = 0;
    uint64_t dataOffset = 0, dataSize = 0;
    uint64_t pos = 12;
    while (pos + 8 <= fileSize) {
        f.seekg(static_cast<std::streamoff>(pos));
        unsigned char hdr[8] = {0};
        if (!f.read(reinterpret_cast<char*>(hdr), 8)) break;
        const uint64_t chunkSize = readLe32(hdr + 4);
        const uint64_t body = pos + 8;
        if (std::memcmp(hdr, "fmt ", 4) == 0) {
            if (chunkSize < 16 || chunkSize > fileSize - body) return fail("invalid fmt chunk");
            unsigned char fmt[40] = {0};
            const size_t toRead = static_cast<size_t>(std::min<uint64_t>(chunkSize, 40));
            f.seekg(static_cast<std::streamoff>(body));
            if (!f.read(reinterpret_cast<char*>(fmt), static_cast<std::streamsize>(toRead)) ||
                static_cast<size_t>(f.gcount()) != toRead)
                return fail("truncated fmt chunk");
            format = readLe16(fmt);
            channels = readLe16(fmt + 2);
            rate = readLe32(fmt + 4);
            blockAlign = readLe16(fmt + 12);
            bits = readLe16(fmt + 14);
            validBits = bits;
            if (format == 0xFFFE) {
                if (chunkSize < 40) return fail("invalid WAVE_FORMAT_EXTENSIBLE chunk");
                static const unsigned char kGuidTail[12] = {0x00, 0x00, 0x10, 0x00, 0x80, 0x00,
                                                            0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71};
                if (std::memcmp(fmt + 28, kGuidTail, 12) != 0)
                    return fail("unsupported WAVE_FORMAT_EXTENSIBLE subtype");
                format = readLe16(fmt + 24);
                validBits = readLe16(fmt + 18);
                if (validBits == 0) validBits = bits;
            }
            haveFmt = true;
        } else if (std::memcmp(hdr, "data", 4) == 0 && !haveData) {
            dataOffset = body;
            const uint64_t remaining = fileSize > body ? fileSize - body : 0;
            dataSize = (chunkSize == 0xFFFFFFFFu) ? remaining
                                                  : std::min<uint64_t>(chunkSize, remaining);
            haveData = true;
        }
        if (haveFmt && haveData) break;
        if (chunkSize > fileSize - body) break;
        const uint64_t next = body + chunkSize + (chunkSize & 1u);
        if (next <= pos) break;
        pos = next;
    }
    if (!haveFmt || !haveData) return fail("missing fmt or data chunk");
    if (channels != 1 && channels != 2 && channels != 4)
        return fail("unsupported channel count (need mono, stereo or 4-channel)");
    if (rate == 0) return fail("invalid sample rate");
    if (bits == 0 || bits % 8 != 0) return fail("unsupported sample width");
    if (validBits > bits) return fail("invalid valid-bits value");
    const bool pcm = format == 1 && (bits == 8 || bits == 16 || bits == 24 || bits == 32);
    const bool flt = format == 3 && (bits == 32 || bits == 64);
    if (!pcm && !flt) return fail("unsupported WAV sample format");
    const size_t bytesPerSample = bits / 8;
    const size_t frameBytes = static_cast<size_t>(channels) * bytesPerSample;
    if (blockAlign != 0 && blockAlign != frameBytes) return fail("invalid block align");
    if (dataOffset > fileSize || dataSize == 0) return fail("empty data chunk");
    const uint64_t frameCount = dataSize / frameBytes;
    if (frameCount == 0) return fail("empty data chunk");
    if (dataSize > (512ull << 20)) return fail("impulse response file too large");
    const size_t frames = static_cast<size_t>(frameCount);
    const bool four = channels == 4;
    KernelSet result;
    result.channels = four ? 4 : 2;
    result.sampleRate = static_cast<double>(rate);
    result.ch[0].resize(frames);
    result.ch[3].resize(frames);
    if (four) {
        result.ch[1].resize(frames);
        result.ch[2].resize(frames);
    }

    const size_t chunkFrames = std::max<size_t>(1, 65536 / frameBytes);
    std::vector<unsigned char> buf(chunkFrames * frameBytes);
    f.clear();
    f.seekg(static_cast<std::streamoff>(dataOffset));
    size_t done = 0;
    while (done < frames) {
        const size_t n = std::min(frames - done, chunkFrames);
        const size_t bytes = n * frameBytes;
        if (!f.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(bytes)) ||
            static_cast<size_t>(f.gcount()) != bytes)
            return fail("truncated data chunk");
        for (size_t i = 0; i < n; ++i) {
            const unsigned char* frame = buf.data() + i * frameBytes;
            float v[4] = {0.0F, 0.0F, 0.0F, 0.0F};
            for (int c = 0; c < channels; ++c) {
                v[c] = decodeWavSample(frame + static_cast<size_t>(c) * bytesPerSample, format, bits);
                if (!std::isfinite(v[c])) return fail("non-finite sample in impulse response");
            }
            const size_t idx = done + i;
            if (channels == 1) {
                result.ch[0][idx] = v[0];
                result.ch[3][idx] = v[0];
            } else if (channels == 2) {
                result.ch[0][idx] = v[0];
                result.ch[3][idx] = v[1];
            } else {
                result.ch[0][idx] = v[0];
                result.ch[1][idx] = v[1];
                result.ch[2][idx] = v[2];
                result.ch[3][idx] = v[3];
            }
        }
        done += n;
    }
    result.valid = true;
    out = std::move(result);
    return true;
}

// SOFA reader using the vendored libmysofa. E==1 gives stereo (use the two
// receivers when present); R==2 && E==2 gives the 4-channel true-stereo layout
// upstream extracts from Data.IR (M, R, E, N) as
//   L  = (m, r0, e0), LR = (m, r1, e0), RL = (m, r0, e1), R = (m, r1, e1).
bool loadSofa(const std::string& path, double az, double el, double rad, KernelSet& out,
              std::string* error = nullptr) {
    auto fail = [&](const std::string& msg) {
        if (error) *error = msg;
        return false;
    };
    int err = 0;
    MYSOFA_HRTF* hrtf = mysofa_load(path.c_str(), &err);
    if (hrtf == nullptr)
        return fail("libmysofa could not load the file (error " + std::to_string(err) + ")");
    // mysofa_check validates the strict SimpleFreeFieldHRIR layout. Upstream
    // logs a warning and continues because true-stereo (E=2, R=2) SOFA files
    // legitimately do not match that layout, so a failed check is not fatal.
    const bool checkOk = mysofa_check(hrtf) == MYSOFA_OK;
    const size_t M = hrtf->M, R = hrtf->R, E = hrtf->E, N = hrtf->N;
    if (M == 0 || R == 0 || E == 0 || N == 0) {
        mysofa_free(hrtf);
        return fail("SOFA file has empty dimensions");
    }
    const bool simple = (E == 1);
    const bool trueStereo = (E == 2 && R == 2);
    if (!simple && !trueStereo) {
        mysofa_free(hrtf);
        return fail("unsupported SOFA layout (need E=1 or R=2/E=2)");
    }
    const uint64_t total = static_cast<uint64_t>(M) * R * E * N;
    if (total > 0xFFFFFFFFull || hrtf->DataIR.values == nullptr ||
        static_cast<uint64_t>(hrtf->DataIR.elements) < total) {
        mysofa_free(hrtf);
        return fail("SOFA Data.IR is missing or too small");
    }
    double rate = 48000.0;
    if (hrtf->DataSamplingRate.values != nullptr && hrtf->DataSamplingRate.elements > 0) {
        const double r = hrtf->DataSamplingRate.values[0];
        if (std::isfinite(r) && r > 0.0) rate = r;
    }

    // Target selection mirrors upstream: convert positions to cartesian, find
    // the nearest measurement to the target spherical coordinate, then convert
    // back so the selected source position can be reported.
    mysofa_tocartesian(hrtf);
    size_t selected = 0;
    MYSOFA_LOOKUP* lookup = mysofa_lookup_init(hrtf);
    if (lookup != nullptr) {
        float coords[3] = {static_cast<float>(az), static_cast<float>(el), static_cast<float>(rad)};
        mysofa_s2c(coords);
        const int idx = mysofa_lookup(lookup, coords);
        if (idx >= 0 && static_cast<size_t>(idx) < M) selected = static_cast<size_t>(idx);
        mysofa_lookup_free(lookup);
    }
    mysofa_tospherical(hrtf);

    KernelSet result;
    result.sampleRate = rate;
    result.isSofa = true;
    result.sofaMeasurements = static_cast<int>(M);
    result.sofaSelected = static_cast<int>(selected);
    result.sofaCheckOk = checkOk;
    result.targetAzimuth = az;
    result.targetElevation = el;
    result.targetRadius = rad;
    result.channels = trueStereo ? 4 : 2;
    if (hrtf->SourcePosition.values != nullptr &&
        static_cast<uint64_t>(selected + 1) * 3 <= hrtf->SourcePosition.elements) {
        result.sofaAzimuth = hrtf->SourcePosition.values[selected * 3];
        result.sofaElevation = hrtf->SourcePosition.values[selected * 3 + 1];
        result.sofaRadius = hrtf->SourcePosition.values[selected * 3 + 2];
    }
    {
        char dbName[] = "DatabaseName";
        const char* db = mysofa_getAttribute(hrtf->attributes, dbName);
        if (db != nullptr) result.sofaDatabase = db;
    }

    const float* values = hrtf->DataIR.values;
    const float* base = values + selected * R * E * N;
    auto copyChannel = [&](std::vector<float>& dst, size_t offset) -> bool {
        dst.resize(N);
        for (size_t i = 0; i < N; ++i) {
            const float v = base[offset + i];
            if (!std::isfinite(v)) return false;
            dst[i] = v;
        }
        return true;
    };
    bool ok = true;
    if (!trueStereo) {
        ok = copyChannel(result.ch[0], 0);
        if (R > 1) ok = ok && copyChannel(result.ch[3], N);
        else result.ch[3] = result.ch[0];
    } else {
        ok = copyChannel(result.ch[0], 0);
        ok = ok && copyChannel(result.ch[1], (E + 0) * N);  // r1 e0 -> LR
        ok = ok && copyChannel(result.ch[2], (0 * E + 1) * N);  // r0 e1 -> RL
        ok = ok && copyChannel(result.ch[3], (E + 1) * N);  // r1 e1 -> RR
    }
    mysofa_free(hrtf);
    if (!ok) return fail("non-finite sample in SOFA Data.IR");
    result.valid = true;
    out = std::move(result);
    return true;
}

bool loadKernelSet(const std::string& path, double az, double el, double rad, KernelSet& out,
                   std::string* error = nullptr) {
    if (path.empty()) {
        if (error) *error = "empty kernel path";
        return false;
    }
    if (lowercaseExtension(path) == ".sofa") return loadSofa(path, az, el, rad, out, error);
    // .irs files are WAV-container files (handled by loadWav); .wav and any
    // other extension are also attempted as WAV.
    return loadWav(path, out, error);
}

std::string describeKernel(const KernelSet& k) {
    if (!k.valid) return "Load a WAV, IRS or SOFA impulse response via the Kernel text parameter.";
    char buf[512];
    if (k.isSofa) {
        std::snprintf(buf, sizeof(buf),
                      "SOFA%s: measurement %d/%d (az %.1f deg, el %.1f deg, r %.2f m), %s, %.0f Hz.",
                      k.sofaCheckOk ? "" : " (non-standard layout, loaded leniently)",
                      k.sofaSelected + 1, k.sofaMeasurements, k.sofaAzimuth, k.sofaElevation,
                      k.sofaRadius, k.channels == 4 ? "true stereo (4 channels)" : "stereo (2 channels)",
                      k.sampleRate);
    } else {
        std::snprintf(buf, sizeof(buf), "Impulse response: %s, %.0f Hz.",
                      k.channels == 4 ? "WAV/IRS 4-channel true stereo" : "WAV/IRS stereo",
                      k.sampleRate);
    }
    return std::string(buf);
}

std::vector<float> resampleLinear(const std::vector<float>& in, double from, double to) {
    if (in.empty()) return {};
    if (std::fabs(from - to) < 1.0 || from <= 0.0) return in;
    const size_t outLen = static_cast<size_t>(std::ceil(in.size() * to / from));
    std::vector<float> out(outLen);
    for (size_t i = 0; i < outLen; ++i) {
        const double t = i * from / to;
        const size_t i0 = static_cast<size_t>(t);
        const float frac = static_cast<float>(t - i0);
        const float a = i0 < in.size() ? in[i0] : 0.0F;
        const float b = i0 + 1 < in.size() ? in[i0 + 1] : 0.0F;
        out[i] = a + (b - a) * frac;
    }
    return out;
}

// ---------------------------------------------------------------------------
// Convolver: partitioned FFT convolution with WAV/IRS/SOFA impulse responses.
// ---------------------------------------------------------------------------
class Convolver : public EffectBase {
public:
    static constexpr int kBlock = 1024;
    static constexpr int kN = 2 * kBlock;

    Convolver()
        : EffectBase(
              EffectInfo{"convolver", "Convolver", "Spatial",
                         "Applies a WAV, IRS or SOFA impulse response (cabinet, room, HRTF or equalization).",
                         "native"},
              {PC("inputGain", "Input gain", -36, 36, 0, 0.01F, ParamKind::Float, "dB"),
               PC("outputGain", "Output gain", -36, 36, 0, 0.01F, ParamKind::Float, "dB"),
               PC("irWidth", "IR width", 0, 200, 100, 1, ParamKind::Int, "%"),
               PB("autogain", "Autogain", true),
               PC("dry", "Dry", -100, 20, -100, 0.01F, ParamKind::Float, "dB"),
               PC("wet", "Wet", -100, 20, 0, 0.01F, ParamKind::Float, "dB"),
               PC("targetSofaAzimuth", "SOFA azimuth", -180, 180, 0, 1, ParamKind::Float, "deg"),
               PC("targetSofaElevation", "SOFA elevation", -90, 90, 0, 1, ParamKind::Float, "deg"),
               PC("targetSofaRadius", "SOFA radius", 0.1F, 10, 1.0F, 0.01F, ParamKind::Float, "m")}) {
        ixWidth_ = indexOf("irWidth");
        ixAuto_ = indexOf("autogain");
        ixDry_ = indexOf("dry");
        ixWet_ = indexOf("wet");
        ixAz_ = indexOf("targetSofaAzimuth");
        ixEl_ = indexOf("targetSofaElevation");
        ixRad_ = indexOf("targetSofaRadius");
        note_ = describeKernel(kernel_);
    }

    const char* note() const override {
        std::lock_guard<std::mutex> lock(noteMutex_);
        thread_local std::string copy;
        copy = note_;
        return copy.c_str();
    }

    std::span<const char* const> textParamNames() const override { return kTextNames; }

    void setTextParam(std::string_view name, std::string_view value) override {
        if (name != "kernelName") return;
        std::lock_guard<std::mutex> lock(loadMutex_);
        pendingPath_.assign(value);
        pendingLoad_ = true;
    }

    std::string getTextParam(std::string_view name) const override {
        if (name != "kernelName") return {};
        std::lock_guard<std::mutex> lock(loadMutex_);
        return kernelPath_;
    }

    void prepare(double sampleRate, int maxBlock, int channels) override {
        EffectBase::prepare(sampleRate, maxBlock, channels);
        fifo_[0].assign(kN, 0.0F);
        fifo_[1].assign(kN, 0.0F);
        overlap_[0].assign(kBlock, 0.0F);
        overlap_[1].assign(kBlock, 0.0F);
        inBuf_[0].assign(kBlock, 0.0F);
        inBuf_[1].assign(kBlock, 0.0F);
        reset();
    }

    void reset() override {
        for (int c = 0; c < 2; ++c) {
            std::fill(fifo_[c].begin(), fifo_[c].end(), 0.0F);
            std::fill(overlap_[c].begin(), overlap_[c].end(), 0.0F);
            std::fill(inBuf_[c].begin(), inBuf_[c].end(), 0.0F);
        }
        inCount_ = 0;
        fifoRead_ = 0;
        fifoCount_ = 0;
        ringIdx_ = -1;
        for (int c = 0; c < 2; ++c) {
            std::fill(histRe_[c].begin(), histRe_[c].end(), 0.0F);
            std::fill(histIm_[c].begin(), histIm_[c].end(), 0.0F);
        }
        dirty_.store(true, std::memory_order_release);
    }

    void process(float* const* audio, int channels, int frames) noexcept override {
        if (channels <= 0) return;
        maybeLoadKernel();
        if (takeDirty()) {
            try {
                updateConfig();
            } catch (...) {
                clearKernelState();
                setNote("Impulse response could not be processed (out of memory).");
            }
        }
        const float dryLin = dbToLin(dry_);
        const float wetLin = dbToLin(wet_);
        for (int i = 0; i < frames; ++i) {
            float x[2];
            x[0] = audio[0][i];
            x[1] = channels > 1 ? audio[1][i] : x[0];
            float out[2];
            for (int c = 0; c < 2; ++c) {
                out[c] = 0.0F;
                if (fifoCount_ > 0) {
                    out[c] = fifo_[c][static_cast<size_t>(fifoRead_)];
                }
                inBuf_[c][static_cast<size_t>(inCount_)] = x[c];
            }
            if (fifoCount_ > 0) {
                ++fifoRead_;
                if (fifoRead_ >= kN) fifoRead_ = 0;
                --fifoCount_;
            }
            if (++inCount_ == kBlock) {
                processBlock();
                inCount_ = 0;
            }
            for (int c = 0; c < channels; ++c) {
                const int cc = c >= 2 ? 0 : c;
                audio[c][i] = x[cc] * dryLin + out[cc] * wetLin;
            }
        }
    }

private:
    static constexpr const char* kTextNames[1] = {"kernelName"};

    std::string loadedPath() const {
        std::lock_guard<std::mutex> lock(loadMutex_);
        return kernelPath_;
    }

    void setNote(std::string text) {
        std::lock_guard<std::mutex> lock(noteMutex_);
        note_ = std::move(text);
    }

    void markDirty() { dirty_.store(true, std::memory_order_release); }

    void maybeLoadKernel() {
        if (!pendingLoad_.exchange(false, std::memory_order_acq_rel)) return;
        std::string path;
        {
            std::lock_guard<std::mutex> lock(loadMutex_);
            path = pendingPath_;
        }
        KernelSet ks;
        std::string err;
        const double az = value(ixAz_);
        const double el = value(ixEl_);
        const double rad = value(ixRad_);
        if (!loadKernelSet(path, az, el, rad, ks, &err)) {
            {
                std::lock_guard<std::mutex> lock(loadMutex_);
                kernelPath_.clear();
            }
            kernel_ = KernelSet{};
            setNote("No impulse response loaded: " + err);
            markDirty();
            return;
        }
        {
            std::lock_guard<std::mutex> lock(loadMutex_);
            kernelPath_ = path;
        }
        kernel_ = std::move(ks);
        setNote(describeKernel(kernel_));
        markDirty();
    }

    void reloadSofaTargets(double az, double el, double rad) {
        const std::string path = loadedPath();
        if (path.empty()) return;
        KernelSet ks;
        std::string err;
        if (loadSofa(path, az, el, rad, ks, &err)) {
            kernel_ = std::move(ks);
            setNote(describeKernel(kernel_));
        } else {
            kernel_ = KernelSet{};
            {
                std::lock_guard<std::mutex> lock(loadMutex_);
                kernelPath_.clear();
            }
            setNote("SOFA impulse response could not be loaded: " + err);
        }
    }

    void clearKernelState() {
        partitions_ = 0;
        trueStereo_ = false;
        for (int o = 0; o < 2; ++o) {
            for (int i = 0; i < 2; ++i) {
                hRe_[o][i].clear();
                hIm_[o][i].clear();
            }
        }
        for (int c = 0; c < 2; ++c) {
            histRe_[c].clear();
            histIm_[c].clear();
            if (fifo_[c].size() == static_cast<size_t>(kN))
                std::fill(fifo_[c].begin(), fifo_[c].end(), 0.0F);
            if (overlap_[c].size() == static_cast<size_t>(kBlock))
                std::fill(overlap_[c].begin(), overlap_[c].end(), 0.0F);
        }
        ringIdx_ = -1;
        inCount_ = 0;
        fifoRead_ = 0;
        fifoCount_ = 0;
    }

    void updateConfig() {
        irWidth_ = value(ixWidth_);
        autogain_ = valueBool(ixAuto_);
        dry_ = value(ixDry_);
        wet_ = value(ixWet_);
        const double az = value(ixAz_);
        const double el = value(ixEl_);
        const double rad = value(ixRad_);
        // SOFA selection depends on the target coordinates; re-run the lookup
        // when they change (upstream re-runs setup() for the same reason).
        if (kernel_.valid && kernel_.isSofa &&
            (az != kernel_.targetAzimuth || el != kernel_.targetElevation || rad != kernel_.targetRadius)) {
            reloadSofaTargets(az, el, rad);
        }
        if (!kernel_.valid) {
            clearKernelState();
            return;
        }
        const bool trueStereo = kernel_.channels == 4;
        auto resampledLength = [&](const std::vector<float>& v) -> size_t {
            if (v.empty()) return 0;
            if (std::fabs(kernel_.sampleRate - sr_) < 1.0 || kernel_.sampleRate <= 0.0) return v.size();
            const double scaled = static_cast<double>(v.size()) * sr_ / kernel_.sampleRate;
            if (!(scaled > 0.0) || scaled > 1.0e9) return std::numeric_limits<size_t>::max();
            return static_cast<size_t>(std::ceil(scaled));
        };
        size_t estLen = 0;
        for (int c = 0; c < 4; ++c)
            if (!kernel_.ch[c].empty()) estLen = std::max(estLen, resampledLength(kernel_.ch[c]));
        // Approximate working memory: partitioned spectra for the active
        // kernel pairs plus FFT history buffers.
        const size_t maxBytes = static_cast<size_t>(512ull << 20);
        const size_t perSampleBytes = trueStereo ? 112 : 80;
        if (estLen > maxBytes / perSampleBytes) {
            clearKernelState();
            setNote("Impulse response is too long to process in memory.");
            return;
        }

        std::vector<float> k[4];
        size_t len = 0;
        for (int c = 0; c < 4; ++c) {
            if (kernel_.ch[c].empty()) continue;
            k[c] = resampleLinear(kernel_.ch[c], kernel_.sampleRate, sr_);
            len = std::max(len, k[c].size());
        }
        if (len == 0) {
            clearKernelState();
            setNote("Impulse response is empty.");
            return;
        }
        for (int c = 0; c < 4; ++c)
            if (!k[c].empty()) k[c].resize(len, 0.0F);

        // Width: keep the existing mid/side behaviour for stereo kernels. For
        // true-stereo kernels apply zita-convolver's 2x2 matrix width formula.
        const float w = irWidth_ / 100.0F;
        if (!trueStereo) {
            for (size_t i = 0; i < len; ++i) {
                const float mid = 0.5F * (k[0][i] + k[3][i]);
                const float side = 0.5F * (k[0][i] - k[3][i]) * w;
                k[0][i] = mid + side;
                k[3][i] = mid - side;
            }
        } else {
            const float x = (1.0F - w) / (1.0F + w);
            for (size_t i = 0; i < len; ++i) {
                const float ll = k[0][i], lr = k[1][i], rl = k[2][i], rr = k[3][i];
                k[0][i] = ll + x * rr;
                k[3][i] = rr + x * ll;
                k[1][i] = lr - x * rl;
                k[2][i] = rl - x * lr;
            }
        }
        if (autogain_) {
            auto norm = [](std::vector<float>& v) {
                double e = 0.0;
                for (float s : v) e += static_cast<double>(s) * s;
                if (e > 1e-12) {
                    const float g = static_cast<float>(1.0 / std::sqrt(e));
                    for (float& s : v) s *= g;
                }
            };
            for (int c = 0; c < 4; ++c)
                if (!k[c].empty()) norm(k[c]);
        }

        const int pCount = static_cast<int>((len + kBlock - 1) / kBlock);
        if (pCount <= 0) {
            clearKernelState();
            return;
        }
        const size_t total = static_cast<size_t>(pCount) * kN;
        auto build = [&](int outC, int inC, const std::vector<float>& src) {
            std::vector<float>& re = hRe_[outC][inC];
            std::vector<float>& im = hIm_[outC][inC];
            re.assign(total, 0.0F);
            im.assign(total, 0.0F);
            std::vector<float> fr(kN), fi(kN);
            for (int p = 0; p < pCount; ++p) {
                std::fill(fr.begin(), fr.end(), 0.0F);
                std::fill(fi.begin(), fi.end(), 0.0F);
                for (int i = 0; i < kBlock; ++i) {
                    const size_t idx = static_cast<size_t>(p) * kBlock + i;
                    if (idx < src.size()) fr[i] = src[idx];
                }
                fftInPlace(fr, fi, false);
                std::copy(fr.begin(), fr.end(), re.begin() + static_cast<size_t>(p) * kN);
                std::copy(fi.begin(), fi.end(), im.begin() + static_cast<size_t>(p) * kN);
            }
        };
        build(0, 0, k[0]);
        build(1, 1, k[3]);
        if (trueStereo) {
            build(1, 0, k[1]);  // input L -> output R (LR)
            build(0, 1, k[2]);  // input R -> output L (RL)
        } else {
            hRe_[1][0].clear();
            hIm_[1][0].clear();
            hRe_[0][1].clear();
            hIm_[0][1].clear();
        }
        partitions_ = pCount;
        trueStereo_ = trueStereo;
        for (int c = 0; c < 2; ++c) {
            histRe_[c].assign(total, 0.0F);
            histIm_[c].assign(total, 0.0F);
        }
        ringIdx_ = -1;
        inCount_ = 0;
        fifoRead_ = fifoCount_ = 0;
        for (int c = 0; c < 2; ++c) {
            std::fill(fifo_[c].begin(), fifo_[c].end(), 0.0F);
            std::fill(overlap_[c].begin(), overlap_[c].end(), 0.0F);
        }
    }

    void processBlock() {
        if (partitions_ <= 0) {
            for (int c = 0; c < 2; ++c) {
                for (int i = 0; i < kBlock; ++i) {
                    fifo_[c][static_cast<size_t>((fifoRead_ + fifoCount_ + i) % kN)] = 0.0F;
                }
            }
            fifoCount_ = std::min(fifoCount_ + kBlock, kN);
            return;
        }
        ringIdx_ = (ringIdx_ + 1) % partitions_;
        std::vector<float> xRe(kN), xIm(kN), yRe(kN), yIm(kN);
        for (int ic = 0; ic < 2; ++ic) {
            std::fill(xRe.begin(), xRe.end(), 0.0F);
            std::fill(xIm.begin(), xIm.end(), 0.0F);
            for (int i = 0; i < kBlock; ++i) xRe[i] = inBuf_[ic][i];
            fftInPlace(xRe, xIm, false);
            float* histRe = histRe_[ic].data() + static_cast<size_t>(ringIdx_) * kN;
            float* histIm = histIm_[ic].data() + static_cast<size_t>(ringIdx_) * kN;
            std::copy(xRe.begin(), xRe.end(), histRe);
            std::copy(xIm.begin(), xIm.end(), histIm);
        }
        for (int outC = 0; outC < 2; ++outC) {
            std::fill(yRe.begin(), yRe.end(), 0.0F);
            std::fill(yIm.begin(), yIm.end(), 0.0F);
            for (int p = 0; p < partitions_; ++p) {
                int idx = ringIdx_ - p;
                if (idx < 0) idx += partitions_;
                for (int inC = 0; inC < 2; ++inC) {
                    if (!trueStereo_ && inC != outC) continue;
                    const std::vector<float>& hrVec = hRe_[outC][inC];
                    const std::vector<float>& hiVec = hIm_[outC][inC];
                    if (hrVec.empty()) continue;
                    const float* hr = hrVec.data() + static_cast<size_t>(p) * kN;
                    const float* hi = hiVec.data() + static_cast<size_t>(p) * kN;
                    const float* xr = histRe_[inC].data() + static_cast<size_t>(idx) * kN;
                    const float* xi = histIm_[inC].data() + static_cast<size_t>(idx) * kN;
                    for (int n = 0; n < kN; ++n) {
                        yRe[n] += xr[n] * hr[n] - xi[n] * hi[n];
                        yIm[n] += xr[n] * hi[n] + xi[n] * hr[n];
                    }
                }
            }
            fftInPlace(yRe, yIm, true);
            float* fifo = fifo_[outC].data();
            for (int i = 0; i < kBlock; ++i) {
                const float v = yRe[i] + overlap_[outC][i];
                fifo[(fifoRead_ + fifoCount_ + i) % kN] = v;
            }
            for (int i = 0; i < kBlock; ++i) overlap_[outC][i] = yRe[kBlock + i];
        }
        fifoCount_ = std::min(fifoCount_ + kBlock, kN);
    }

    mutable std::mutex loadMutex_;
    mutable std::mutex noteMutex_;
    std::string pendingPath_;
    std::string kernelPath_;
    std::string note_;
    std::atomic<bool> pendingLoad_{false};
    KernelSet kernel_;
    int irWidth_ = 100;
    bool autogain_ = true;
    float dry_ = -100.0F, wet_ = 0.0F;
    uint32_t ixWidth_ = 0, ixAuto_ = 0, ixDry_ = 0, ixWet_ = 0;
    uint32_t ixAz_ = 0, ixEl_ = 0, ixRad_ = 0;
    bool trueStereo_ = false;
    int partitions_ = 0;
    int ringIdx_ = -1;
    int inCount_ = 0;
    int fifoRead_ = 0, fifoCount_ = 0;
    std::vector<float> inBuf_[2], fifo_[2], overlap_[2];
    std::vector<float> hRe_[2][2], hIm_[2][2], histRe_[2], histIm_[2];
};

// ---------------------------------------------------------------------------
// Crossfeed (bs2b-style).
// ---------------------------------------------------------------------------
class Crossfeed : public EffectBase {
public:
    Crossfeed()
        : EffectBase(EffectInfo{"crossfeed", "Crossfeed", "Spatial",
                                "Mixes channels for headphone listening (bs2b algorithm).", "native"},
                     {PC("inputGain", "Input gain", -36, 36, 0, 0.01F, ParamKind::Float, "dB"),
                      PC("outputGain", "Output gain", -36, 36, 0, 0.01F, ParamKind::Float, "dB"),
                      PC("fcut", "Cutoff", 300, 2000, 700, 1, ParamKind::Int, "Hz"),
                      PC("feed", "Feed", 1.0F, 15.0F, 4.5F, 0.1F, ParamKind::Float, "dB"),
                      PC("delay", "Delay", 0, 1000, 0, 1, ParamKind::Float, "us")}) {
        ixFcut_ = indexOf("fcut");
        ixFeed_ = indexOf("feed");
        ixDelay_ = indexOf("delay");
    }

    void prepare(double sampleRate, int maxBlock, int channels) override {
        EffectBase::prepare(sampleRate, maxBlock, channels);
        delay_.prepare(static_cast<int>(sampleRate * 0.002) + 8, 2);
        reset();
    }

    void reset() override {
        delay_.reset();
        dirty_.store(true, std::memory_order_release);
    }

    void process(float* const* audio, int channels, int frames) noexcept override {
        if (takeDirty()) updateConfig();
        if (frames <= 0 || channels <= 0) return;
        for (int i = 0; i < frames; ++i) {
            const float l = audio[0][i];
            const float r = channels > 1 ? audio[1][i] : l;
            delay_.push(0, l);
            delay_.push(1, r);
            const float lpL = filterL_.process(l);
            const float lpR = filterR_.process(r);
            audio[0][i] = l + dbToLin(-feed_) * lpR;
            if (channels > 1) audio[1][i] = r + dbToLin(-feed_) * lpL;
        }
    }

private:
    void updateConfig() {
        filterL_ = designBiquad(FilterShape::LowPass, sr_, value(ixFcut_), 0.5, 0.0);
        filterR_ = filterL_;
        feed_ = value(ixFeed_);
        delaySamples_ = value(ixDelay_) * 1e-6F * static_cast<float>(sr_);
    }

    uint32_t ixFcut_, ixFeed_, ixDelay_;
    Biquad filterL_, filterR_;
    DelayLine delay_;
    float feed_ = 4.5F;
    float delaySamples_ = 0.0F;
};

// ---------------------------------------------------------------------------
// Crosstalk canceller (speaker listening).
// ---------------------------------------------------------------------------
class CrosstalkCanceller : public EffectBase {
public:
    CrosstalkCanceller()
        : EffectBase(EffectInfo{"crosstalk_canceller", "Crosstalk canceller", "Spatial",
                                "Cancels speaker crosstalk for stereo playback.", "native"},
                     {PC("inputGain", "Input gain", -36, 36, 0, 0.01F, ParamKind::Float, "dB"),
                      PC("outputGain", "Output gain", -36, 36, 0, 0.01F, ParamKind::Float, "dB"),
                      PB("phantomCenterOnly", "Phantom center only", false),
                      PC("delayUs", "Delay", 200, 500, 313, 0.1F, ParamKind::Float, "us"),
                      PC("decayDb", "Decay", -6, 0, -2, 0.01F, ParamKind::Float, "dB")}) {
        ixPhantom_ = indexOf("phantomCenterOnly");
        ixDelay_ = indexOf("delayUs");
        ixDecay_ = indexOf("decayDb");
    }

    void prepare(double sampleRate, int maxBlock, int channels) override {
        EffectBase::prepare(sampleRate, maxBlock, channels);
        const int maxDelay = static_cast<int>(sampleRate * 0.001) + 8;
        delayL_.prepare(maxDelay, 1);
        delayR_.prepare(maxDelay, 1);
        delayM_.prepare(maxDelay, 1);
        reset();
    }

    void reset() override {
        delayL_.reset();
        delayR_.reset();
        delayM_.reset();
        dirty_.store(true, std::memory_order_release);
    }

    void process(float* const* audio, int channels, int frames) noexcept override {
        if (takeDirty()) updateConfig();
        if (frames <= 0 || channels < 2) return;
        for (int i = 0; i < frames; ++i) {
            const float l = audio[0][i];
            const float r = audio[1][i];
            if (phantomOnly_) {
                const float mid = 0.5F * (l + r);
                const float side = 0.5F * (l - r);
                delayM_.push(0, mid);
                const float dmid = delayM_.read(0, delaySamples_);
                const float nmid = (mid - decay_ * dmid) / std::max(0.05F, 1.0F - decay_);
                audio[0][i] = nmid + side;
                audio[1][i] = nmid - side;
            } else {
                delayL_.push(0, l);
                delayR_.push(0, r);
                const float dl = delayL_.read(0, delaySamples_);
                const float dr = delayR_.read(0, delaySamples_);
                const float norm = std::max(0.05F, 1.0F - decay_ * decay_);
                audio[0][i] = (l - decay_ * dr) / norm;
                audio[1][i] = (r - decay_ * dl) / norm;
            }
        }
    }

private:
    void updateConfig() {
        phantomOnly_ = valueBool(ixPhantom_);
        delaySamples_ = value(ixDelay_) * 1e-6F * static_cast<float>(sr_);
        decay_ = dbToLin(value(ixDecay_));
    }

    uint32_t ixPhantom_, ixDelay_, ixDecay_;
    DelayLine delayL_, delayR_, delayM_;
    float delaySamples_ = 0.0F;
    float decay_ = 0.8F;
    bool phantomOnly_ = false;
};

// ---------------------------------------------------------------------------
// Stereo tools.
// ---------------------------------------------------------------------------
const char* const kStereoModes[] = {"LR > LR (Stereo Default)", "LR > MS (Stereo to Mid-Side)",
                                    "MS > LR (Mid-Side to Stereo)", "LR > LL (Mono Left Channel)",
                                    "LR > RR (Mono Right Channel)", "LR > L+R (Mono Sum L+R)",
                                    "LR > RL (Stereo Flip Channels)"};

class StereoTools : public EffectBase {
public:
    StereoTools()
        : EffectBase(EffectInfo{"stereo_tools", "Stereo tools", "Spatial",
                                "Stereo width, balance, mid/side controls.", "native"},
                     {PC("inputGain", "Input gain", -36, 36, 0, 0.01F, ParamKind::Float, "dB"),
                      PC("outputGain", "Output gain", -36, 36, 0, 0.01F, ParamKind::Float, "dB"),
                      PC("balanceIn", "Balance in", -1, 1, 0),
                      PC("balanceOut", "Balance out", -1, 1, 0),
                      PB("softclip", "Soft clip", false),
                      PB("mutel", "Mute left", false),
                      PB("muter", "Mute right", false),
                      PB("phasel", "Invert phase left", false),
                      PB("phaser", "Invert phase right", false),
                      PE("mode", "Mode", kStereoModes, 7, 0),
                      PC("slev", "Side level", -36, 36, 0, 0.01F, ParamKind::Float, "dB"),
                      PC("sbal", "Side balance", -1, 1, 0),
                      PC("mlev", "Mid level", -36, 36, 0, 0.01F, ParamKind::Float, "dB"),
                      PC("mpan", "Mid pan", -1, 1, 0),
                      PC("stereoBase", "Stereo base", -1, 1, 0),
                      PC("delay", "Delay", -20, 20, 0, 0.01F, ParamKind::Float, "ms"),
                      PC("scLevel", "Softclip level", 1, 100, 1, 0.01F, ParamKind::Float, ""),
                      PC("stereoPhase", "Stereo phase", 0, 360, 0, 0.01F, ParamKind::Float, "deg"),
                      PC("dry", "Dry", -100, 20, -100, 0.01F, ParamKind::Float, "dB"),
                      PC("wet", "Wet", -100, 20, 0, 0.01F, ParamKind::Float, "dB")}) {
        ixBalIn_ = indexOf("balanceIn");
        ixBalOut_ = indexOf("balanceOut");
        ixSoft_ = indexOf("softclip");
        ixMuteL_ = indexOf("mutel");
        ixMuteR_ = indexOf("muter");
        ixPhaseL_ = indexOf("phasel");
        ixPhaseR_ = indexOf("phaser");
        ixMode_ = indexOf("mode");
        ixSlev_ = indexOf("slev");
        ixSbal_ = indexOf("sbal");
        ixMlev_ = indexOf("mlev");
        ixMpan_ = indexOf("mpan");
        ixBase_ = indexOf("stereoBase");
        ixDelay_ = indexOf("delay");
        ixScLevel_ = indexOf("scLevel");
        ixPhase_ = indexOf("stereoPhase");
        ixDry_ = indexOf("dry");
        ixWet_ = indexOf("wet");
    }

    void prepare(double sampleRate, int maxBlock, int channels) override {
        EffectBase::prepare(sampleRate, maxBlock, channels);
        delay_.prepare(static_cast<int>(sampleRate * 0.025) + 8, 2);
        reset();
    }

    void reset() override {
        delay_.reset();
        dirty_.store(true, std::memory_order_release);
    }

    void process(float* const* audio, int channels, int frames) noexcept override {
        if (takeDirty()) updateConfig();
        if (frames <= 0 || channels < 2) return;
        const float dryLin = dbToLin(dry_);
        const float wetLin = dbToLin(wet_);
        for (int i = 0; i < frames; ++i) {
            const float inL = audio[0][i];
            const float inR = audio[1][i];
            float l = inL, r = inR;
            // Input mode.
            if (mode_ == 2) {
                l = inL + inR;
                r = inL - inR;
            }
            // Balance in.
            if (balIn_ > 0) l *= 1.0F - balIn_;
            else r *= 1.0F + balIn_;
            // Mute flags.
            if (muteL_) l = 0.0F;
            if (muteR_) r = 0.0F;
            // Mid/side processing (only in stereo modes).
            const float mid = 0.5F * (l + r);
            const float side = 0.5F * (l - r);
            const float midGain = dbToLin(mlev_);
            const float sideGain = dbToLin(slev_) * (1.0F + base_);
            float m = mid * midGain;
            float s = side * sideGain;
            // Mid pan.
            if (mpan_ > 0) m *= 1.0F - mpan_;
            // Stereo phase rotation of the side component.
            const float cs = std::cos(phaseRad_), sn = std::sin(phaseRad_);
            const float srot = cs * s + sn * quad_.process(s);
            // Side balance: tilt the side signal toward one channel.
            const float sL = sbal_ > 0 ? srot * (1.0F - sbal_) : srot;
            const float sR = sbal_ < 0 ? srot * (1.0F + sbal_) : srot;
            l = m + sL;
            r = m - sR;
            // Output mode conversions.
            if (mode_ == 1) {
                const float om = 0.5F * (l + r);
                const float os = 0.5F * (l - r);
                l = om;
                r = os;
            } else if (mode_ == 3) {
                r = l;
            } else if (mode_ == 4) {
                l = r;
            } else if (mode_ == 5) {
                const float sum = (l + r);
                l = sum;
                r = sum;
            } else if (mode_ == 6) {
                std::swap(l, r);
            }
            if (phaseL_) l = -l;
            if (phaseR_) r = -r;
            if (balOut_ > 0) l *= 1.0F - balOut_;
            else if (balOut_ < 0) r *= 1.0F + balOut_;
            // Channel delay.
            delay_.push(0, l);
            delay_.push(1, r);
            l = delay_.read(0, delaySamples_);
            r = delay_.read(1, delaySamples_);
            if (soft_) {
                l = std::tanh(l * scLevel_);
                r = std::tanh(r * scLevel_);
            }
            audio[0][i] = inL * dryLin + l * wetLin;
            audio[1][i] = inR * dryLin + r * wetLin;
        }
    }

private:
    void updateConfig() {
        balIn_ = value(ixBalIn_);
        balOut_ = value(ixBalOut_);
        soft_ = valueBool(ixSoft_);
        muteL_ = valueBool(ixMuteL_);
        muteR_ = valueBool(ixMuteR_);
        phaseL_ = valueBool(ixPhaseL_);
        phaseR_ = valueBool(ixPhaseR_);
        mode_ = valueInt(ixMode_);
        slev_ = value(ixSlev_);
        sbal_ = value(ixSbal_);
        mlev_ = value(ixMlev_);
        mpan_ = value(ixMpan_);
        base_ = value(ixBase_);
        delaySamples_ = std::fabs(value(ixDelay_)) * 0.001F * static_cast<float>(sr_);
        scLevel_ = value(ixScLevel_);
        phaseRad_ = value(ixPhase_) * static_cast<float>(kPi) / 180.0F;
        dry_ = value(ixDry_);
        wet_ = value(ixWet_);
    }

    uint32_t ixBalIn_, ixBalOut_, ixSoft_, ixMuteL_, ixMuteR_, ixPhaseL_, ixPhaseR_, ixMode_, ixSlev_, ixSbal_,
        ixMlev_, ixMpan_, ixBase_, ixDelay_, ixScLevel_, ixPhase_, ixDry_, ixWet_;
    float balIn_ = 0, balOut_ = 0, slev_ = 0, sbal_ = 0, mlev_ = 0, mpan_ = 0, base_ = 0, scLevel_ = 1;
    float phaseRad_ = 0, dry_ = -100, wet_ = 0, delaySamples_ = 0;
    bool soft_ = false, muteL_ = false, muteR_ = false, phaseL_ = false, phaseR_ = false;
    int mode_ = 0;
    Biquad quad_{1.0F, 0.0F, 0.0F, 0.0F, 0.0F, 0.0F, 0.0F};
    DelayLine delay_;
};

}  // namespace

std::unique_ptr<Effect> makeConvolver() { return std::make_unique<Convolver>(); }
std::unique_ptr<Effect> makeCrossfeed() { return std::make_unique<Crossfeed>(); }
std::unique_ptr<Effect> makeCrosstalkCanceller() { return std::make_unique<CrosstalkCanceller>(); }
std::unique_ptr<Effect> makeStereoTools() { return std::make_unique<StereoTools>(); }

}  // namespace ee
