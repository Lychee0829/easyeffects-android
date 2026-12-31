// Limiter - look-ahead brickwall limiter.
#include <algorithm>
#include <cmath>
#include <string>
#include <string_view>
#include <vector>

#include "ee/dsp.h"
#include "ee/effect_base.h"
#include "effects/effects.h"

namespace ee {
namespace {

const char* const kModeLabels[] = {"Herm Thin", "Herm Wide", "Herm Tail", "Herm Duck", "Exp Thin", "Exp Wide",
                                   "Exp Tail", "Exp Duck", "Line Thin", "Line Wide", "Line Tail", "Line Duck"};
const char* const kOversamplingLabels[] = {"None", "Half x2/16 bit", "Half x2/24 bit", "Half x3/16 bit",
                                           "Half x3/24 bit", "Half x4/16 bit", "Half x4/24 bit", "Half x6/16 bit",
                                           "Half x6/24 bit", "Half x8/16 bit", "Half x8/24 bit", "Full x2/16 bit",
                                           "Full x2/24 bit", "Full x3/16 bit", "Full x3/24 bit", "Full x4/16 bit",
                                           "Full x4/24 bit", "Full x6/16 bit", "Full x6/24 bit", "Full x8/16 bit",
                                           "Full x8/24 bit", "True Peak/16 bit", "True Peak/24 bit"};
const char* const kDitherLabels[] = {"None", "7bit", "8bit", "11bit", "12bit", "15bit", "16bit", "23bit", "24bit"};
const char* const kSidechainTypeLabels[] = {"Internal", "External", "Link"};

ParamDesc p(const char* key, const char* label, float min, float max, float def, float step = 0.01F,
            ParamKind kind = ParamKind::Float, const char* const* labels = nullptr, uint8_t count = 0) {
    return ParamDesc{key, label, "", kind, min, max, def, step, labels, count, false};
}

class Limiter : public EffectBase {
public:
    Limiter()
        : EffectBase(EffectInfo{"limiter", "Limiter", "Dynamics",
                                "Brickwall look-ahead limiter with threshold, ceiling and release.", "native"},
                     buildParams()) {
        for (std::size_t i = 0; i < params().size(); ++i) {
            const std::string_view k = params()[i].key;
            if (k == "lookahead") ixLookahead_ = static_cast<uint32_t>(i);
            else if (k == "attack") ixAttack_ = static_cast<uint32_t>(i);
            else if (k == "release") ixRelease_ = static_cast<uint32_t>(i);
            else if (k == "threshold") ixThreshold_ = static_cast<uint32_t>(i);
            else if (k == "gainBoost") ixGainBoost_ = static_cast<uint32_t>(i);
            else if (k == "stereoLink") ixStereoLink_ = static_cast<uint32_t>(i);
            else if (k == "inputGain") ixIn_ = static_cast<uint32_t>(i);
            else if (k == "outputGain") ixOut_ = static_cast<uint32_t>(i);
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
        delay_.prepare(static_cast<int>(sampleRate * 0.05) + maxBlock + 8, std::max(channels, 1));
        qCap_ = static_cast<int>(sampleRate * 0.020) + 8;
        qIdx_.assign(static_cast<std::size_t>(qCap_), 0);
        qVal_.assign(static_cast<std::size_t>(qCap_), 1.0F);
        reset();
    }

    void reset() override {
        delay_.reset();
        gain_ = 1.0F;
        qHead_ = qTail_ = 0;
        sampleIndex_ = 0;
        lookaheadSamples_ = 0;
        dirty_.store(true, std::memory_order_release);
    }

    void process(float* const* audio, int channels, int frames) noexcept override {
        if (takeDirty()) updateConfig();
        if (frames <= 0 || channels <= 0) return;
        if (inGainLin_ != 1.0F) {
            for (int ch = 0; ch < channels; ++ch) {
                for (int i = 0; i < frames; ++i) audio[ch][i] *= inGainLin_;
            }
        }

        const int L = lookaheadSamples_;
        for (int i = 0; i < frames; ++i) {
            const uint64_t sample = sampleIndex_++;
            float peak = 0.0F;
            for (int ch = 0; ch < channels; ++ch) {
                const float v = std::fabs(audio[ch][i]);
                peak = std::max(peak, v);
            }
            const float required = peak > thresholdLin_ ? thresholdLin_ / peak : 1.0F;
            // Monotonic queue of the minimum required gain over the last L+1
            // samples. The sample emitted now was fed L samples ago, so the
            // minimum over [sample-L, sample] guarantees it never exceeds the
            // threshold.
            while (qHead_ != qTail_) {
                const int last = (qTail_ - 1 + qCap_) % qCap_;
                if (qVal_[static_cast<std::size_t>(last)] >= required) {
                    qTail_ = last;
                } else {
                    break;
                }
            }
            qIdx_[static_cast<std::size_t>(qTail_)] = sample;
            qVal_[static_cast<std::size_t>(qTail_)] = required;
            qTail_ = (qTail_ + 1) % qCap_;
            while (qHead_ != qTail_ &&
                   qIdx_[static_cast<std::size_t>(qHead_)] +
                           static_cast<uint64_t>(L) <
                       sample) {
                qHead_ = (qHead_ + 1) % qCap_;
            }
            const float windowMin = qHead_ == qTail_ ? 1.0F : qVal_[static_cast<std::size_t>(qHead_)];
            if (windowMin < gain_) {
                gain_ = windowMin + attackCoeff_ * (gain_ - windowMin);
            } else {
                gain_ = windowMin + releaseCoeff_ * (gain_ - windowMin);
            }
            // Never let the smoothed gain release faster than the window allows.
            const float applied = std::min(gain_, windowMin);
            // Push dry samples and read delayed ones.
            for (int ch = 0; ch < channels; ++ch) {
                delay_.push(ch, audio[ch][i]);
            }
            for (int ch = 0; ch < channels; ++ch) {
                audio[ch][i] = delay_.read(ch, static_cast<float>(L)) * applied * makeupLin_;
            }
        }
        if (outGainLin_ != 1.0F) {
            for (int ch = 0; ch < channels; ++ch) {
                for (int i = 0; i < frames; ++i) audio[ch][i] *= outGainLin_;
            }
        }
    }

private:
    static std::vector<ParamDesc> buildParams() {
        return {
            p("inputGain", "Input gain", -36, 36, 0),
            p("outputGain", "Output gain", -36, 36, 0),
            p("mode", "Mode", 0, 11, 0, 1, ParamKind::Enum, kModeLabels, 12),
            p("oversampling", "Oversampling", 0, 22, 0, 1, ParamKind::Enum, kOversamplingLabels, 23),
            p("dithering", "Dithering", 0, 8, 0, 1, ParamKind::Enum, kDitherLabels, 9),
            p("sidechainType", "Sidechain type", 0, 2, 0, 1, ParamKind::Enum, kSidechainTypeLabels, 3),
            p("lookahead", "Look-ahead", 0.1F, 20, 5),
            p("attack", "Attack", 0.25F, 20, 5),
            p("release", "Release", 0.25F, 20, 5),
            p("threshold", "Threshold", -48, 0, 0),
            p("gainBoost", "Gain boost", 0, 1, 1, 1, ParamKind::Bool),
            p("sidechainPreamp", "Sidechain preamp", -80.01F, 40, 0),
            p("stereoLink", "Stereo link", 0, 100, 100, 0.1F),
            p("alr", "Auto level release", 0, 1, 0, 1, ParamKind::Bool),
            p("alrAttack", "ALR attack", 0.1F, 200.0F, 5, 0.1F),
            p("alrRelease", "ALR release", 10, 1000, 50, 1),
            p("alrKnee", "ALR knee", -12, 12, 0),
            p("alrKneeSmooth", "ALR knee smooth", -48, 0, -5),
            p("inputToSidechain", "Input to sidechain", -80.01F, 40, -80.01F),
            p("inputToLink", "Input to link", -80.01F, 40, -80.01F),
            p("sidechainToInput", "Sidechain to input", -80.01F, 40, -80.01F),
            p("sidechainToLink", "Sidechain to link", -80.01F, 40, -80.01F),
            p("linkToSidechain", "Link to sidechain", -80.01F, 40, -80.01F),
            p("linkToInput", "Link to input", -80.01F, 40, -80.01F),
        };
    }

    void updateConfig() {
        const float la = std::clamp(value(ixLookahead_), 0.0F, 20.0F);
        lookaheadSamples_ = static_cast<int>(std::lround(la * 0.001 * sr_));
        const float attackMs = std::min(value(ixAttack_), std::max(0.05F, la));
        attackCoeff_ = std::exp(-1.0F / std::max(1.0F, static_cast<float>(attackMs * 0.001 * sr_)));
        releaseCoeff_ = std::exp(-1.0F / std::max(1.0F, static_cast<float>(value(ixRelease_) * 0.001 * sr_)));
        thresholdLin_ = dbToLin(value(ixThreshold_) - value(ixSidechainPreamp_));
        makeupLin_ = valueBool(ixGainBoost_) ? dbToLin(-value(ixThreshold_)) : 1.0F;
        inGainLin_ = dbToLin(value(ixIn_));
        outGainLin_ = dbToLin(value(ixOut_));
        (void)ixStereoLink_;
    }

    uint32_t ixLookahead_ = 0, ixAttack_ = 1, ixRelease_ = 2, ixThreshold_ = 3, ixGainBoost_ = 4,
             ixSidechainPreamp_ = 5, ixStereoLink_ = 6;
    DelayLine delay_;
    float gain_ = 1.0F;
    float attackCoeff_ = 0.0F, releaseCoeff_ = 0.0F;
    float thresholdLin_ = 1.0F, makeupLin_ = 1.0F;
    uint32_t ixIn_ = 0, ixOut_ = 1;
    float inGainLin_ = 1.0F, outGainLin_ = 1.0F;
    std::vector<uint64_t> qIdx_;
    std::vector<float> qVal_;
    int qCap_ = 0, qHead_ = 0, qTail_ = 0;
    uint64_t sampleIndex_ = 0;
    int lookaheadSamples_ = 0;
    std::string scInputDevice_;
    static constexpr const char* kTextNames[1] = {"sidechainInputDevice"};
};

}  // namespace

std::unique_ptr<Effect> makeLimiter() { return std::make_unique<Limiter>(); }

}  // namespace ee
