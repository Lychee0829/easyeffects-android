// Compressor, Gate and Expander - shared dynamics engine.
#include <algorithm>
#include <cmath>
#include <string>
#include <string_view>
#include <vector>

#include "dynamics.h"
#include "ee/dsp.h"
#include "ee/effect_base.h"
#include "effects/effects.h"

namespace ee {
namespace {

constexpr uint32_t kNone = 0xFFFFFFFFu;

const char* const kCompModeLabels[] = {"Downward", "Upward", "Boosting"};
const char* const kExpModeLabels[] = {"Downward", "Upward"};
const char* const kScTypeComp[] = {"Feed-forward", "Feed-back", "External", "Link"};
const char* const kScTypeGate[] = {"Internal", "External", "Link"};
const char* const kScModeLabels[] = {"Peak", "RMS", "Low-Pass", "SMA"};
const char* const kScSourceLabels[] = {"Middle", "Side", "Left", "Right", "Min", "Max"};
const char* const kSplitSourceLabels[] = {"Left/Right", "Right/Left", "Mid/Side", "Side/Mid", "Min", "Max"};
const char* const kFilterModeLabels[] = {"Off", "12 dB/oct", "24 dB/oct", "36 dB/oct"};

ParamDesc fp(const char* key, const char* label, float min, float max, float def, float step = 0.01F,
             ParamKind kind = ParamKind::Float, const char* const* labels = nullptr, uint8_t count = 0) {
    return ParamDesc{key, label, "dB", kind, min, max, def, step, labels, count, false};
}
ParamDesc fn(const char* key, const char* label, float min, float max, float def, float step = 0.01F,
             ParamKind kind = ParamKind::Float, const char* const* labels = nullptr, uint8_t count = 0) {
    return ParamDesc{key, label, "", kind, min, max, def, step, labels, count, false};
}

enum class Kind { Compressor, Gate, Expander };

std::vector<ParamDesc> makeParams(Kind kind) {
    std::vector<ParamDesc> v;
    v.push_back(fp("inputGain", "Input gain", -36, 36, 0));
    v.push_back(fp("outputGain", "Output gain", -36, 36, 0));
    v.push_back(fp("dry", "Dry level", -80.01F, 20, -80.01F));
    v.push_back(fp("wet", "Wet level", -80.01F, 20, 0.0F));
    v.push_back(fn("dryWetBalance", "Dry/wet balance", 0, 100, 100));
    if (kind == Kind::Expander) {
        v.push_back(fn("mode", "Mode", 0, 1, 1, 1, ParamKind::Enum, kExpModeLabels, 2));
    } else {
        v.push_back(fn("mode", "Mode", 0, 2, 0, 1, ParamKind::Enum, kCompModeLabels, 3));
    }
    v.push_back(fn("attack", "Attack", 0, 2000, 20, 0.1F));
    v.push_back(fn("release", "Release", 0, 5000, 100, 0.1F));
    v.push_back(fn("hold", "Hold", 0, 1000, 0, 0.1F));
    v.push_back(fn("makeup", "Makeup", -60, 60, 0));
    if (kind == Kind::Gate) {
        v.push_back(fn("curveThreshold", "Threshold", -60, 0, -24));
        v.push_back(fn("curveZone", "Zone", -60, 0, -6));
        v.push_back(fn("reduction", "Reduction", -72, 72, -24));
        v.push_back(fn("hysteresis", "Hysteresis", 0, 1, 0, 1, ParamKind::Bool));
        v.push_back(fn("hysteresisThreshold", "Hysteresis threshold", -60, 0, -12));
        v.push_back(fn("hysteresisZone", "Hysteresis zone", -60, 0, -6));
    } else {
        v.push_back(fn("releaseThreshold", "Release threshold", -80.01F, 0, -80.01F));
        v.push_back(fn("threshold", "Threshold", -60, 0, -12));
        v.push_back(fn("ratio", "Ratio", 1, 100, 4));
        v.push_back(fn("knee", "Knee", -24, 0, -6));
        if (kind == Kind::Compressor) {
            v.push_back(fn("boostAmount", "Boost amount", -72, 72, 6));
            v.push_back(fn("boostThreshold", "Boost threshold", -120, -60, -72));
        }
    }
    v.push_back(fn("sidechainListen", "Sidechain listen", 0, 1, 0, 1, ParamKind::Bool));
    v.push_back(fn("sidechainType", "Sidechain type", 0, 3, 0, 1, ParamKind::Enum,
                   kind == Kind::Compressor ? kScTypeComp : kScTypeGate, kind == Kind::Compressor ? 4 : 3));
    v.push_back(fn("sidechainMode", "Sidechain mode", 0, 3, 0, 1, ParamKind::Enum, kScModeLabels, 4));
    v.push_back(fn("stereoSplit", "Stereo split", 0, 1, 0, 1, ParamKind::Bool));
    v.push_back(fn("sidechainSource", "Sidechain source", 0, 5, 0, 1, ParamKind::Enum, kScSourceLabels, 6));
    v.push_back(fn("stereoSplitSource", "Stereo split source", 0, 5, 0, 1, ParamKind::Enum, kSplitSourceLabels, 6));
    v.push_back(fn("sidechainPreamp", "Sidechain preamp", -80.01F, 40, 0));
    v.push_back(fn("sidechainReactivity", "Sidechain reactivity", 0, 250, 10, 0.1F));
    v.push_back(fn("sidechainLookahead", "Sidechain look-ahead", 0, 20, 0, 0.1F));
    v.push_back(fn("hpfMode", "High-pass filter", 0, 3, 0, 1, ParamKind::Enum, kFilterModeLabels, 4));
    v.push_back(fn("hpfFrequency", "HPF frequency", 10, 20000, 10));
    v.push_back(fn("lpfMode", "Low-pass filter", 0, 3, 0, 1, ParamKind::Enum, kFilterModeLabels, 4));
    v.push_back(fn("lpfFrequency", "LPF frequency", 10, 20000, 20000));
    v.push_back(fp("inputToSidechain", "Input to sidechain", -80.01F, 40, -80.01F));
    v.push_back(fp("inputToLink", "Input to link", -80.01F, 40, -80.01F));
    v.push_back(fp("sidechainToInput", "Sidechain to input", -80.01F, 40, -80.01F));
    v.push_back(fp("sidechainToLink", "Sidechain to link", -80.01F, 40, -80.01F));
    v.push_back(fp("linkToSidechain", "Link to sidechain", -80.01F, 40, -80.01F));
    v.push_back(fp("linkToInput", "Link to input", -80.01F, 40, -80.01F));
    return v;
}

EffectInfo makeInfo(Kind kind) {
    switch (kind) {
        case Kind::Compressor:
            return EffectInfo{"compressor", "Compressor", "Dynamics",
                              "Reduces dynamic range with configurable ratio, knee, attack and release.", "native"};
        case Kind::Gate:
            return EffectInfo{"gate", "Gate", "Dynamics", "Silences signals below a threshold.", "native"};
        default:
            return EffectInfo{"expander", "Expander", "Dynamics",
                              "Increases dynamic range below a threshold.", "native"};
    }
}

class DynamicsEffect : public EffectBase {
public:
    explicit DynamicsEffect(Kind kind) : EffectBase(makeInfo(kind), makeParams(kind)), kind_(kind) {
        auto opt = [&](std::string_view key) -> uint32_t {
            for (std::size_t i = 0; i < params().size(); ++i) {
                if (key == params()[i].key) return static_cast<uint32_t>(i);
            }
            return kNone;
        };
        ixDry_ = opt("dry");
        ixWet_ = opt("wet");
        ixMix_ = opt("dryWetBalance");
        ixMode_ = opt("mode");
        ixAttack_ = opt("attack");
        ixRelease_ = opt("release");
        ixHold_ = opt("hold");
        ixMakeup_ = opt("makeup");
        ixThreshold_ = opt(kind_ == Kind::Gate ? "curveThreshold" : "threshold");
        ixRatio_ = opt("ratio");
        ixKnee_ = opt("knee");
        ixReleaseThreshold_ = opt("releaseThreshold");
        ixBoostAmount_ = opt("boostAmount");
        ixBoostThreshold_ = opt("boostThreshold");
        ixZone_ = opt("curveZone");
        ixReduction_ = opt("reduction");
        ixHysteresis_ = opt("hysteresis");
        ixHysThreshold_ = opt("hysteresisThreshold");
        ixHysZone_ = opt("hysteresisZone");
        ixScType_ = opt("sidechainType");
        ixScMode_ = opt("sidechainMode");
        ixStereoSplit_ = opt("stereoSplit");
        ixScSource_ = opt("sidechainSource");
        ixSplitSource_ = opt("stereoSplitSource");
        ixScPreamp_ = opt("sidechainPreamp");
        ixScReactivity_ = opt("sidechainReactivity");
        ixScLookahead_ = opt("sidechainLookahead");
        ixHpfMode_ = opt("hpfMode");
        ixHpfFreq_ = opt("hpfFrequency");
        ixLpfMode_ = opt("lpfMode");
        ixLpfFreq_ = opt("lpfFrequency");
        ixScListen_ = opt("sidechainListen");
        ixIn_ = opt("inputGain");
        ixOut_ = opt("outputGain");
        ixIn2Sc_ = opt("inputToSidechain");
        ixIn2Lk_ = opt("inputToLink");
        ixSc2In_ = opt("sidechainToInput");
        ixSc2Lk_ = opt("sidechainToLink");
        ixLk2Sc_ = opt("linkToSidechain");
        ixLk2In_ = opt("linkToInput");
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
        const int maxLa = static_cast<int>(sr_ * 0.020F) + 8;
        delay_.prepare(maxLa, 2);
        for (auto& c : chans_) {
            c.det.prepare(sr_, 250.0F);
            c.env.prepare(sr_);
        }
        updateConfig();
        reset();
    }

