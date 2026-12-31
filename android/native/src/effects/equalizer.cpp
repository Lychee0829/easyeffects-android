// Equalizer - 32-band stereo parametric EQ (IIR filters).
#include <array>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "pass_design.h"
#include "ee/effect_base.h"
#include "effects/effects.h"

namespace ee {
namespace {

constexpr int kMaxBands = 32;
constexpr int kMaxStages = 256;

const char* const kTypeLabels[] = {"Off", "Bell", "Hi-pass", "Hi-shelf", "Lo-pass", "Lo-shelf",
                                   "Notch", "Resonance", "Allpass", "Bandpass", "Ladder-pass", "Ladder-rej"};
const char* const kSlopeLabels[] = {"x1", "x2", "x3", "x4"};
const char* const kModeLabels[] = {"IIR", "FIR", "FFT", "SPM", "MP FIR", "MP FFT", "MP SPM"};
const char* const kBandModeLabels[] = {"RLC (BT)", "RLC (MT)", "BWC (BT)", "BWC (MT)",
                                      "LRX (BT)", "LRX (MT)", "APO (DR)"};
const char* const kDecrampLabels[] = {"Off", "x2", "x3", "x4", "x6", "x8"};

ParamDesc p(const char* key, const char* label, float min, float max, float def, float step = 0.01F,
            ParamKind kind = ParamKind::Float, const char* const* labels = nullptr, uint8_t labelCount = 0,
            bool logScale = false) {
    return ParamDesc{key, label, "", kind, min, max, def, step, labels, labelCount, logScale};
}

ParamDesc pw(const char* key, const char* label, float min, float max, float def) {
    ParamDesc d = p(key, label, min, max, def);
    d.unit = "oct";
    return d;
}

struct BandParams {
    uint32_t gain = 0, freq = 0, q = 0, width = 0, type = 0, slope = 0, mute = 0, solo = 0, mode = 0;
};

class Equalizer : public EffectBase {
public:
    Equalizer()
        : EffectBase(EffectInfo{"equalizer", "Equalizer", "Equalizer",
                                "32-band parametric equalizer with multiple filter types and channel splitting.",
                                "native"},
                     buildParams()) {
        common_.numBands = indexOf("numBands");
        common_.splitChannels = indexOf("splitChannels");
        common_.inGain = indexOf("inputGain");
        common_.outGain = indexOf("outputGain");
        common_.balance = indexOf("balance");
        common_.pitchLeft = indexOf("pitchLeft");
        common_.pitchRight = indexOf("pitchRight");
        common_.mode = indexOf("mode");
        common_.decramp = indexOf("decramp");
        common_.viewLeftChannel = indexOf("viewLeftChannel");
        for (int ch = 0; ch < 2; ++ch) {
            for (int n = 0; n < kMaxBands; ++n) {
                const std::string prefix = (ch == 0 ? std::string("band") : std::string("rightBand")) + std::to_string(n);
                auto& b = bands_[ch][n];
                b.gain = indexOf(prefix + "Gain");
                b.freq = indexOf(prefix + "Frequency");
                b.q = indexOf(prefix + "Q");
                b.width = indexOf(prefix + "Width");
                b.type = indexOf(prefix + "Type");
                b.slope = indexOf(prefix + "Slope");
                b.mute = indexOf(prefix + "Mute");
                b.solo = indexOf(prefix + "Solo");
                b.mode = indexOf(prefix + "Mode");
            }
        }
    }

    void reset() override {
        for (int ch = 0; ch < 2; ++ch) {
            for (int s = 0; s < kMaxStages; ++s) filters_[ch][s].reset();
        }
    }

