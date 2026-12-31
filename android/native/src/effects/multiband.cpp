// EasyEffects Android - multiband compressor, multiband gate and de-esser.
#include <algorithm>
#include <array>
#include <cmath>
#include <deque>
#include <memory>
#include <string>
#include <vector>

#include "common.h"
#include "dynamics.h"
#include "mb_lsp.h"
#include "ee/dsp.h"
#include "ee/effect_base.h"
#include "effects/effects.h"

namespace ee {
namespace {

using namespace fx;

const char* intern(const std::string& s) {
    static std::deque<std::string> pool;
    pool.push_back(s);
    return pool.back().c_str();
}

constexpr int kBands = 8;
constexpr float kSplitDef[7] = {500, 1000, 2000, 4000, 8000, 12000, 16000};
constexpr float kSplitMin[7] = {40, 80, 160, 320, 640, 1280, 2560};

static const char* const kBandModeLabels[] = {"Classic", "Modern", "Linear Phase"};
static const char* const kEnvelopeBoostLabels[] = {"None", "Pink BT", "Pink MT", "Brown BT", "Brown MT"};
static const char* const kSlopeLabels[] = {"6 dB/oct", "12 dB/oct", "18 dB/oct", "24 dB/oct", "48 dB/oct", "72 dB/oct"};
static const char* const kDeesserDetectionLabels[] = {"RMS", "Peak"};
static const char* const kDeesserModeLabels[] = {"Wide", "Split"};
static const char* const kMbSidechainTypeLabels[] = {"Internal", "External", "Link"};
static const char* const kMbSidechainModeLabels[] = {"Peak", "RMS", "LPF", "SMA"};
static const char* const kMbSidechainSourceLabels[] = {"Middle", "Side", "Left", "Right", "Min", "Max"};
static const char* const kMbStereoSplitLabels[] = {"Left/Right", "Right/Left", "Mid/Side", "Side/Mid", "Min", "Max"};
static const char* const kMbCompressionModeLabels[] = {"Downward", "Upward", "Boosting"};

std::vector<ParamDesc> makeMultibandParams(bool gate) {
    std::vector<ParamDesc> p;
    p.push_back(PC("inputGain", "Input gain", -36, 36, 0, 0.01F, ParamKind::Float, "dB"));
    p.push_back(PC("outputGain", "Output gain", -36, 36, 0, 0.01F, ParamKind::Float, "dB"));
    p.push_back(PC("dry", "Dry", -80.01F, 20, -80.01F, 0.01F, ParamKind::Float, "dB"));
    p.push_back(PC("wet", "Wet", -80.01F, 20, 0, 0.01F, ParamKind::Float, "dB"));
    p.push_back(PC("dryWetBalance", "Dry/wet balance", 0, 100, 100, 1, ParamKind::Float, "%"));
    p.push_back(PB("viewSidechain", "View sidechain", false));
    p.push_back(PB("externalSidechainEnabled", "External sidechain enabled", false));
    p.push_back(PB("stereoSplit", "Stereo split", false));
    p.push_back(PC("inputToSidechain", "Input to sidechain", -80.01F, 40, -80.01F, 0.01F, ParamKind::Float, "dB"));
    p.push_back(PC("inputToLink", "Input to link", -80.01F, 40, -80.01F, 0.01F, ParamKind::Float, "dB"));
    p.push_back(PC("sidechainToInput", "Sidechain to input", -80.01F, 40, -80.01F, 0.01F, ParamKind::Float, "dB"));
    p.push_back(PC("sidechainToLink", "Sidechain to link", -80.01F, 40, -80.01F, 0.01F, ParamKind::Float, "dB"));
    p.push_back(PC("linkToSidechain", "Link to sidechain", -80.01F, 40, -80.01F, 0.01F, ParamKind::Float, "dB"));
    p.push_back(PC("linkToInput", "Link to input", -80.01F, 40, -80.01F, 0.01F, ParamKind::Float, "dB"));
    if (gate) {
        p.push_back(PE("gateMode", "Gate mode", kBandModeLabels, 3, 1));
    } else {
        p.push_back(PE("compressorMode", "Compressor mode", kBandModeLabels, 3, 1));
    }
    p.push_back(PE("envelopeBoost", "Envelope boost", kEnvelopeBoostLabels, 5, 0));
    p.push_back(PE("slope", "Slope", kSlopeLabels, 6, 4));
    for (int i = 0; i < 7; ++i) {
        const std::string n = std::to_string(i + 1);
        p.push_back(PB(intern("band" + n + "Enable"), intern("Band " + n + " enable"), i < 3));
    }
    for (int i = 0; i < 7; ++i) {
        const std::string n = std::to_string(i + 1);
        p.push_back(PC(intern("band" + n + "SplitFrequency"), intern("Band " + n + " split"), 10, 20000,
                       kSplitDef[i], 1, ParamKind::Float, "Hz", true));
    }
    for (int b = 0; b < kBands; ++b) {
        const std::string pf = "band" + std::to_string(b);
        auto key = [&](const char* k) { return intern(pf + k); };
        auto lab = [&](const char* l) { return intern("B" + std::to_string(b + 1) + " " + l); };
        p.push_back(PE(key("SidechainType"), lab("Sidechain type"), kMbSidechainTypeLabels, 3, 0));
        p.push_back(PE(key("SidechainMode"), lab("Sidechain mode"), kMbSidechainModeLabels, 4, 1));
        p.push_back(PE(key("SidechainSource"), lab("Sidechain source"), kMbSidechainSourceLabels, 6, 0));
        p.push_back(PE(key("StereoSplitSource"), lab("Stereo split source"), kMbStereoSplitLabels, 6, 0));
        p.push_back(PC(key("SidechainLookahead"), lab("Lookahead"), 0, 20, 0, 0.01F, ParamKind::Float, "ms"));
        p.push_back(PC(key("SidechainReactivity"), lab("Reactivity"), 0, 250, 10, 0.1F, ParamKind::Float, "ms"));
        p.push_back(PC(key("SidechainPreamp"), lab("Sidechain preamp"), -80.01F, 40, 0, 0.01F, ParamKind::Float, "dB"));
        p.push_back(PB(key("SidechainCustomLowcutFilter"), lab("Custom lowcut"), false));
        p.push_back(PB(key("SidechainCustomHighcutFilter"), lab("Custom highcut"), false));
        const float lowDef = b == 0 ? 10.0F : kSplitDef[b - 1];
        const float highDef = b < 7 ? kSplitDef[b] : 20000.0F;
        p.push_back(PC(key("SidechainLowcutFrequency"), lab("Lowcut"), 10, 20000, lowDef, 1, ParamKind::Float, "Hz", true));
        p.push_back(PC(key("SidechainHighcutFrequency"), lab("Highcut"), 10, 20000, highDef, 1, ParamKind::Float, "Hz", true));
        if (gate) {
            p.push_back(PB(key("GateEnable"), lab("Enable"), true));
            p.push_back(PB(key("Solo"), lab("Solo"), false));
            p.push_back(PB(key("Mute"), lab("Mute"), false));
            p.push_back(PC(key("AttackTime"), lab("Attack"), 0, 2000, 20, 0.01F, ParamKind::Float, "ms"));
            p.push_back(PC(key("ReleaseTime"), lab("Release"), 0, 5000, 100, 0.01F, ParamKind::Float, "ms"));
            p.push_back(PC(key("HoldTime"), lab("Hold"), 0, 1000, 0, 0.01F, ParamKind::Float, "ms"));
            p.push_back(PB(key("Hysteresis"), lab("Hysteresis"), false));
            p.push_back(PC(key("HysteresisThreshold"), lab("Hysteresis threshold"), -60, 0, -12, 0.01F, ParamKind::Float, "dB"));
            p.push_back(PC(key("HysteresisZone"), lab("Hysteresis zone"), -60, 0, -6, 0.01F, ParamKind::Float, "dB"));
            p.push_back(PC(key("CurveThreshold"), lab("Curve threshold"), -60, 0, -24, 0.01F, ParamKind::Float, "dB"));
            p.push_back(PC(key("CurveZone"), lab("Curve zone"), -60, 0, -6, 0.01F, ParamKind::Float, "dB"));
            p.push_back(PC(key("Reduction"), lab("Reduction"), -72, 72, -24, 0.01F, ParamKind::Float, "dB"));
            p.push_back(PC(key("Makeup"), lab("Makeup"), -60, 60, 0, 0.01F, ParamKind::Float, "dB"));
        } else {
            p.push_back(PB(key("CompressorEnable"), lab("Enable"), true));
            p.push_back(PB(key("Solo"), lab("Solo"), false));
            p.push_back(PB(key("Mute"), lab("Mute"), false));
            p.push_back(PE(key("CompressionMode"), lab("Mode"), kMbCompressionModeLabels, 3, 0));
            p.push_back(PC(key("AttackThreshold"), lab("Attack threshold"), -60, 0, -12, 0.01F, ParamKind::Float, "dB"));
            p.push_back(PC(key("AttackTime"), lab("Attack"), 0, 2000, 20, 0.01F, ParamKind::Float, "ms"));
            p.push_back(PC(key("ReleaseThreshold"), lab("Release threshold"), -80.01F, 36, -80.01F, 0.01F, ParamKind::Float, "dB"));
            p.push_back(PC(key("ReleaseTime"), lab("Release"), 0, 5000, 100, 0.01F, ParamKind::Float, "ms"));
            p.push_back(PC(key("HoldTime"), lab("Hold"), 0, 1000, 0, 0.01F, ParamKind::Float, "ms"));
            p.push_back(PC(key("Ratio"), lab("Ratio"), 1, 100, 1, 0.01F, ParamKind::Float, ":1"));
            p.push_back(PC(key("Knee"), lab("Knee"), -24, 0, -6, 0.01F, ParamKind::Float, "dB"));
            p.push_back(PC(key("BoostThreshold"), lab("Boost threshold"), -120, -60, -72, 0.01F, ParamKind::Float, "dB"));
            p.push_back(PC(key("BoostAmount"), lab("Boost amount"), -72, 72, 6, 0.01F, ParamKind::Float, "dB"));
            p.push_back(PC(key("Makeup"), lab("Makeup"), -60, 60, 0, 0.01F, ParamKind::Float, "dB"));
        }
    }
    return p;
}

// ---------------------------------------------------------------------------
// Multiband compressor / gate, faithful to LSP sc_mb_compressor_stereo and
// sc_mb_gate_stereo semantics (lsp-plugins mb_compressor / mb_gate).
// Classic = LSP IIR Crossover (+ dry all-pass EQ), Modern = LSP DynamicFilters
// chain, Linear Phase = Classic-chain approximation (no FFT latency).
// ---------------------------------------------------------------------------
namespace mbimpl {

using namespace mblsp;

constexpr float kMinus36Db = 0.0158489319f;
constexpr float kEnvBoostFreq = 10.0f;
constexpr float kMinKnee = 0.0630957f;
constexpr float kInf = 1e30f;

inline float dbToLin(float db) { return std::pow(10.0f, db * 0.05f); }

inline uint32_t msToSamples(float sr, float ms) {
    const float v = ms * 0.001f * sr;
    return v > 0.0f ? static_cast<uint32_t>(v) : 0u;
}

inline float tauFromMs(float sr, float ms) {
    const float n = ms * 0.001f * sr;
    return n > 0.0f ? 1.0f - std::exp(std::log(1.0f - std::sqrt(0.5f)) / n) : 1.0f;
}

enum XfKind { XF_LPF = 0, XF_HPF = 1, XF_APF = 2 };

inline int xoverOrderLpHp(int slopeIdx) {
    static const int t[6] = {1, 2, 3, 1, 2, 3};
    return t[std::min(std::max(slopeIdx, 0), 5)];
}
// crossover LPF-chain all-pass order (select_slope(APF))
inline int xoverOrderApfChain(int slopeIdx) {
    static const int t[6] = {1, 1, 2, 1, 2, 3};
    return t[std::min(std::max(slopeIdx, 0), 5)];
}

inline float xoverQuality(int slopeIdx) { return slopeIdx == 2 ? 1.0f : 0.0f; }

inline FilterParams crossoverFilter(XfKind kind, int slopeIdx, float freq, float gain) {
    FilterParams fp;
    fp.freq = freq;
    fp.freq2 = freq;
    fp.gain = gain;
    fp.quality = xoverQuality(slopeIdx);
    const bool lrx = slopeIdx >= 3;
    if (kind == XF_LPF) {
        fp.type = lrx ? FT_BT_LRX_LOPASS : FT_BT_RLC_LOPASS;
        fp.slope = xoverOrderLpHp(slopeIdx);
    } else if (kind == XF_HPF) {
        fp.type = lrx ? FT_BT_LRX_HIPASS : FT_BT_RLC_HIPASS;
        fp.slope = xoverOrderLpHp(slopeIdx);
        if (slopeIdx == 1) fp.gain = -gain;  // select_gain: only 12 dB (and PD12) inverts HPF
    } else {
        if (slopeIdx == 0) {
            fp.type = FT_AMPLIFIER;
            fp.slope = 1;
        } else {
            fp.type = lrx ? FT_BT_LRX_ALLPASS : FT_BT_RLC_ALLPASS;
            fp.slope = xoverOrderApfChain(slopeIdx);
        }
    }
    return fp;
}

// dspu::Crossover::get_allpass(): type = select_filter(APF), slope = select_slope(LPF)
inline FilterParams dryAllpassParams(int slopeIdx, float freq) {
    FilterParams fp;
    fp.freq = freq;
    fp.freq2 = freq;
    fp.gain = 1.0f;
    fp.quality = xoverQuality(slopeIdx);
    if (slopeIdx == 0) {
        fp.type = FT_AMPLIFIER;
        fp.slope = 1;
    } else {
        fp.type = (slopeIdx >= 3) ? FT_BT_LRX_ALLPASS : FT_BT_RLC_ALLPASS;
        fp.slope = xoverOrderLpHp(slopeIdx);
    }
    return fp;
}

// modern_xover_params: kind 0 = LOSHELF, 1 = HISHELF, 2 = LADDER
inline FilterParams modernParams(int kind, int slopeIdx, float freq1, float freq2) {
    FilterParams fp;
    fp.freq = freq1;
    fp.freq2 = freq2;
    fp.gain = 1.0f;
    fp.quality = 0.0f;
    const bool lrx = slopeIdx >= 3;
    const int lrxOrder = (slopeIdx == 3) ? 1 : (slopeIdx == 4 ? 2 : 4);
    if (kind == 0) fp.type = lrx ? FT_BT_LRX_LOSHELF : FT_BT_RLC_LOSHELF;
    else if (kind == 1) fp.type = lrx ? FT_BT_LRX_HISHELF : FT_BT_RLC_HISHELF;
    else fp.type = lrx ? FT_BT_LRX_LADDERPASS : FT_BT_RLC_LADDERPASS;
    fp.slope = lrx ? lrxOrder : (slopeIdx + 1);
    return fp;
}

inline FilterParams scFilterParams(bool hipass, int slopeIdx, float freq) {
    FilterParams fp;
    fp.freq = freq;
    fp.freq2 = freq;
    fp.gain = 1.0f;
    const bool lrx = slopeIdx >= 3;
    fp.type = lrx ? (hipass ? FT_BT_LRX_HIPASS : FT_BT_LRX_LOPASS) : (hipass ? FT_BT_RLC_HIPASS : FT_BT_RLC_LOPASS);
    fp.slope = (slopeIdx == 0 || slopeIdx == 1) ? slopeIdx + 1 : (slopeIdx == 2 ? 3 : (slopeIdx == 3 ? 1 : (slopeIdx == 4 ? 2 : 4)));
    fp.quality = (slopeIdx == 2) ? 1.0f : 0.0f;
    return fp;
}

inline FilterParams envBoostParams(int envMode) {
    FilterParams fp;
    fp.freq = kEnvBoostFreq;
    fp.freq2 = 0.0f;
    fp.gain = 1.0f;
    fp.quality = 0.0f;
    fp.slope = 1;
    switch (envMode) {
        case 1: fp.type = FT_BT_RLC_ENVELOPE; fp.slope = 1; break;  // Pink BT
        case 2: fp.type = FT_MT_RLC_ENVELOPE; fp.slope = 1; break;  // Pink MT
        case 3: fp.type = FT_BT_RLC_ENVELOPE; fp.slope = 2; break;  // Brown BT
        case 4: fp.type = FT_MT_RLC_ENVELOPE; fp.slope = 2; break;  // Brown MT
        default: fp.type = FT_NONE; fp.slope = 1; break;
    }
    return fp;
}

struct FilterChain {
    std::vector<Filter> f;
    int count = 0;
    void reserve(int n) { f.resize(static_cast<size_t>(n)); }
    void set(int n, const std::vector<FilterParams>& ps, float sr) {
        count = n;
        for (int i = 0; i < count && i < static_cast<int>(f.size()); ++i) f[i].configure(ps[i], sr);
    }
    void reset() { for (int i = 0; i < count; ++i) f[i].reset(); }
    inline float process(float x) {
        for (int i = 0; i < count; ++i) x = f[i].process(x);
        return x;
    }
};

struct DelayLine {
    std::vector<float> buf;
    int cap = 0, pos = 0;
    void init(int capacity) {
        cap = std::max(capacity, 1);
        buf.assign(static_cast<size_t>(cap), 0.0f);
        pos = 0;
    }
    void reset() {
        std::fill(buf.begin(), buf.end(), 0.0f);
        pos = 0;
    }
    inline float process(float x, int delay) {
        if (delay <= 0) return x;
        if (delay > cap) delay = cap;
        buf[static_cast<size_t>(pos)] = x;
        int r = pos - delay;
        if (r < 0) r += cap;
        pos = (pos + 1 == cap) ? 0 : pos + 1;
        return buf[static_cast<size_t>(r)];
    }
};

struct Detector {
    std::vector<float> ring;
    int n = 1, pos = 0;
    double sum = 0.0;
    float lpf = 0.0f, tau = 1.0f;
    void init(int maxWindow) {
        ring.assign(static_cast<size_t>(std::max(maxWindow, 1)), 0.0f);
        n = 1; pos = 0; sum = 0.0; lpf = 0.0f; tau = 1.0f;
    }
    void reset(int window) {
        n = std::min(std::max(window, 1), static_cast<int>(ring.size()));
        pos = 0; sum = 0.0; lpf = 0.0f;
        tau = 1.0f - std::exp(std::log(1.0f - 0.70710678f) / static_cast<float>(n));
        std::fill(ring.begin(), ring.end(), 0.0f);
    }
    inline float process(int mode, float x) {
        switch (mode) {
            case 1: {
                const float old = ring[static_cast<size_t>(pos)];
                sum += double(x) * double(x) - double(old) * double(old);
                ring[static_cast<size_t>(pos)] = x;
                pos = (pos + 1 == n) ? 0 : pos + 1;
                return static_cast<float>(std::sqrt(std::max(sum / double(n), 0.0)));
            }
            case 2:
                lpf += tau * (x - lpf);
                return std::max(lpf, 0.0f);
            case 3: {
                const float old = ring[static_cast<size_t>(pos)];
                sum += double(x) - double(old);
                ring[static_cast<size_t>(pos)] = x;
                pos = (pos + 1 == n) ? 0 : pos + 1;
                return static_cast<float>(std::max(sum / double(n), 0.0));
            }
            default:
                return x;
        }
    }
};

struct CompKnee {
    float start = 1.0f, end = 1.0f, gain = 1.0f, tilt0 = 0.0f, tilt1 = 0.0f;
    float herm[3] = {0.0f, 0.0f, 0.0f};
};

inline void hermiteQuadratic(float* p, float x0, float y0, float k0, float x1, float k1) {
    if (x1 == x0) {
        p[0] = 0.0f; p[1] = 0.0f; p[2] = y0;
        return;
    }
    const float p0 = (k0 - k1) * 0.5f / (x0 - x1);
    p[0] = p0;
    p[1] = k0 - 2.0f * p0 * x0;
    p[2] = y0 - (p0 * x0 + p[1]) * x0;
}

inline float compGainAt(const CompKnee& k, float x) {
    if (x <= k.start) return k.gain;
    const float lx = std::log(x);
    if (x >= k.end) return std::exp(lx * k.tilt0 + k.tilt1);
    return std::exp((k.herm[0] * lx + k.herm[1]) * lx + k.herm[2]);
}

struct CompState {
    float env = 0.0f, peak = 0.0f;
    uint32_t hold = 0, nHold = 0;
    float tauAtt = 1.0f, tauRel = 1.0f, relThresh = 0.0f, makeup = 1.0f;
    CompKnee k[2];