    void reset() override {
        for (auto& c : chans_) {
            c.det.reset();
            c.env.setInitialValue(initialLevel());
            c.env.reset();
            c.hpf.reset();
            c.lpf.reset();
            c.gate.current = 0;
            c.fFeedback = 0.0F;
        }
        link_[0] = link_[1] = 0.0F;
        fFeedback_[0] = fFeedback_[1] = 0.0F;
        delay_.reset();
        started_ = false;
        dirty_.store(true, std::memory_order_release);
    }

    void process(float* const* audio, int channels, int frames) noexcept override {
        if (takeDirty()) updateConfig();
        if (frames <= 0 || channels <= 0) return;
        if (!started_) {
            // The engine applies a preset after prepare(), so the mode known at
            // reset() may differ from the first processed mode. Pick the
            // initial envelope value from the current mode before audio flows.
            for (auto& c : chans_) {
                c.env.setInitialValue(initialLevel());
                c.env.reset();
                c.gate.current = 0;
            }
            started_ = true;
        }
        if (inGainLin_ != 1.0F) {
            for (int ch = 0; ch < channels; ++ch) {
                for (int i = 0; i < frames; ++i) audio[ch][i] *= inGainLin_;
            }
        }
        const int nch = channels > 1 ? 2 : 1;
        const float la = static_cast<float>(lookaheadSamples_);

        for (int i = 0; i < frames; ++i) {
            const float raw0 = audio[0][i];
            const float raw1 = nch > 1 ? audio[1][i] : 0.0F;
            float raw[2] = {raw0, raw1};
            float inPrime[2] = {raw0, raw1};

            // LSP premix matrix. This port has no external sidechain audio
            // buffer, so the external sidechain signal is silent. With the
            // default -80 dB cross-feed gains the link path is a no-op, while
            // the link matrix ports still work as configured.
            for (int c = 0; c < nch; ++c) {
                const float oldLink = link_[c];
                inPrime[c] = raw[c] + oldLink * lk2InGain_;
                link_[c] = oldLink + raw[c] * in2LkGain_;
            }

            // Select the signal feeding the sidechain detector.
            float sl = inPrime[0];
            float sr = inPrime[1];
            if (scKind_ == 1) {  // feedback (compressor)
                sl = fFeedback_[0];
                sr = fFeedback_[1];
            } else if (scKind_ == 2) {  // link
                sl = link_[0];
                sr = link_[1];
            }

            float scin[2] = {0.0F, 0.0F};
            float gain[2] = {1.0F, 1.0F};
            for (int c = 0; c < nch; ++c) {
                float s = selectSource(c, nch, sl, sr);
                s *= scPreampLin_;
                scin[c] = s;
                const float det = chans_[c].det.process(s);
                const float env = chans_[c].env.process(det);
                gain[c] = envelopeGain(c, env);
            }
            if (nch == 1) {
                scin[1] = scin[0];
                gain[1] = gain[0];
            }

            // Feedback taps are the processed (gain multiplied) input before
            // the look-ahead delay and the dry/wet mix, as in LSP.
            fFeedback_[0] = gain[0] * inPrime[0];
            if (nch > 1) fFeedback_[1] = gain[1] * inPrime[1];

            // Look-ahead: delay the audio by the look-ahead amount; the
            // current gain is applied to the delayed sample.
            delay_.push(0, inPrime[0]);
            delay_.push(1, nch > 1 ? inPrime[1] : 0.0F);
            const float delayed0 = delay_.read(0, la);
            const float delayed1 = delay_.read(1, la);

            for (int ch = 0; ch < channels; ++ch) {
                const int c = ch < 2 ? ch : (ch & 1);
                const float delayed = c == 0 ? delayed0 : delayed1;
                if (listen_) {
                    audio[ch][i] = scin[c];
                } else {
                    audio[ch][i] = delayed * (gain[c] * wetMixGain_ + dryMixGain_);
                }
            }
        }
        if (outGainLin_ != 1.0F) {
            for (int ch = 0; ch < channels; ++ch) {
                for (int i = 0; i < frames; ++i) audio[ch][i] *= outGainLin_;
            }
        }
    }

private:
    struct Chan {
        SidechainDetector det;
        DynamicsEnvelope env;
        BwcCascade hpf;
        BwcCascade lpf;
        GateCurveState gate;
        float fFeedback = 0.0F;
    };

