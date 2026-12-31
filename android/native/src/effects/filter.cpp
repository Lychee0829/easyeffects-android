// Filter - single multi-mode filter with selectable slope.
#include <array>
#include <cmath>
#include <vector>

#include "pass_design.h"
#include "ee/effect_base.h"
#include "effects/effects.h"

namespace ee {
namespace {

const char* const kTypeLabels[] = {"Low-pass", "High-pass", "Low-shelf", "High-shelf", "Bell",
                                   "Band-pass", "Notch", "Resonance", "Ladder-pass", "Ladder-rejection", "All-pass"};
const char* const kSlopeLabels[] = {"x1", "x2", "x3", "x4", "x6", "x8", "x12", "x16"};
const char* const kEqualModeLabels[] = {"IIR", "FIR", "FFT", "SPM", "MP FIR", "MP FFT", "MP SPM"};
const char* const kModeLabels[] = {"RLC (BT)", "RLC (MT)", "BWC (BT)", "BWC (MT)", "LRX (BT)", "LRX (MT)", "APO (DR)"};
const char* const kDecrampLabels[] = {"Off", "x2", "x3", "x4", "x6", "x8"};

ParamDesc p(const char* key, const char* label, float min, float max, float def, float step = 0.01F,
            ParamKind kind = ParamKind::Float, const char* const* labels = nullptr, uint8_t count = 0) {
    return ParamDesc{key, label, "", kind, min, max, def, step, labels, count, false};
}

constexpr int kMaxStages = 32;

class Filter : public EffectBase {
public:
    Filter()
        : EffectBase(EffectInfo{"filter", "Filter", "Equalizer",
                                "Low-pass, high-pass, band-pass and band-reject filter with selectable slope.",
                                "native"},
                     buildParams()) {
        type_ = indexOf("type");
        equalMode_ = indexOf("equalMode");
        mode_ = indexOf("mode");
        slope_ = indexOf("slope");
        frequency_ = indexOf("frequency");
        width_ = indexOf("width");
        quality_ = indexOf("quality");
        gain_ = indexOf("gain");
        balance_ = indexOf("balance");
        decramp_ = indexOf("decramp");
        inGain_ = indexOf("inputGain");
        outGain_ = indexOf("outputGain");
    }

    void reset() override {
        for (auto& channel : stage_) for (auto& f : channel) f.reset();
    }

    void process(float* const* audio, int channels, int frames) noexcept override {
        if (takeDirty()) rebuild();
        if (frames <= 0 || channels <= 0) return;
        channels = std::min(channels, 2);
        if (inGainLin_ != 1.0F) {
            for (int ch = 0; ch < channels; ++ch) {
                for (int i = 0; i < frames; ++i) audio[ch][i] *= inGainLin_;
            }
        }
        const float gl = balLeft_, gr = balRight_;
        if (gl != 1.0F || gr != 1.0F) {
            for (int ch = 0; ch < channels; ++ch) {
                const float g = (ch == 1) ? gr : gl;
                if (g != 1.0F) {
                    for (int i = 0; i < frames; ++i) audio[ch][i] *= g;
                }
            }
        }
        for (int s = 0; s < stageCount_; ++s) {
            for (int ch = 0; ch < channels; ++ch) {
                float* x = audio[ch];
                for (int i = 0; i < frames; ++i) x[i] = stage_[ch][s].process(x[i]);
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
            p("type", "Type", 0, 10, 0, 1, ParamKind::Enum, kTypeLabels, 11),
            p("equalMode", "Equalizer mode", 0, 6, 0, 1, ParamKind::Enum, kEqualModeLabels, 7),
            p("mode", "Mode", 0, 6, 0, 1, ParamKind::Enum, kModeLabels, 7),
            p("slope", "Slope", 0, 7, 0, 1, ParamKind::Enum, kSlopeLabels, 8),
            p("frequency", "Frequency", 10, 24000, 2000),
            p("width", "Width", 0, 12, 4.0F),
            p("quality", "Quality", 0, 100, 0),
            p("gain", "Gain", -36, 36, 0),
            p("balance", "Balance", -100, 100, 0),
            p("decramp", "Decramp", 0, 5, 0, 1, ParamKind::Enum, kDecrampLabels, 6),
        };
    }

    void rebuild() noexcept {
        const int type = valueInt(type_);
        static constexpr int kSlopeStages[8] = {1, 2, 3, 4, 6, 8, 12, 16};
        const int slope = std::clamp(valueInt(slope_), 0, 7);
        const double freq = value(frequency_);
        const double quality = value(quality_);
        double q = quality > 0.05 ? quality : 0.7071;
        if (type == 5 || type == 6 || type == 7) {
            // Width in octaves widens/narrows the band when quality is untouched.
            if (quality <= 0.05) {
                const double w = std::clamp(static_cast<double>(value(width_)), 0.05, 12.0);
                const double ratio = std::pow(2.0, w);
                q = std::sqrt(ratio) / (ratio - 1.0);
            }
        }
        const double gain = value(gain_);
        const float balance = value(balance_);
        inGainLin_ = dbToLin(value(inGain_));
        outGainLin_ = dbToLin(value(outGain_));
        balLeft_ = balance > 0.0F ? 1.0F - balance / 100.0F : 1.0F;
        balRight_ = balance < 0.0F ? 1.0F + balance / 100.0F : 1.0F;

        auto addStages = [&](FilterShape shape, int stages, double qq) {
            const int mode = valueInt(mode_);
            const bool pass = type == 0 || type == 1;
            const int total = pass ? passCount(mode, stages) : stages;
            for (int s = 0; s < total && stageCount_ < kMaxStages; ++s) {
                stage_[0][stageCount_] = stage_[1][stageCount_] = pass
                    ? passSection(shape, sr_, freq, qq, mode, stages, s)
                    : designBiquad(shape, sr_, freq, qq, gain);
                ++stageCount_;
            }
        };
        stageCount_ = 0;
        switch (type) {
            case 0: addStages(FilterShape::LowPass, kSlopeStages[slope], q); break;
            case 1: addStages(FilterShape::HighPass, kSlopeStages[slope], q); break;
            case 2: addStages(FilterShape::LowShelf, 1, q); break;
            case 3: addStages(FilterShape::HighShelf, 1, q); break;
            case 4: addStages(FilterShape::Bell, 1, q); break;
            case 5: addStages(FilterShape::BandPass, 1, q); break;
            case 6: addStages(FilterShape::Notch, 1, q); break;
            case 7: addStages(FilterShape::Bell, 1, q); break;
            case 8: addStages(FilterShape::LowPass, kSlopeStages[slope], q); break;
            case 9: addStages(FilterShape::Notch, kSlopeStages[slope], q); break;
            case 10: addStages(FilterShape::AllPass, 1, q); break;
            default: break;
        }
    }

    uint32_t type_, equalMode_, mode_, slope_, frequency_, width_, quality_, gain_, balance_, decramp_;
    uint32_t inGain_, outGain_;
    Biquad stage_[2][kMaxStages];
    int stageCount_ = 0;
    float balLeft_ = 1.0F, balRight_ = 1.0F;
    float inGainLin_ = 1.0F, outGainLin_ = 1.0F;
};

}  // namespace

std::unique_ptr<Effect> makeFilter() { return std::make_unique<Filter>(); }

}  // namespace ee