    void reset() { env = 0.0f; peak = 0.0f; hold = 0; }

    void update(float sr, int mode, float attackThr, float releaseLin, float ratio, float knee,
                float boostThr, float attMs, float relMs, float holdMs, float mk) {
        tauAtt = tauFromMs(sr, attMs);
        tauRel = tauFromMs(sr, relMs);
        nHold = msToSamples(sr, holdMs);
        relThresh = releaseLin * attackThr;
        makeup = mk;
        const float att = std::max(attackThr, 1e-9f);
        const float boost = std::max(boostThr, 1e-9f);
        const float kn = std::min(std::max(knee, kMinKnee), 0.999999f);
        const float r = std::max(ratio, 1.0f);

        if (mode == 1) {  // Upward
            const float rr = 1.0f / r;
            const float th1 = std::log(att);
            const float th2 = std::log(boost);
            const float b = (rr - 1.0f) * (th2 - th1);
            k[0].start = att * kn; k[0].end = att / kn; k[0].gain = 1.0f;
            k[0].tilt0 = 1.0f - rr; k[0].tilt1 = (rr - 1.0f) * th1;
            k[1].start = boost * kn; k[1].end = boost / kn; k[1].gain = std::exp(b);
            k[1].tilt0 = rr - 1.0f; k[1].tilt1 = (1.0f - rr) * th1;
            hermiteQuadratic(k[0].herm, std::log(k[0].start), 0.0f, 0.0f, std::log(k[0].end), k[0].tilt0);
            hermiteQuadratic(k[1].herm, std::log(k[1].start), b, 0.0f, std::log(k[1].end), k[1].tilt0);
        } else if (mode == 2) {  // Boosting
            const float rr = 1.0f / std::max(r, 1.0f + 1e-5f);
            const float b = std::log(boost);
            const float th1 = std::log(att);
            const float th2 = th1 + b / (rr - 1.0f);
            const float eth2 = std::exp(th2);
            if (boost >= 1.0f) {
                k[0].start = att * kn; k[0].end = att / kn; k[0].gain = 1.0f;
                k[0].tilt0 = 1.0f - rr; k[0].tilt1 = (rr - 1.0f) * th1;
                k[1].start = eth2 * kn; k[1].end = eth2 / kn; k[1].gain = boost;
                k[1].tilt0 = rr - 1.0f; k[1].tilt1 = (1.0f - rr) * th1;
                hermiteQuadratic(k[0].herm, std::log(k[0].start), 0.0f, 0.0f, std::log(k[0].end), k[0].tilt0);
                hermiteQuadratic(k[1].herm, std::log(k[1].start), b, 0.0f, std::log(k[1].end), k[1].tilt0);
            } else {
                k[0].start = att * kn; k[0].end = att / kn; k[0].gain = 1.0f;
                k[0].tilt0 = rr - 1.0f; k[0].tilt1 = (1.0f - rr) * th1;
                k[1].start = eth2 * kn; k[1].end = eth2 / kn; k[1].gain = 1.0f;
                k[1].tilt0 = 1.0f - rr; k[1].tilt1 = (rr - 1.0f) * th2;
                hermiteQuadratic(k[0].herm, std::log(k[0].start), 0.0f, 0.0f, std::log(k[0].end), k[0].tilt0);
                hermiteQuadratic(k[1].herm, std::log(k[1].start), 0.0f, 0.0f, std::log(k[1].end), k[1].tilt0);
            }
        } else {  // Downward
            const float rr = 1.0f / r;
            const float th1 = std::log(att);
            k[0].start = att * kn; k[0].end = att / kn; k[0].gain = 1.0f;
            k[0].tilt0 = rr - 1.0f; k[0].tilt1 = (1.0f - rr) * th1;
            k[1].start = kInf; k[1].end = kInf; k[1].gain = 1.0f;
            k[1].tilt0 = 0.0f; k[1].tilt1 = 0.0f;
            k[1].herm[0] = 0.0f; k[1].herm[1] = 0.0f; k[1].herm[2] = 0.0f;
            hermiteQuadratic(k[0].herm, std::log(k[0].start), 0.0f, 0.0f, std::log(k[0].end), k[0].tilt0);
        }
    }