    static float dbToLinEnforced(float db) { return db <= -100.0F ? 0.0F : dbToLin(db); }

    float initialLevel() const {
        if (kind_ == Kind::Compressor) {
            const int m = ixMode_ != kNone ? valueInt(ixMode_) : 0;
            // LSP starts the envelope at zero, but in upward/boosting modes
            // that asks for a huge fixed boost of the first samples. Start at
            // unity gain instead so startup stays bounded (repo test).
            return m >= 1 ? 1.0F : 0.0F;
        }
        return 0.0F;
    }

    // Decode the split source label into a canonical LSP source id:
    // 0=middle, 1=side, 2=left, 3=right, 4=amin, 5=amax.
    static int splitSourceId(int label, int ch) {
        static const int map0[6] = {2, 3, 0, 1, 4, 5};
        static const int map1[6] = {3, 2, 1, 0, 4, 5};
        const int v = std::clamp(label, 0, 5);
        return ch == 0 ? map0[v] : map1[v];
    }

    float selectSource(int ch, int nch, float l, float r) noexcept {
        auto& f = chans_[ch];
        float s = 0.0F;
        if (nch == 1) {
            s = l;
        } else {
            const int src = split_ ? splitSourceId(splitSource_, ch) : std::clamp(scSource_, 0, 5);
            switch (src) {
                case 0: s = 0.5F * (l + r); break;
                case 1: s = 0.5F * (l - r); break;
                case 2: s = l; break;
                case 3: s = r; break;
                case 4: s = (std::fabs(l) < std::fabs(r)) ? l : r; break;
                case 5: s = (std::fabs(r) < std::fabs(l)) ? l : r; break;
                default: s = 0.5F * (l + r); break;
            }
        }
        // EasyEffects uses the stereo plugin variant (SCSM_STEREO), where LSP
        // applies the sidechain EQ to every source, including Left/Right,
        // before the absolute value.
        s = f.hpf.process(s);
        s = f.lpf.process(s);
        return std::fabs(s);
    }

