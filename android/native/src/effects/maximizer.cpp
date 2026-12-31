// Maximizer - loudness maximizer (boost into a brickwall limiter).
#include <algorithm>
#include <cmath>
#include <vector>

#include "ee/dsp.h"
#include "ee/effect_base.h"
#include "effects/effects.h"

namespace ee {
namespace {

ParamDesc p(const char* key, const char* label, float min, float max, float def, float step = 0.01F) {
    return ParamDesc{key, label, "", ParamKind::Float, min, max, def, step, nullptr, 0, false};
}

class Maximizer : public EffectBase {
public:
    Maximizer()
        : EffectBase(EffectInfo{"maximizer", "Maximizer", "Dynamics",
                                "Loudness maximizer with variable oversampling.", "native"},
                     {p("inputGain", "Input gain", -36, 36, 0), p("outputGain", "Output gain", -36, 36, 0), p("release", "Release", 1, 100, 25), p("threshold", "Threshold", -30, 0, 0)}) {
        ixInput_ = indexOf("inputGain");
        ixOutput_ = indexOf("outputGain");
        ixRelease_ = indexOf("release");
        ixThreshold_ = indexOf("threshold");
    }

    void prepare(double sampleRate, int maxBlock, int channels) override {
        EffectBase::prepare(sampleRate, maxBlock, channels);
        lookaheadSamples_ = static_cast<int>(0.005 * sr_);
        delay_.prepare(lookaheadSamples_ + maxBlock + 8, std::max(channels, 1));
    }

    void reset() override {
        delay_.reset();
        gain_ = 1.0F;
    }

    void process(float* const* audio, int channels, int frames) noexcept override {
        if (takeDirty()) {
            releaseCoeff_ = std::exp(-1.0F / std::max(1.0F, static_cast<float>(value(ixRelease_) * 0.001 * sr_)));
            thresholdLin_ = dbToLin(value(ixThreshold_));
            boost_ = dbToLin(-value(ixThreshold_));
            inGain_ = dbToLin(value(ixInput_));
            outGain_ = dbToLin(value(ixOutput_));
        }
        if (frames <= 0 || channels <= 0) return;
        for (int i = 0; i < frames; ++i) {
            float peak = 0.0F;
            for (int ch = 0; ch < channels; ++ch) {
                peak = std::max(peak, std::fabs(audio[ch][i] * inGain_ * boost_));
            }
            const float required = peak > thresholdLin_ ? thresholdLin_ / peak : 1.0F;
            if (required < gain_) {
                gain_ = required;  // instant attack; audio is delayed by the look-ahead
            } else {
                gain_ = required + releaseCoeff_ * (gain_ - required);
            }
            for (int ch = 0; ch < channels; ++ch) delay_.push(ch, audio[ch][i] * inGain_);
            for (int ch = 0; ch < channels; ++ch) {
                audio[ch][i] = delay_.read(ch, static_cast<float>(lookaheadSamples_)) * gain_ * boost_ * outGain_;
            }
        }
    }

private:
    uint32_t ixInput_ = 0, ixOutput_ = 1, ixRelease_ = 2, ixThreshold_ = 3;
    DelayLine delay_;
    float gain_ = 1.0F, releaseCoeff_ = 0.0F, thresholdLin_ = 1.0F, boost_ = 1.0F, inGain_ = 1.0F, outGain_ = 1.0F;
    int lookaheadSamples_ = 0;
};

}  // namespace

std::unique_ptr<Effect> makeMaximizer() { return std::make_unique<Maximizer>(); }

}  // namespace ee