    inline float process(float s) {
        const float d = s - env;
        if (d < 0.0f) {
            if (hold > 0) {
                --hold;
            } else {
                env += ((env > relThresh) ? tauRel : tauAtt) * d;
                peak = env;
            }
        } else {
            env += tauAtt * d;
            if (env >= peak) {
                peak = env;
                hold = nHold;
            }
        }
        const float x = std::fabs(env);
        return compGainAt(k[0], x) * compGainAt(k[1], x);
    }
};

inline void hermiteCubic(float* p, float x0, float y0, float k0, float x1, float y1, float k1) {
    const float dx = x1 - x0;
    const float dy = y1 - y0;
    const float kx = dy / dx;
    const float xx1 = x1 * x1;
    const float a = ((k0 + k1) * dx - 2.0f * dy) / (dx * dx * dx);
    const float b = (kx - k0 + a * ((2.0f * x0 - x1) * x0 - xx1)) / dx;
    const float c = kx - a * (xx1 + (x0 + x1) * x0) - b * (x0 + x1);
    const float d = y0 - x0 * (c + x0 * (b + x0 * a));
    p[0] = a; p[1] = b; p[2] = c; p[3] = d;
}

struct GateKnee {
    float start = 1.0f, end = 1.0f, gainStart = 1.0f, gainEnd = 1.0f;
    float herm[4] = {0.0f, 0.0f, 0.0f, 0.0f};
};

inline float gateGainAt(const GateKnee& k, float x) {
    if (x <= k.start) return k.gainStart;
    if (x >= k.end) return k.gainEnd;
    const float lx = std::log(x);
    return std::exp(((k.herm[0] * lx + k.herm[1]) * lx + k.herm[2]) * lx + k.herm[3]);
}

struct GateState {
    float env = 0.0f, peak = 0.0f;
    uint32_t hold = 0, nHold = 0;
    int curve = 0;
    float tauAtt = 1.0f, tauRel = 1.0f, makeup = 1.0f;
    GateKnee k[2];