    float envelopeGain(int ch, float env) noexcept {
        if (kind_ == Kind::Compressor) {
            return curve_.gain(env);
        }
        if (kind_ == Kind::Gate) {
            auto& g = chans_[ch].gate;
            const auto& c = g.curves[g.current];
            if (env < c.start) {
                g.current = 0;
            } else if (env > c.end) {
                g.current = 1;
            }
            return g.gain(g.curves[g.current], env);
        }
        return expCurve_.gain(env);
    }

    void updateConfig() {
        const float dryWet = value(ixMix_) * 0.01F;
        const float dryLin = dbToLinEnforced(value(ixDry_));
        const float wetLin = dbToLinEnforced(value(ixWet_));
        const float makeupLin = dbToLin(value(ixMakeup_));
        // LSP plugin: fDryGain = dry*drywet + (1-drywet);
        //             fWetGain = wet*makeup*drywet.
        dryMixGain_ = dryLin * dryWet + (1.0F - dryWet);
        wetMixGain_ = wetLin * makeupLin * dryWet;

        mode_ = ixMode_ != kNone ? valueInt(ixMode_) : 0;
        const float attackMs = value(ixAttack_);
        const float releaseMs = value(ixRelease_);
        const float holdMs = value(ixHold_);
        thresholdDb_ = value(ixThreshold_);
        ratio_ = ixRatio_ != kNone ? value(ixRatio_) : 1.0F;
        kneeDb_ = ixKnee_ != kNone ? value(ixKnee_) : 0.0F;
        const float releaseThresholdDb =
            ixReleaseThreshold_ != kNone ? value(ixReleaseThreshold_) : -80.01F;
        const float boostAmountDb = ixBoostAmount_ != kNone ? value(ixBoostAmount_) : 0.0F;
        const float boostThresholdDb = ixBoostThreshold_ != kNone ? value(ixBoostThreshold_) : -72.0F;

        scType_ = valueInt(ixScType_);
        scMode_ = valueInt(ixScMode_);
        split_ = valueBool(ixStereoSplit_);
        scSource_ = valueInt(ixScSource_);
        splitSource_ = valueInt(ixSplitSource_);
        scPreampLin_ = dbToLinEnforced(value(ixScPreamp_));
        listen_ = valueBool(ixScListen_);

        // Sidechain type mapping. External always falls back to internal in
        // this port: the native effect has no external sidechain audio buffer
        // (the text parameter is still accepted and stored).
        if (kind_ == Kind::Compressor) {
            scKind_ = (scType_ == 1) ? 1 : (scType_ == 3 ? 2 : 0);
        } else {
            scKind_ = (scType_ == 2) ? 2 : 0;
        }

        in2ScGain_ = dbToLinEnforced(value(ixIn2Sc_));
        in2LkGain_ = dbToLinEnforced(value(ixIn2Lk_));
        sc2InGain_ = dbToLinEnforced(value(ixSc2In_));
        sc2LkGain_ = dbToLinEnforced(value(ixSc2Lk_));
        lk2ScGain_ = dbToLinEnforced(value(ixLk2Sc_));
        lk2InGain_ = dbToLinEnforced(value(ixLk2In_));

        const float attackLin = dbToLin(thresholdDb_);
        const float relLin = dbToLinEnforced(releaseThresholdDb);
        const float releaseThresholdLin = attackLin * relLin;
        lookaheadSamples_ = static_cast<int>(std::max(0.0F, value(ixScLookahead_)) * 0.001F *
                                             static_cast<float>(sr_));

        const int hpMode = valueInt(ixHpfMode_);
        const int lpMode = valueInt(ixLpfMode_);
        const float hpFreq = value(ixHpfFreq_);
        const float lpFreq = value(ixLpfFreq_);
        const float reactivity = value(ixScReactivity_);

        if (kind_ == Kind::Compressor) {
            curve_.configure(mode_, thresholdDb_, boostThresholdDb, boostAmountDb, ratio_, kneeDb_);
        } else if (kind_ == Kind::Gate) {
            const bool hyst = valueBool(ixHysteresis_);
            const float thresh = attackLin;
            const float hthresh = hyst ? thresh * dbToLin(value(ixHysThreshold_)) : thresh;
            const float zone = dbToLin(value(ixZone_));
            const float hzone = hyst ? dbToLin(value(ixHysZone_)) : zone;
            const float reduction = dbToLin(value(ixReduction_));
            for (auto& c : chans_) c.gate.configure(thresh, zone, hthresh, hzone, reduction);
        } else {
            expCurve_.configure(mode_ == 1, attackLin, dbToLin(kneeDb_), ratio_);
        }

        for (auto& c : chans_) {
            c.hpf.configure(true, hpMode, hpFreq, sr_);
            c.lpf.configure(false, lpMode, lpFreq, sr_);
            c.det.setMode(scMode_, reactivity);
            if (kind_ == Kind::Gate) {
                // LSP Gate uses the release time constant for every falling
                // envelope sample (no release threshold branch).
                c.env.configure(attackMs, releaseMs, holdMs, -1.0F);
            } else {
                c.env.configure(attackMs, releaseMs, holdMs, releaseThresholdLin);
            }
        }
        inGainLin_ = dbToLin(value(ixIn_));
        outGainLin_ = dbToLin(value(ixOut_));
    }

