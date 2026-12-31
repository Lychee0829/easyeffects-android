// Reverb - feedback delay network (FDN) reverb.
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

#include "common.h"
#include "ee/dsp.h"
#include "ee/effect_base.h"
#include "effects/effects.h"

namespace ee {
namespace {

using namespace fx;

const char* const kRoomSizeLabels[] = {"Small", "Medium", "Large", "Tunnel-like", "Large/smooth", "Experimental"};

class Reverb : public EffectBase {
public:
    static constexpr int kLines = 8;

    Reverb()
        : EffectBase(EffectInfo{"reverb", "Reverb", "Reverb", "Feedback delay network reverberation.", "native"},
                     {PC("inputGain", "Input gain", -36, 36, 0, 0.01F, ParamKind::Float, "dB"),
                      PC("outputGain", "Output gain", -36, 36, 0, 0.01F, ParamKind::Float, "dB"),
                      PE("roomSize", "Room size", kRoomSizeLabels, 6, 2),
                      PC("decayTime", "Decay time", 0.4F, 15, 1.5F, 0.01F, ParamKind::Float, "s"),
                      PC("hfDamp", "HF damping", 2000, 20000, 5000, 10, ParamKind::Float, "Hz"),
                      PC("diffusion", "Diffusion", 0, 1, 0.5F),
                      PC("amount", "Amount", -100, 6, -12, 0.01F, ParamKind::Float, "dB"),
                      PC("dry", "Dry", -100, 6, 0, 0.01F, ParamKind::Float, "dB"),
                      PC("predelay", "Pre-delay", 0, 500, 0, 0.1F, ParamKind::Float, "ms"),
                      PC("bassCut", "Bass cut", 20, 20000, 300, 1, ParamKind::Float, "Hz"),
                      PC("trebleCut", "Treble cut", 20, 20000, 5000, 1, ParamKind::Float, "Hz")}) {
        ixRoom_ = indexOf("roomSize");
        ixDecay_ = indexOf("decayTime");
        ixHfDamp_ = indexOf("hfDamp");
        ixDiffusion_ = indexOf("diffusion");
        ixAmount_ = indexOf("amount");
        ixDry_ = indexOf("dry");
        ixPredelay_ = indexOf("predelay");
        ixBassCut_ = indexOf("bassCut");
        ixTrebleCut_ = indexOf("trebleCut");
    }

    void prepare(double sampleRate, int maxBlock, int channels) override {
        EffectBase::prepare(sampleRate, maxBlock, channels);
        preDelay_.prepare(static_cast<int>(sampleRate * 0.55) + maxBlock + 8, 2);
        maxLineLen_ = static_cast<int>(sampleRate * 0.25);
        for (auto& ch : fdn_) {
            for (int i = 0; i < kLines; ++i) ch.buf[i].assign(static_cast<std::size_t>(maxLineLen_), 0.0F);
        }
        for (auto& ch : fdn_) {
            for (int i = 0; i < kLines; ++i) {
                ch.pos[i] = 0;
                ch.len[i] = 1024;
            }
            for (auto& d : ch.damp) d.reset();
            ch.diff1 = ch.diff2 = 0.0F;
        }
        reset();
    }

    void reset() override {
        preDelay_.reset();
        for (auto& ch : fdn_) {
            for (int i = 0; i < kLines; ++i) std::fill(ch.buf[i].begin(), ch.buf[i].end(), 0.0F);
            for (auto& d : ch.damp) d.reset();
            ch.diff1 = ch.diff2 = 0.0F;
        }
        dirty_.store(true, std::memory_order_release);
    }