    void reset() { env = 0.0f; peak = 0.0f; hold = 0; curve = 0; }

    static void setupKnee(GateKnee& k, float thresh, float zone, float reduction) {
        const float t = std::max(thresh, 1e-9f);
        const float z = std::max(zone, 1e-6f);
        k.start = t * z;
        k.end = t;
        k.gainStart = (reduction <= 1.0f) ? std::max(reduction, 1e-9f) : 1.0f;
        k.gainEnd = (reduction <= 1.0f) ? 1.0f : 1.0f / std::max(reduction, 1e-9f);
        float x0 = std::log(k.start);
        const float x1 = std::log(k.end);
        if (x1 - x0 < 1e-5f) x0 = x1 - 1e-5f;
        hermiteCubic(k.herm, x0, std::log(k.gainStart), 0.0f, x1, std::log(k.gainEnd), 0.0f);
    }

    void update(float sr, float thresh, float hthresh, float zone, float hzone, float reduction,
                float attMs, float relMs, float holdMs, float mk) {
        tauAtt = tauFromMs(sr, attMs);
        tauRel = tauFromMs(sr, relMs);
        nHold = msToSamples(sr, holdMs);
        makeup = mk;
        setupKnee(k[0], thresh, zone, reduction);
        setupKnee(k[1], hthresh, hzone, reduction);
    }