    void process(float* const* audio, int channels, int frames) noexcept override {
        if (takeDirty()) {
            rebuild();
        }
        if (frames <= 0 || channels <= 0) return;
        channels = std::min(channels, 2);
        const float inG = dbToLin(value(common_.inGain));
        const float outG = dbToLin(value(common_.outGain));
        if (inG != 1.0F) {
            for (int ch = 0; ch < channels; ++ch) {
                for (int i = 0; i < frames; ++i) audio[ch][i] *= inG;
            }
        }
        for (int ch = 0; ch < channels; ++ch) {
            // Every channel owns its filter state: even when the left/right band
            // settings are shared (split == false), the two channels must not
            // run through the same biquad state, otherwise the right channel is
            // filtered with a state history that contains the left channel.
            const int chain = ch;
            const float bal = ch == 1 ? balRight_ : balLeft_;
            float* x = audio[ch];
            const int count = stageCount_[chain];
            if (count == 0) {
                for (int i = 0; i < frames; ++i) x[i] *= bal;
                continue;
            }
            if (bal != 1.0F) {
                for (int i = 0; i < frames; ++i) x[i] *= bal;
            }
            for (int s = 0; s < count; ++s) {
                Biquad& f = filters_[ch][s];
                for (int i = 0; i < frames; ++i) x[i] = f.process(x[i]);
            }
        }
        if (outG != 1.0F) {
            for (int ch = 0; ch < channels; ++ch) {
                for (int i = 0; i < frames; ++i) audio[ch][i] *= outG;
            }
        }
    }

private:
    static std::vector<ParamDesc> buildParams() {
        std::vector<ParamDesc> v;
        v.push_back(p("inputGain", "Input gain", -36, 36, 0));
        v.push_back(p("outputGain", "Output gain", -36, 36, 0));
        v.push_back(p("numBands", "Number of bands", 1, 32, 32, 1, ParamKind::Int));
        v.push_back(p("splitChannels", "Split channels", 0, 1, 0, 1, ParamKind::Bool));
        v.push_back(p("balance", "Balance", -100, 100, 0));
        v.push_back(p("pitchLeft", "Pitch left", -120, 120, 0));
        v.push_back(p("pitchRight", "Pitch right", -120, 120, 0));
        v.push_back(p("mode", "Mode", 0, 6, 0, 1, ParamKind::Enum, kModeLabels, 7));
        v.push_back(p("decramp", "Decramp", 0, 5, 0, 1, ParamKind::Enum, kDecrampLabels, 6));
        v.push_back(p("viewLeftChannel", "View left channel", 0, 1, 1, 1, ParamKind::Bool));
        // Keys must outlive the ParamDesc list: build a single static pool once.
        static const std::vector<std::string> pool = [] {
            std::vector<std::string> k;
            k.reserve(2 * kMaxBands * 9);
            for (int ch = 0; ch < 2; ++ch) {
                const std::string prefix = ch == 0 ? "band" : "rightBand";
                for (int n = 0; n < kMaxBands; ++n) {
                    const std::string base = prefix + std::to_string(n);
                    for (const char* suffix : {"Gain", "Frequency", "Q", "Width", "Type", "Slope", "Mute", "Solo",
                                               "Mode"}) {
                        k.push_back(base + suffix);
                    }
                }
            }
            return k;
        }();
        std::size_t ki = 0;
        for (int ch = 0; ch < 2; ++ch) {
            for (int n = 0; n < kMaxBands; ++n) {
                const float defFreq = static_cast<float>(22.4 * std::pow(18058.4 / 22.4, n / 31.0));
                v.push_back(p(pool[ki++].c_str(), "Gain", -36, 36, 0));
                v.push_back(p(pool[ki++].c_str(), "Frequency", 10, 24000, defFreq, 0.01F, ParamKind::Float, nullptr, 0, true));
                v.push_back(p(pool[ki++].c_str(), "Q", 0.05F, 100, 4.36F));
                v.push_back(pw(pool[ki++].c_str(), "Width", 0.01F, 10, 0.5F));
                v.push_back(p(pool[ki++].c_str(), "Type", 0, 11, 1, 1, ParamKind::Enum, kTypeLabels, 12));
                v.push_back(p(pool[ki++].c_str(), "Slope", 0, 3, 0, 1, ParamKind::Enum, kSlopeLabels, 4));
                v.push_back(p(pool[ki++].c_str(), "Mute", 0, 1, 0, 1, ParamKind::Bool));
                v.push_back(p(pool[ki++].c_str(), "Solo", 0, 1, 0, 1, ParamKind::Bool));
                v.push_back(p(pool[ki++].c_str(), "Mode", 0, 6, 6, 1, ParamKind::Enum, kBandModeLabels, 7));
            }
        }
        return v;
    }