    void process(float* const* audio, int channels, int frames) noexcept override {
        if (takeDirty()) updateConfig();
        if (frames <= 0 || channels <= 0) return;
        constexpr float kNorm = 0.35355339F;  // 1/sqrt(8)
        for (int i = 0; i < frames; ++i) {
            const float l = audio[0][i];
            const float r = channels > 1 ? audio[1][i] : l;
            preDelay_.push(0, l);
            preDelay_.push(1, r);
            const float pl = preDelay_.read(0, preDelaySamples_);
            const float pr = preDelay_.read(1, preDelaySamples_);
            for (int c = 0; c < 2; ++c) {
                auto& ch = fdn_[c];
                float in = c == 0 ? pl : pr;
                in = ch.bassCut.highPass(in);
                // Input diffusion (two Schroeder all-passes).
                float d1 = in - ch.allpass1_ * ch.diff1;
                ch.diff1 = in + ch.allpass1_ * d1;
                float d2 = d1 - ch.allpass2_ * ch.diff2;
                ch.diff2 = d1 + ch.allpass2_ * d2;
                in = d2;
                float out[kLines];
                float sum = 0.0F;
                for (int k = 0; k < kLines; ++k) {
                    const float v = ch.buf[k][static_cast<std::size_t>(ch.pos[k])];
                    out[k] = v;
                    sum += v;
                }
                for (int k = 0; k < kLines; ++k) {
                    float fb = out[k] - 0.25F * sum;
                    fb = ch.damp[k].lowPass(fb);
                    fb *= feedback_[k];
                    ch.buf[k][static_cast<std::size_t>(ch.pos[k])] = in * inputGain_[k] + fb;
                    if (++ch.pos[k] >= ch.len[k]) ch.pos[k] = 0;
                }
                float wet = sum * kNorm;
                wet = ch.trebleCut.lowPass(wet);
                ch.wet = wet;
            }
            const float dryGain = dbToLin(dry_);
            const float wetGain = dbToLin(amount_);
            for (int ch = 0; ch < channels; ++ch) {
                const int c = ch >= 2 ? 0 : ch;
                audio[ch][i] = audio[ch][i] * dryGain + fdn_[c].wet * wetGain;
            }
        }
    }

private:
    struct FdnChannel {
        std::array<std::vector<float>, kLines> buf;
        std::array<int, kLines> pos{};
        std::array<int, kLines> len{};
        std::array<OnePole, kLines> damp;
        OnePole bassCut, trebleCut;
        float diff1 = 0.0F, diff2 = 0.0F;
        float allpass1_ = 0.5F, allpass2_ = 0.5F;
        float wet = 0.0F;
    };

    void updateConfig() {
        const float decay = std::max(0.1F, value(ixDecay_));
        const float hf = value(ixHfDamp_);
        const float diffusion = value(ixDiffusion_);
        const float room = static_cast<float>(valueInt(ixRoom_));
        static constexpr float kBase[kLines] = {1557, 1617, 1491, 1422, 1277, 1356, 1188, 1116};
        static constexpr float kRoomScale[6] = {0.6F, 0.8F, 1.0F, 1.2F, 1.4F, 1.6F};
        const float scale = kRoomScale[std::clamp(static_cast<int>(room), 0, 5)] * static_cast<float>(sr_ / 44100.0);
        for (int k = 0; k < kLines; ++k) {
            int len = static_cast<int>(kBase[k] * scale) % maxLineLen_;
            len = std::clamp(len, 32, maxLineLen_ - 1);
            lateLen_[k] = len;
            feedback_[k] = std::pow(10.0F, -3.0F * static_cast<float>(len) / (decay * static_cast<float>(sr_)));
            inputGain_[k] = (k % 2 == 0 ? 1.0F : -1.0F) * 0.4F;
        }
        preDelaySamples_ = value(ixPredelay_) * 0.001F * static_cast<float>(sr_);
        amount_ = value(ixAmount_);
        dry_ = value(ixDry_);
        const float bassCut = value(ixBassCut_);
        const float trebleCut = value(ixTrebleCut_);
        for (auto& ch : fdn_) {
            for (int k = 0; k < kLines; ++k) {
                ch.len[k] = lateLen_[k];
                ch.damp[k].setLowPass(sr_, hf);
                ch.damp[k].reset();
            }
            ch.bassCut.setHighPass(sr_, bassCut);
            ch.bassCut.reset();
            ch.trebleCut.setLowPass(sr_, trebleCut);
            ch.trebleCut.reset();
            const float ap = std::clamp(0.3F + diffusion * 0.5F, 0.1F, 0.85F);
            ch.allpass1_ = ap;
            ch.allpass2_ = ap;
        }
    }

    uint32_t ixRoom_, ixDecay_, ixHfDamp_, ixDiffusion_, ixAmount_, ixDry_, ixPredelay_, ixBassCut_, ixTrebleCut_;
    DelayLine preDelay_;
    FdnChannel fdn_[2];
    std::array<int, kLines> lateLen_{};
    float feedback_[kLines] = {};
    float inputGain_[kLines] = {};
    float preDelaySamples_ = 0.0F;
    float amount_ = -12.0F, dry_ = 0.0F;
    int maxLineLen_ = 12000;
};

}  // namespace

std::unique_ptr<Effect> makeReverb() { return std::make_unique<Reverb>(); }

}  // namespace ee