    inline float process(float s) {
        const float d = s - env;
        if (d < 0.0f) {
            if (hold > 0) {
                --hold;
            } else {
                env += tauRel * d;
                peak = env;
            }
        } else {
            env += tauAtt * d;
            if (env >= peak) {
                peak = env;
                hold = nHold;
            }
        }
        const float x = std::fabs(env);
        const float g = gateGainAt(k[curve], x);
        if (curve == 0) {
            if (env > k[0].end) curve = 1;
        } else {
            if (env < k[1].start) curve = 0;
        }
        return g;
    }
};

enum ScSource { SCS_MIDDLE = 0, SCS_SIDE = 1, SCS_LEFT = 2, SCS_RIGHT = 3, SCS_AMIN = 4, SCS_AMAX = 5 };

inline int decodeSidechainSource(int source, bool split, int channel) {
    if (!split) {
        switch (source) {
            case 0: return SCS_MIDDLE;
            case 1: return SCS_SIDE;
            case 2: return SCS_LEFT;
            case 3: return SCS_RIGHT;
            case 4: return SCS_AMIN;
            case 5: return SCS_AMAX;
            default: break;
        }
        return SCS_MIDDLE;
    }
    if (channel == 0) {
        switch (source) {
            case 0: return SCS_LEFT;
            case 1: return SCS_RIGHT;
            case 2: return SCS_MIDDLE;
            case 3: return SCS_SIDE;
            case 4: return SCS_AMIN;
            case 5: return SCS_AMAX;
            default: break;
        }
    } else {
        switch (source) {
            case 0: return SCS_RIGHT;
            case 1: return SCS_LEFT;
            case 2: return SCS_SIDE;
            case 3: return SCS_MIDDLE;
            case 4: return SCS_AMIN;
            case 5: return SCS_AMAX;
            default: break;
        }
    }
    return SCS_MIDDLE;
}

inline float selectScSample(int src, float l, float r) {
    switch (src) {
        case SCS_LEFT: return l;
        case SCS_RIGHT: return r;
        case SCS_MIDDLE: return (l + r) * 0.5f;
        case SCS_SIDE: return (l - r) * 0.5f;
        case SCS_AMIN: return (std::fabs(l) < std::fabs(r)) ? l : r;
        case SCS_AMAX: return (std::fabs(r) < std::fabs(l)) ? l : r;
        default: return (l + r) * 0.5f;
    }
}

struct BandCfg {
    int scType = 0, scMode = 1, scSource = 0, scSplitSource = 0;
    float lookMs = 0.0f, reactMs = 10.0f, preampDb = 0.0f;
    bool custHCF = false, custLCF = false;
    float hcfHz = 10000.0f, lcfHz = 20.0f;
    bool enable = true, solo = false, mute = false;
    float attMs = 20.0f, relMs = 100.0f, holdMs = 0.0f, makeupDb = 0.0f;
    int compMode = 0;
    float attThDb = -12.0f, relThDb = -80.01f, ratio = 1.0f, kneeDb = -6.0f, boostThDb = -72.0f, boostAmtDb = 6.0f;
    bool hyst = false;
    float hystThDb = -12.0f, hystZoneDb = -6.0f, curveThDb = -24.0f, curveZoneDb = -6.0f, reductionDb = -24.0f;
};

struct PlanBand {
    int band = 0;
    float fStart = 0.0f, fEnd = 0.0f;
    bool enabled = false;
    bool mute = false;
    int scType = 0, scMode = 1, scSrc0 = SCS_MIDDLE, scSrc1 = SCS_MIDDLE;
    int look = 0;
    int reactWindow = 1;
    float preamp = 1.0f;
    float makeup = 1.0f;
    Filter eq[2][2];
    Detector det[2];
    DelayLine scDelay[2];
    CompState comp[2];
    GateState gate[2];
    Filter dyn[2];
    FilterChain cxLpf[2];
    Filter cxHpf[2];
};

}  // namespace mbimpl

class MultibandEffect : public EffectBase {
public:
    explicit MultibandEffect(bool gate)
        : EffectBase(EffectInfo{gate ? "multiband_gate" : "multiband_compressor",
                                gate ? "Multiband gate" : "Multiband compressor", "Dynamics",
                                gate ? "Noise gating split over up to 8 frequency bands."
                                     : "Compression split over up to 8 frequency bands.",
                                "native"},
                     makeMultibandParams(gate)),
          gate_(gate) {
        ixMode_ = gate ? indexOf("gateMode") : indexOf("compressorMode");
        ixInputGain_ = indexOf("inputGain");
        ixOutputGain_ = indexOf("outputGain");
        ixDry_ = indexOf("dry");
        ixWet_ = indexOf("wet");
        ixBalance_ = indexOf("dryWetBalance");
        ixEnvBoost_ = indexOf("envelopeBoost");
        ixSlope_ = indexOf("slope");
        ixStereo_ = indexOf("stereoSplit");
        ixExtSc_ = indexOf("externalSidechainEnabled");
        ixIn2Sc_ = indexOf("inputToSidechain");
        ixIn2Link_ = indexOf("inputToLink");
        for (int i = 0; i < 7; ++i) {
            ixBandEnable_[i] = indexOf(("band" + std::to_string(i + 1) + "Enable").c_str());
            ixSplit_[i] = indexOf(("band" + std::to_string(i + 1) + "SplitFrequency").c_str());
        }
        for (int b = 0; b < kBands; ++b) {
            const std::string pf = "band" + std::to_string(b);
            auto ix = [&](const char* k) { return indexOf(pf + k); };
            ixScType_[b] = ix("SidechainType");
            ixScMode_[b] = ix("SidechainMode");
            ixScSource_[b] = ix("SidechainSource");
            ixScSplitSource_[b] = ix("StereoSplitSource");
            ixScLook_[b] = ix("SidechainLookahead");
            ixScReact_[b] = ix("SidechainReactivity");
            ixScPreamp_[b] = ix("SidechainPreamp");
            ixScCustHCF_[b] = ix("SidechainCustomHighcutFilter");
            ixScCustLCF_[b] = ix("SidechainCustomLowcutFilter");
            ixScHCF_[b] = ix("SidechainHighcutFrequency");
            ixScLCF_[b] = ix("SidechainLowcutFrequency");
            ixEnable_[b] = indexOf(pf + (gate ? "GateEnable" : "CompressorEnable"));
            ixSolo_[b] = ix("Solo");
            ixMute_[b] = ix("Mute");
            ixAttackT_[b] = ix("AttackTime");
            ixReleaseT_[b] = ix("ReleaseTime");
            ixHoldT_[b] = ix("HoldTime");
            ixMakeup_[b] = ix("Makeup");
            if (gate) {
                ixHyst_[b] = ix("Hysteresis");
                ixHystTh_[b] = ix("HysteresisThreshold");
                ixHystZone_[b] = ix("HysteresisZone");
                ixCurveTh_[b] = ix("CurveThreshold");
                ixCurveZone_[b] = ix("CurveZone");
                ixReduction_[b] = ix("Reduction");
            } else {
                ixCompMode_[b] = ix("CompressionMode");
                ixAttTh_[b] = ix("AttackThreshold");
                ixRelTh_[b] = ix("ReleaseThreshold");
                ixRatio_[b] = ix("Ratio");
                ixKnee_[b] = ix("Knee");
                ixBoostTh_[b] = ix("BoostThreshold");
                ixBoostAmt_[b] = ix("BoostAmount");
            }
        }
    }

    std::span<const char* const> textParamNames() const override { return kTextNames; }
    void setTextParam(std::string_view name, std::string_view value) override {
        if (name == "sidechainInputDevice") scInputDevice_.assign(value);
    }
    std::string getTextParam(std::string_view name) const override {
        return name == "sidechainInputDevice" ? scInputDevice_ : std::string();
    }

    void prepare(double sampleRate, int maxBlock, int channels) override {
        EffectBase::prepare(sampleRate, maxBlock, channels);
        srF_ = static_cast<float>(sr_);
        channels_ = channels > 0 ? channels : 2;
        const int maxLook = static_cast<int>(mbimpl::msToSamples(srF_, 20.0f)) + 2;
        const int maxWin = static_cast<int>(mbimpl::msToSamples(srF_, 250.0f)) + 2;
        for (int c = 0; c < 2; ++c) {
            audioDelay_[c].init(maxLook + 2);
        }
        plan_.resize(kBands);
        for (auto& pb : plan_) {
            for (int c = 0; c < 2; ++c) {
                pb.det[c].init(maxWin);
                pb.scDelay[c].init(maxLook + 2);
                pb.cxLpf[c].reserve(8);
            }
        }
        for (int s = 0; s < 7; ++s) dryEq_[0][s].reset();
        reset();
        dirty_ = true;
    }

    void reset() override {
        for (int c = 0; c < 2; ++c) {
            audioDelay_[c].reset();
            for (int b = 0; b < 3; ++b) envBoost_[b][c].reset();
            for (int s = 0; s < 7; ++s) dryEq_[c][s].reset();
        }
        for (auto& pb : plan_) {
            for (int c = 0; c < 2; ++c) {
                pb.det[c].reset(pb.reactWindow);
                pb.scDelay[c].reset();
                pb.comp[c].reset();
                pb.gate[c].reset();
                pb.dyn[c].reset();
                pb.cxLpf[c].reset();
                pb.cxHpf[c].reset();
                pb.eq[c][0].reset();
                pb.eq[c][1].reset();
            }
        }
    }