    void rebuild() noexcept {
        const int numBands = std::clamp(valueInt(common_.numBands), 1, kMaxBands);
        const bool split = valueBool(common_.splitChannels);
        const float balance = value(common_.balance);
        balLeft_ = balance > 0.0F ? 1.0F - balance / 100.0F : 1.0F;
        balRight_ = balance < 0.0F ? 1.0F + balance / 100.0F : 1.0F;

        for (int ch = 0; ch < 2; ++ch) {
            // Both channels always get a chain. When channels are not split the
            // right channel reuses the left channel's band settings but keeps
            // its own filter state.
            const auto& bands = (split || ch == 0) ? bands_[ch] : bands_[0];
            bool anySolo = false;
            for (int n = 0; n < numBands; ++n) {
                anySolo = anySolo || valueBool(bands[n].solo);
            }
            int count = 0;
            for (int n = 0; n < numBands; ++n) {
                const auto& b = bands[n];
                const int type = valueInt(b.type);
                if (type == 0 || valueBool(b.mute)) continue;
                if (anySolo && !valueBool(b.solo)) continue;
                const double freq = value(b.freq) * std::exp2(value(ch ? common_.pitchRight : common_.pitchLeft) / 12.0);
                const double q = std::max(0.05, static_cast<double>(value(b.q)));
                const double gain = value(b.gain);
                const int slope = valueInt(b.slope) + 1;
                auto add = [&](FilterShape shape, int stages, double qq) {
                    const int mode = valueInt(b.mode);
                    const bool pass = type == 2 || type == 4;
                    const int total = pass ? passCount(mode, stages) : stages;
                    for (int s = 0; s < total && count < kMaxStages; ++s) {
                        filters_[ch][count++] = pass ? passSection(shape, sr_, freq, qq, mode, stages, s)
                                                     : designBiquad(shape, sr_, freq, qq, gain);
                    }
                };
                switch (type) {
                    case 1: add(FilterShape::Bell, 1, q); break;
                    case 2: add(FilterShape::HighPass, slope, q); break;
                    case 3: add(FilterShape::HighShelf, 1, q); break;
                    case 4: add(FilterShape::LowPass, slope, q); break;
                    case 5: add(FilterShape::LowShelf, 1, q); break;
                    case 6: add(FilterShape::Notch, 1, q); break;
                    case 7: add(FilterShape::Bell, 1, q); break;
                    case 8: add(FilterShape::AllPass, 1, q); break;
                    case 9: {
                        const double ratio = std::exp2(value(b.width));
                        add(FilterShape::BandPass, 1, std::sqrt(ratio) / (ratio - 1));
                        break;
                    }
                    case 10: add(FilterShape::LowPass, slope, q); break;
                    case 11: add(FilterShape::Notch, slope, q); break;
                    default: break;
                }
            }
            stageCount_[ch] = count;
        }
    }

    struct Common {
        uint32_t inGain, outGain, numBands, splitChannels, balance, pitchLeft, pitchRight, mode, decramp,
            viewLeftChannel;
    } common_{};
    std::array<std::array<BandParams, kMaxBands>, 2> bands_{};
    Biquad filters_[2][kMaxStages];
    int stageCount_[2] = {0, 0};
    float balLeft_ = 1.0F, balRight_ = 1.0F;
};

}  // namespace

std::unique_ptr<Effect> makeEqualizer() { return std::make_unique<Equalizer>(); }

}  // namespace ee