    Kind kind_;
    uint32_t ixDry_ = kNone, ixWet_ = kNone, ixMix_ = kNone, ixMode_ = kNone, ixAttack_ = kNone,
             ixRelease_ = kNone, ixHold_ = kNone, ixMakeup_ = kNone, ixThreshold_ = kNone, ixRatio_ = kNone,
             ixKnee_ = kNone, ixReleaseThreshold_ = kNone, ixBoostAmount_ = kNone, ixBoostThreshold_ = kNone,
             ixZone_ = kNone, ixReduction_ = kNone, ixHysteresis_ = kNone, ixHysThreshold_ = kNone,
             ixHysZone_ = kNone, ixScType_ = kNone, ixScMode_ = kNone, ixStereoSplit_ = kNone, ixScSource_ = kNone,
             ixSplitSource_ = kNone, ixScPreamp_ = kNone, ixScReactivity_ = kNone, ixScLookahead_ = kNone,
             ixHpfMode_ = kNone, ixHpfFreq_ = kNone, ixLpfMode_ = kNone, ixLpfFreq_ = kNone, ixScListen_ = kNone,
             ixIn_ = kNone, ixOut_ = kNone, ixIn2Sc_ = kNone, ixIn2Lk_ = kNone, ixSc2In_ = kNone,
             ixSc2Lk_ = kNone, ixLk2Sc_ = kNone, ixLk2In_ = kNone;
    Chan chans_[2];
    CompressorCurve curve_;
    ExpanderCurve expCurve_;
    DelayLine delay_;
    float link_[2] = {0.0F, 0.0F};
    float fFeedback_[2] = {0.0F, 0.0F};
    // Cached config values.
    float dryMixGain_ = 1.0F, wetMixGain_ = 1.0F;
    float scPreampLin_ = 1.0F;
    float in2ScGain_ = 0.0F, in2LkGain_ = 0.0F, sc2InGain_ = 0.0F, sc2LkGain_ = 0.0F;
    float lk2ScGain_ = 0.0F, lk2InGain_ = 0.0F;
    float thresholdDb_ = -12.0F, ratio_ = 4.0F, kneeDb_ = -6.0F;
    int mode_ = 0, scType_ = 0, scMode_ = 0, scSource_ = 0, splitSource_ = 0;
    int scKind_ = 0, lookaheadSamples_ = 0;
    bool split_ = false, listen_ = false, started_ = false;
    float inGainLin_ = 1.0F, outGainLin_ = 1.0F;
    std::string scInputDevice_;
    static constexpr const char* kTextNames[1] = {"sidechainInputDevice"};
};

}  // namespace

std::unique_ptr<Effect> makeCompressor() { return std::make_unique<DynamicsEffect>(Kind::Compressor); }
std::unique_ptr<Effect> makeGate() { return std::make_unique<DynamicsEffect>(Kind::Gate); }
std::unique_ptr<Effect> makeExpander() { return std::make_unique<DynamicsEffect>(Kind::Expander); }

}  // namespace ee