    void process(float* const* audio, int channels, int frames) noexcept override {
        if (channels <= 0 || frames <= 0) return;
        if (takeDirty()) build();
        processBlock(audio, std::min(channels, 2), frames);
    }

private:
    void build() {
        srF_ = static_cast<float>(sr_);
        mode_ = std::min(std::max(valueInt(ixMode_), 0), 2);
        envB_ = std::min(std::max(valueInt(ixEnvBoost_), 0), 4);
        slopeIdx_ = std::min(std::max(valueInt(ixSlope_), 0), 5);
        stereoSplit_ = valueBool(ixStereo_);
        extSc_ = valueBool(ixExtSc_);

        inGain_ = mbimpl::dbToLin(value(ixInputGain_));
        outGain_ = mbimpl::dbToLin(value(ixOutputGain_));
        gIn2Sc_ = mbimpl::dbToLin(value(ixIn2Sc_)) * inGain_;
        if (gIn2Sc_ <= 1e-4f) gIn2Sc_ = 0.0f;
        gIn2Link_ = mbimpl::dbToLin(value(ixIn2Link_)) * inGain_;
        if (gIn2Link_ <= 1e-4f) gIn2Link_ = 0.0f;
        const float dryWet = value(ixBalance_) * 0.01f;
        dryMul_ = (mbimpl::dbToLin(value(ixDry_)) * dryWet + 1.0f - dryWet) * outGain_;
        wetMul_ = mbimpl::dbToLin(value(ixWet_)) * dryWet * outGain_;

        float splitFreq[7];
        bool splitOn[7];
        for (int i = 0; i < 7; ++i) {
            splitFreq[i] = value(ixSplit_[i]);
            splitOn[i] = valueBool(ixBandEnable_[i]);
        }
        bool soloOn = false;
        for (int b = 0; b < kBands; ++b) {
            mbimpl::BandCfg& c = cfg_[b];
            c.scType = valueInt(ixScType_[b]);
            c.scMode = valueInt(ixScMode_[b]);
            c.scSource = valueInt(ixScSource_[b]);
            c.scSplitSource = valueInt(ixScSplitSource_[b]);
            c.lookMs = value(ixScLook_[b]);
            c.reactMs = value(ixScReact_[b]);
            c.preampDb = value(ixScPreamp_[b]);
            c.custHCF = valueBool(ixScCustHCF_[b]);
            c.custLCF = valueBool(ixScCustLCF_[b]);
            c.hcfHz = value(ixScHCF_[b]);
            c.lcfHz = value(ixScLCF_[b]);
            c.enable = valueBool(ixEnable_[b]);
            if (b > 0 && !splitOn[b - 1]) c.enable = false;
            c.solo = c.enable && valueBool(ixSolo_[b]);
            c.mute = valueBool(ixMute_[b]);
            c.attMs = value(ixAttackT_[b]);
            c.relMs = value(ixReleaseT_[b]);
            c.holdMs = value(ixHoldT_[b]);
            c.makeupDb = value(ixMakeup_[b]);
            if (gate_) {
                c.hyst = valueBool(ixHyst_[b]);
                c.hystThDb = value(ixHystTh_[b]);
                c.hystZoneDb = value(ixHystZone_[b]);
                c.curveThDb = value(ixCurveTh_[b]);
                c.curveZoneDb = value(ixCurveZone_[b]);
                c.reductionDb = value(ixReduction_[b]);
            } else {
                c.compMode = valueInt(ixCompMode_[b]);
                c.attThDb = value(ixAttTh_[b]);
                c.relThDb = value(ixRelTh_[b]);
                c.ratio = value(ixRatio_[b]);
                c.kneeDb = value(ixKnee_[b]);
                c.boostThDb = value(ixBoostTh_[b]);
                c.boostAmtDb = value(ixBoostAmt_[b]);
            }
            if (c.solo) soloOn = true;
        }

        // Build plan (sorted by start frequency).
        int ids[kBands];
        float starts[kBands];
        int n = 0;
        ids[n] = 0;
        starts[0] = 0.0f;
        n = 1;
        for (int j = 1; j < kBands; ++j) {
            starts[j] = splitFreq[j - 1];
            if (splitOn[j - 1]) ids[n++] = j;
        }
        std::sort(ids, ids + n, [&](int a, int b) { return starts[a] < starts[b]; });
        planN_ = n;
        latency_ = 0;
        for (int k = 0; k < n; ++k) {
            mbimpl::PlanBand& pb = plan_[k];
            const int b = ids[k];
            pb.band = b;
            pb.fStart = starts[b];
            pb.fEnd = (k + 1 < n) ? starts[ids[k + 1]] : (srF_ * 0.5f);
            const mbimpl::BandCfg& c = cfg_[b];
            pb.enabled = c.enable;
            pb.mute = c.mute || (soloOn && !c.solo);
            pb.scType = std::min(std::max(c.scType, 0), 2);
            pb.scMode = std::min(std::max(c.scMode, 0), 3);
            const int srcIdx = stereoSplit_ ? c.scSplitSource : c.scSource;
            pb.scSrc0 = mbimpl::decodeSidechainSource(srcIdx, stereoSplit_, 0);
            pb.scSrc1 = mbimpl::decodeSidechainSource(srcIdx, stereoSplit_, 1);
            pb.look = static_cast<int>(mbimpl::msToSamples(srF_, c.lookMs));
            pb.reactWindow = std::max(1, static_cast<int>(mbimpl::msToSamples(srF_, c.reactMs)));
            pb.preamp = mbimpl::dbToLin(c.preampDb);
            pb.makeup = mbimpl::dbToLin(c.makeupDb);
            latency_ = std::max(latency_, pb.look);
            useScBus_[pb.scType] = true;

            // Sidechain EQ filters (LOPASS then HIPASS).
            const bool f0 = ((k + 1) < n) || c.custHCF;
            const bool f1 = (k != 0) || c.custLCF;
            mbimpl::FilterParams p0;
            p0.type = mblsp::FT_NONE;
            if (f0) p0 = mbimpl::scFilterParams(false, slopeIdx_, c.custHCF ? c.hcfHz : pb.fEnd);
            mbimpl::FilterParams p1;
            p1.type = mblsp::FT_NONE;
            if (f1) p1 = mbimpl::scFilterParams(true, slopeIdx_, c.custLCF ? c.lcfHz : pb.fStart);
            for (int cch = 0; cch < 2; ++cch) {
                pb.eq[cch][0].configure(p0, srF_);
                pb.eq[cch][1].configure(p1, srF_);
                pb.det[cch].reset(pb.reactWindow);
                pb.scDelay[cch].reset();
            }
            if (gate_) {
                const float thresh = mbimpl::dbToLin(c.curveThDb);
                const float zone = mbimpl::dbToLin(c.curveZoneDb);
                const float hthresh = c.hyst ? thresh * mbimpl::dbToLin(c.hystThDb) : thresh;
                const float hzone = c.hyst ? mbimpl::dbToLin(c.hystZoneDb) : zone;
                const float reduction = mbimpl::dbToLin(c.reductionDb);
                for (int cch = 0; cch < 2; ++cch) {
                    pb.gate[cch].update(srF_, thresh, hthresh, zone, hzone, reduction, c.attMs, c.relMs, c.holdMs, pb.makeup);
                    pb.gate[cch].reset();
                }
            } else {
                const float attackThr = mbimpl::dbToLin(c.attThDb);
                const float releaseLin = c.relThDb <= -100.0f ? 0.0f : mbimpl::dbToLin(c.relThDb);
                const float knee = mbimpl::dbToLin(c.kneeDb);
                const float boost = (c.compMode != 2) ? mbimpl::dbToLin(c.boostThDb) : mbimpl::dbToLin(c.boostAmtDb);
                for (int cch = 0; cch < 2; ++cch) {
                    pb.comp[cch].update(srF_, c.compMode, attackThr, releaseLin, c.ratio, knee, boost,
                                        c.attMs, c.relMs, c.holdMs, pb.makeup);
                    pb.comp[cch].reset();
                }
            }

            // Modern dynamic filters.
            if (mode_ == 1) {
                mbimpl::FilterParams fp;
                if (k == 0) {
                    if (n > 1) fp = mbimpl::modernParams(0, slopeIdx_, pb.fEnd, pb.fEnd);
                    else { fp.type = mblsp::FT_AMPLIFIER; fp.slope = 1; fp.gain = 1.0f; }
                } else if (k == n - 1) {
                    fp = mbimpl::modernParams(1, slopeIdx_, pb.fStart, pb.fStart);
                } else {
                    fp = mbimpl::modernParams(2, slopeIdx_, pb.fStart, pb.fEnd);
                }
                fp.gain = 1.0f;
                for (int cch = 0; cch < 2; ++cch) {
                    pb.dyn[cch].configure(fp, srF_);
                    pb.dyn[cch].reset();
                }
            }
        }
        planN_ = n;

        // sidechain bus usage
        useScBus_[0] = true;
        useScBus_[1] = false;
        useScBus_[2] = false;
        for (int k = 0; k < n; ++k) {
            if (plan_[k].scType >= 0 && plan_[k].scType <= 2) useScBus_[plan_[k].scType] = true;
        }
        const mbimpl::FilterParams eb = mbimpl::envBoostParams(envB_);
        for (int b = 0; b < 3; ++b) {
            for (int cch = 0; cch < 2; ++cch) {
                envBoost_[b][cch].configure(useScBus_[b] ? eb : mbimpl::FilterParams{}, srF_);
            }
        }

        // Audio delay lines (lookahead compensation).
        for (int cch = 0; cch < 2; ++cch) {
            audioDelay_[cch].reset();
        }

        // Classic / Linear Phase crossover chains.
        if (mode_ != 1) {
            for (int k = 0; k + 1 < n; ++k) {
                const float boundary = plan_[k + 1].fStart;
                std::vector<mbimpl::FilterParams> chain;
                chain.push_back(mbimpl::crossoverFilter(mbimpl::XF_LPF, slopeIdx_, boundary, 1.0f));
                for (int j = k + 1; j + 1 < n; ++j) {
                    chain.push_back(mbimpl::crossoverFilter(mbimpl::XF_APF, slopeIdx_, plan_[j + 1].fStart, 1.0f));
                }
                for (int cch = 0; cch < 2; ++cch) {
                    plan_[k].cxLpf[cch].set(static_cast<int>(chain.size()), chain, srF_);
                    plan_[k].cxHpf[cch].configure(mbimpl::crossoverFilter(mbimpl::XF_HPF, slopeIdx_, boundary, 1.0f), srF_);
                    plan_[k].cxHpf[cch].reset();
                }
            }
            // dry EQ: 7 split all-pass filters, ordered 0..6 (only enabled splits).
            for (int s = 0; s < 7; ++s) {
                mbimpl::FilterParams fp;
                if (splitOn[s] && (mode_ == 0)) fp = mbimpl::dryAllpassParams(slopeIdx_, splitFreq[s]);
                else fp.type = mblsp::FT_NONE;
                for (int cch = 0; cch < 2; ++cch) {
                    dryEq_[cch][s].configure(fp, srF_);
                    dryEq_[cch][s].reset();
                }
            }
        }
    }

