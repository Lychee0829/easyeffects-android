// Delay - stereo delay line with time/sample/distance modes.
#include <algorithm>
#include <cmath>
#include <vector>

#include "common.h"
#include "ee/dsp.h"
#include "ee/effect_base.h"
#include "effects/effects.h"

namespace ee {
namespace {

using namespace fx;

const char* const kModeLabels[] = {"Samples", "Distance", "Time"};

class Delay : public EffectBase {
public:
    Delay()
        : EffectBase(EffectInfo{"delay", "Delay", "Delay", "Stereo delay with feedback-free mixing.", "native"},
                     {PC("inputGain", "Input gain", -36, 36, 0, 0.01F, ParamKind::Float, "dB"),
                      PC("outputGain", "Output gain", -36, 36, 0, 0.01F, ParamKind::Float, "dB"),
                      PC("dryL", "Dry left", -80.01F, 20, -80.01F, 0.01F, ParamKind::Float, "dB"),
                      PC("dryR", "Dry right", -80.01F, 20, -80.01F, 0.01F, ParamKind::Float, "dB"),
                      PC("wetL", "Wet left", -80.01F, 20, 0, 0.01F, ParamKind::Float, "dB"),
                      PC("wetR", "Wet right", -80.01F, 20, 0, 0.01F, ParamKind::Float, "dB"),
                      PE("modeL", "Mode left", kModeLabels, 3, 2),
                      PE("modeR", "Mode right", kModeLabels, 3, 2),
                      PC("timeL", "Time left", 0, 1000, 0, 0.01F, ParamKind::Float, "ms"),
                      PC("timeR", "Time right", 0, 1000, 0, 0.01F, ParamKind::Float, "ms"),
                      PB("invertPhaseL", "Invert phase left", false),
                      PB("invertPhaseR", "Invert phase right", false),
                      PC("sampleL", "Samples left", 0, 10000, 0, 1, ParamKind::Int, "samples"),
                      PC("sampleR", "Samples right", 0, 10000, 0, 1, ParamKind::Int, "samples"),
                      PC("metersL", "Meters left", 0, 200, 0, 0.01F, ParamKind::Float, "m"),
                      PC("metersR", "Meters right", 0, 200, 0, 0.01F, ParamKind::Float, "m"),
                      PC("centimetersL", "Centimeters left", 0, 100, 0, 0.01F, ParamKind::Float, "cm"),
                      PC("centimetersR", "Centimeters right", 0, 100, 0, 0.01F, ParamKind::Float, "cm"),
                      PC("temperatureL", "Temperature left", -60, 60, 20, 0.01F, ParamKind::Float, "C"),
                      PC("temperatureR", "Temperature right", -60, 60, 20, 0.01F, ParamKind::Float, "C")}) {
        ixDryL_ = indexOf("dryL");
        ixDryR_ = indexOf("dryR");
        ixWetL_ = indexOf("wetL");
        ixWetR_ = indexOf("wetR");
        ixModeL_ = indexOf("modeL");
        ixModeR_ = indexOf("modeR");
        ixTimeL_ = indexOf("timeL");
        ixTimeR_ = indexOf("timeR");
        ixInvL_ = indexOf("invertPhaseL");
        ixInvR_ = indexOf("invertPhaseR");
        ixSampleL_ = indexOf("sampleL");
        ixSampleR_ = indexOf("sampleR");
        ixMetersL_ = indexOf("metersL");
        ixMetersR_ = indexOf("metersR");
        ixCmR_ = indexOf("centimetersR");
        ixCmL_ = indexOf("centimetersL");
        ixTempL_ = indexOf("temperatureL");
        ixTempR_ = indexOf("temperatureR");
    }

    void prepare(double sampleRate, int maxBlock, int channels) override {
        EffectBase::prepare(sampleRate, maxBlock, channels);
        delay_.prepare(static_cast<int>(sampleRate * 1.2) + 16, 2);
        delay_.reset();
    }

    void reset() override { delay_.reset(); dirty_.store(true, std::memory_order_release); }

    void process(float* const* audio, int channels, int frames) noexcept override {
        if (takeDirty()) updateConfig();
        if (frames <= 0 || channels <= 0) return;
        for (int i = 0; i < frames; ++i) {
            const float inL = audio[0][i];
            const float inR = channels > 1 ? audio[1][i] : inL;
            delay_.push(0, inL);
            delay_.push(1, inR);
            for (int ch = 0; ch < channels; ++ch) {
                const bool right = ch >= 1;
                const float dry = dbToLin(right ? dryR_ : dryL_);
                const float wet = dbToLin(right ? wetR_ : wetL_);
                const float d = right ? delayR_ : delayL_;
                float w = delay_.read(right ? 1 : 0, d) * wet;
                if (right ? invR_ : invL_) w = -w;
                audio[ch][i] = audio[ch][i] * dry + w;
            }
        }
    }

private:
    float computeDelay(uint32_t modeIx, uint32_t timeIx, uint32_t sampleIx, uint32_t metersIx,
                       uint32_t cmIx, uint32_t tempIx) const {
        switch (valueInt(modeIx)) {
            case 0: return std::clamp(value(sampleIx), 0.0F, 10000.0F);
            case 1: {
                const float speed = 331.3F + 0.606F * value(tempIx);
                const float dist = value(metersIx) + value(cmIx) * 0.01F;
                return std::clamp(dist / std::max(1.0F, speed) * static_cast<float>(sr_), 0.0F,
                                  static_cast<float>(sr_ * 1.0));
            }
            default: return std::clamp(value(timeIx) * 0.001F * static_cast<float>(sr_), 0.0F,
                                       static_cast<float>(sr_ * 1.0));
        }
    }

    void updateConfig() {
        dryL_ = value(ixDryL_);
        dryR_ = value(ixDryR_);
        wetL_ = value(ixWetL_);
        wetR_ = value(ixWetR_);
        invL_ = valueBool(ixInvL_);
        invR_ = valueBool(ixInvR_);
        delayL_ = computeDelay(ixModeL_, ixTimeL_, ixSampleL_, ixMetersL_, ixCmL_, ixTempL_);
        delayR_ = computeDelay(ixModeR_, ixTimeR_, ixSampleR_, ixMetersR_, ixCmR_, ixTempR_);
    }

    uint32_t ixDryL_, ixDryR_, ixWetL_, ixWetR_, ixModeL_, ixModeR_, ixTimeL_, ixTimeR_, ixInvL_, ixInvR_,
        ixSampleL_, ixSampleR_, ixMetersL_, ixMetersR_, ixCmL_, ixCmR_, ixTempL_, ixTempR_;
    DelayLine delay_;
    float dryL_ = -80.01F, dryR_ = -80.01F, wetL_ = 0.0F, wetR_ = 0.0F;
    float delayL_ = 0.0F, delayR_ = 0.0F;
    bool invL_ = false, invR_ = false;
};

}  // namespace

std::unique_ptr<Effect> makeDelay() { return std::make_unique<Delay>(); }

}  // namespace ee