    void processBlock(float* const* audio, int nch, int frames) {
        for (int i = 0; i < frames; ++i) {
            float xin[2] = {0.0f, 0.0f};
            float delayed[2] = {0.0f, 0.0f};
            float bus[3][2] = {{0.0f, 0.0f}, {0.0f, 0.0f}, {0.0f, 0.0f}};
            for (int c = 0; c < nch; ++c) {
                xin[c] = audio[c][i] * inGain_;
                bus[1][c] = xin[c] * gIn2Sc_;
                bus[2][c] = xin[c] * gIn2Link_;
                bus[0][c] = envBoost_[0][c].process(xin[c]);
                bus[1][c] = envBoost_[1][c].process(bus[1][c]);
                bus[2][c] = envBoost_[2][c].process(bus[2][c]);
                delayed[c] = audioDelay_[c].process(xin[c], latency_);
            }
            if (nch == 1) {
                delayed[1] = delayed[0];
                for (int b = 0; b < 3; ++b) bus[b][1] = bus[b][0];
            }

            float wet[2] = {0.0f, 0.0f};
            // Per band VCA computation.
            float vca[kBands][2];
            for (int k = 0; k < planN_; ++k) {
                mbimpl::PlanBand& pb = plan_[k];
                const float s0 = pb.eq[0][0].process(bus[pb.scType][0]);
                const float eq0 = pb.eq[0][1].process(s0);
                const float s1 = pb.eq[1][0].process(bus[pb.scType][1]);
                const float eq1 = pb.eq[1][1].process(s1);
                for (int c = 0; c < 2; ++c) {
                    if (c >= nch) { vca[k][c] = 1.0f; continue; }
                    float detIn;
                    if (nch == 1) detIn = std::fabs(eq0);
                    else detIn = std::fabs(mbimpl::selectScSample(c == 0 ? pb.scSrc0 : pb.scSrc1, eq0, eq1));
                    const float det = pb.det[c].process(pb.scMode, detIn);
                    const float delayedSc = pb.scDelay[c].process(det, latency_ - pb.look) * pb.preamp;
                    float g;
                    if (gate_) g = pb.gate[c].process(delayedSc);
                    else g = pb.comp[c].process(delayedSc);
                    if (pb.enabled) {
                        vca[k][c] = pb.mute ? mbimpl::kMinus36Db : (g * pb.makeup);
                    } else {
                        vca[k][c] = pb.mute ? mbimpl::kMinus36Db : 1.0f;
                    }
                    if (!(vca[k][c] == vca[k][c])) vca[k][c] = 1.0f;
                }
            }

            // Audio path per channel.
            for (int c = 0; c < nch; ++c) {
                if (mode_ == 1) {
                    // Modern: cascaded dynamic filters.
                    float y = delayed[c];
                    for (int k = 0; k < planN_; ++k) {
                        mbimpl::PlanBand& pb = plan_[k];
                        if (pb.enabled) {
                            pb.dyn[c].setGain(vca[k][c]);
                            y = pb.dyn[c].process(y);
                        }
                    }
                    wet[c] = y;
                    const float dry = delayed[c];
                    audio[c][i] = wet[c] * wetMul_ + dry * dryMul_;
                } else {
                    // Classic / linear phase approximation: split then sum.
                    float src = delayed[c];
                    float w = 0.0f;
                    for (int k = 0; k < planN_; ++k) {
                        mbimpl::PlanBand& pb = plan_[k];
                        if (k + 1 < planN_) {
                            const float bandSig = pb.cxLpf[c].process(src);
                            src = pb.cxHpf[c].process(src);
                            w += vca[k][c] * bandSig;
                        } else {
                            w += vca[k][c] * src;
                        }
                    }
                    wet[c] = w;
                    float dry = delayed[c];
                    if (mode_ == 0) {
                        for (int s = 0; s < 7; ++s) dry = dryEq_[c][s].process(dry);
                    }
                    audio[c][i] = wet[c] * wetMul_ + dry * dryMul_;
                }
            }
        }
    }

    bool gate_;
    float srF_ = 48000.0f;
    int channels_ = 2;

    uint32_t ixMode_ = 0, ixInputGain_ = 0, ixOutputGain_ = 0, ixDry_ = 0, ixWet_ = 0, ixBalance_ = 0;
    uint32_t ixEnvBoost_ = 0, ixSlope_ = 0, ixStereo_ = 0, ixExtSc_ = 0, ixIn2Sc_ = 0, ixIn2Link_ = 0;
    uint32_t ixBandEnable_[7]{}, ixSplit_[7]{};
    uint32_t ixScType_[kBands]{}, ixScMode_[kBands]{}, ixScSource_[kBands]{}, ixScSplitSource_[kBands]{};
    uint32_t ixScLook_[kBands]{}, ixScReact_[kBands]{}, ixScPreamp_[kBands]{};
    uint32_t ixScCustHCF_[kBands]{}, ixScCustLCF_[kBands]{}, ixScHCF_[kBands]{}, ixScLCF_[kBands]{};
    uint32_t ixEnable_[kBands]{}, ixSolo_[kBands]{}, ixMute_[kBands]{};
    uint32_t ixAttackT_[kBands]{}, ixReleaseT_[kBands]{}, ixHoldT_[kBands]{}, ixMakeup_[kBands]{};
    uint32_t ixHyst_[kBands]{}, ixHystTh_[kBands]{}, ixHystZone_[kBands]{}, ixCurveTh_[kBands]{}, ixCurveZone_[kBands]{}, ixReduction_[kBands]{};
    uint32_t ixCompMode_[kBands]{}, ixAttTh_[kBands]{}, ixRelTh_[kBands]{}, ixRatio_[kBands]{}, ixKnee_[kBands]{}, ixBoostTh_[kBands]{}, ixBoostAmt_[kBands]{};

    int mode_ = 1, envB_ = 0, slopeIdx_ = 4;
    bool stereoSplit_ = false, extSc_ = false;
    float inGain_ = 1.0f, outGain_ = 1.0f;
    float gIn2Sc_ = 0.0f, gIn2Link_ = 0.0f;
    float dryMul_ = 0.0f, wetMul_ = 1.0f;
    int latency_ = 0;
    bool useScBus_[3] = {true, false, false};
    int planN_ = 0;
    std::vector<mbimpl::PlanBand> plan_;
    mbimpl::Filter envBoost_[3][2];
    mbimpl::DelayLine audioDelay_[2];
    mbimpl::Filter dryEq_[2][7];
    mbimpl::BandCfg cfg_[kBands];
    std::string scInputDevice_;
    static constexpr const char* kTextNames[1] = {"sidechainInputDevice"};
};

// ---------------------------------------------------------------------------
// De-esser.
// ---------------------------------------------------------------------------
class Deesser : public EffectBase {
public:
    Deesser()
        : EffectBase(EffectInfo{"deesser", "De-esser", "Dynamics",
                                "Compresses high frequencies to tame sibilance.", "native"},
                     {PC("inputGain", "Input gain", -36, 36, 0, 0.01F, ParamKind::Float, "dB"),
                      PC("outputGain", "Output gain", -36, 36, 0, 0.01F, ParamKind::Float, "dB"),
                      PE("detection", "Detection", kDeesserDetectionLabels, 2, 0),
                      PE("mode", "Mode", kDeesserModeLabels, 2, 0),
                      PC("threshold", "Threshold", -60, 0, -18, 0.01F, ParamKind::Float, "dB"),
                      PC("ratio", "Ratio", 1, 20, 3, 0.01F, ParamKind::Float, ":1"),
                      PInt("laxity", "Laxity", 1, 100, 15),
                      PC("makeup", "Makeup", 0, 36, 0, 0.01F, ParamKind::Float, "dB"),
                      PC("f1Freq", "F1 frequency", 10, 18000, 6000, 1, ParamKind::Float, "Hz", true),
                      PC("f2Freq", "F2 frequency", 10, 18000, 4500, 1, ParamKind::Float, "Hz", true),
                      PC("f1Level", "F1 level", -24, 24, 0, 0.01F, ParamKind::Float, "dB"),
                      PC("f2Level", "F2 level", -24, 24, 12, 0.01F, ParamKind::Float, "dB"),
                      PC("f2Q", "F2 Q", 0.1F, 100, 1, 0.01F, ParamKind::Float, ""),
                      PB("scListen", "Sidechain listen", false)}) {
        ixDetection_ = indexOf("detection");
        ixMode_ = indexOf("mode");
        ixThresh_ = indexOf("threshold");
        ixRatio_ = indexOf("ratio");
        ixLaxity_ = indexOf("laxity");
        ixMakeup_ = indexOf("makeup");
        ixF1_ = indexOf("f1Freq");
        ixF2_ = indexOf("f2Freq");
        ixF1L_ = indexOf("f1Level");
        ixF2L_ = indexOf("f2Level");
        ixF2Q_ = indexOf("f2Q");
        ixListen_ = indexOf("scListen");
    }

    void prepare(double sampleRate, int maxBlock, int channels) override {
        EffectBase::prepare(sampleRate, maxBlock, channels);
        env_.prepare(sampleRate, 0.5F, 30.0F, false);
        reset();
    }

    void reset() override {
        for (auto& c : chan_) {
            for (auto& f : c) f.reset();
        }
        env_.reset();
        gainDb_ = 0.0F;
        dirty_.store(true, std::memory_order_release);
    }

    void process(float* const* audio, int channels, int frames) noexcept override {
        if (takeDirty()) updateConfig();
        if (frames <= 0 || channels <= 0) return;
        const int ch = std::min(channels, 2);
        for (int i = 0; i < frames; ++i) {
            float det = 0.0F;
            for (int c = 0; c < ch; ++c) {
                float x = audio[c][i];
                // High band about/above f1, detection band around f2.
                float hp = chan_[c][0].process(x);
                float bp = chan_[c][1].process(x);
                det = std::max(det, std::fabs(bp));
                highBand_[c] = hp;
            }
            const float env = env_.process(det);
            const float envDb = linToDb(env) + f2Level_;
            float target = compressorGainDb(envDb, thresh_, ratio_, 6.0F);
            target = std::min(target, 0.0F);
            gainDb_ += 0.2F * (target - gainDb_);
            if (listen_) {
                for (int c = 0; c < ch; ++c) audio[c][i] = det;
                continue;
            }
            const float g = dbToLin(gainDb_ + makeup_);
            for (int c = 0; c < ch; ++c) {
                // Reconstruct: processed high band + low band (original - high).
                const float high = highBand_[c];
                const float low = audio[c][i] - high;
                audio[c][i] = low + high * g;
            }
        }
    }

private:
    void updateConfig() {
        thresh_ = value(ixThresh_);
        ratio_ = value(ixRatio_);
        makeup_ = value(ixMakeup_);
        f2Level_ = dbToLin(value(ixF2L_));
        listen_ = valueBool(ixListen_);
        env_.setTimes(0.5F, std::max(1.0F, value(ixLaxity_)));
        for (int c = 0; c < 2; ++c) {
            chan_[c][0] = designBiquad(FilterShape::HighPass, sr_, value(ixF1_), 0.7071, 0.0);
            chan_[c][1] = designBiquad(FilterShape::BandPass, sr_, value(ixF2_), value(ixF2Q_), 0.0);
        }
    }

    uint32_t ixDetection_, ixMode_, ixThresh_, ixRatio_, ixLaxity_, ixMakeup_, ixF1_, ixF2_, ixF1L_, ixF2L_, ixF2Q_,
        ixListen_;
    float thresh_ = -18.0F, ratio_ = 3.0F, makeup_ = 0.0F, gainDb_ = 0.0F, f2Level_ = 4.0F;
    bool listen_ = false;
    Biquad chan_[2][2];
    float highBand_[2] = {0.0F, 0.0F};
    EnvelopeFollower env_;
};

}  // namespace

std::unique_ptr<Effect> makeMultibandCompressor() { return std::make_unique<MultibandEffect>(false); }
std::unique_ptr<Effect> makeMultibandGate() { return std::make_unique<MultibandEffect>(true); }
std::unique_ptr<Effect> makeDeesser() { return std::make_unique<Deesser>(); }

}  // namespace ee
