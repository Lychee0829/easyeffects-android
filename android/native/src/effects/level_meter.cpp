// Level meter - peak, RMS and EBU R128-style loudness (momentary/integrated).
#include <algorithm>
#include <atomic>
#include <cmath>
#include <deque>
#include <vector>

#include "ee/dsp.h"
#include "ee/effect_base.h"
#include "effects/effects.h"

namespace ee {
namespace {

class LevelMeter : public EffectBase {
public:
    static constexpr int kMeters = 6;
    static constexpr const char* kNames[kMeters] = {"Peak L (dB)", "Peak R (dB)", "RMS L (dB)",
                                                    "RMS R (dB)", "Momentary (LUFS)", "Integrated (LUFS)"};

    LevelMeter()
        : EffectBase(EffectInfo{"level_meter", "Level meter", "Analysis",
                                "Output peak/RMS/EBU R128 loudness meter.", "native"},
                     {}) {}

    void prepare(double sampleRate, int maxBlock, int channels) override {
        EffectBase::prepare(sampleRate, maxBlock, channels);
        for (int ch = 0; ch < 2; ++ch) {
            kShelf_[ch] = designBiquad(FilterShape::HighShelf, sr_, 1681.97, 0.7071, 4.0);
            kHighPass_[ch] = designBiquad(FilterShape::HighPass, sr_, 38.13, 0.5, 0.0);
        }
        rmsCoeff_ = std::exp(-1.0F / static_cast<float>(0.3 * sr_));
        peakDecay_ = std::exp(-1.0F / static_cast<float>(1.5 * sr_));
        momentCoeff_ = std::exp(-1.0F / static_cast<float>(0.4 * sr_));
        hopSamples_ = std::max(1, static_cast<int>(0.1 * sr_));
        reset();
    }

    void reset() override {
        for (int ch = 0; ch < 2; ++ch) {
            kShelf_[ch].reset();
            kHighPass_[ch].reset();
            peak_[ch] = 0.0F;
            rmsSq_[ch] = 0.0F;
            kSq_[ch] = 0.0F;
        }
        hopEnergy_ = 0.0F;
        hopFrames_ = 0;
        momentaryEnergy_ = 0.0F;
        history_.clear();
        integrated_ = 0.0F;
        publish();
    }

    void process(float* const* audio, int channels, int frames) noexcept override {
        if (frames <= 0 || channels <= 0) return;
        for (int i = 0; i < frames; ++i) {
            float stereoK = 0.0F;
            for (int ch = 0; ch < 2; ++ch) {
                const int c = std::min(ch, channels - 1);
                const float x = audio[c][i];
                const float a = std::fabs(x);
                peak_[ch] = std::max(a, peak_[ch]);
                rmsSq_[ch] = rmsCoeff_ * rmsSq_[ch] + (1.0F - rmsCoeff_) * x * x;
                float k = kShelf_[ch].process(x);
                k = kHighPass_[ch].process(k);
                const float e = k * k;
                kSq_[ch] = kSq_[ch] * momentCoeff_ + (1.0F - momentCoeff_) * e;
                stereoK += e;
            }
            hopEnergy_ += stereoK;
            ++hopFrames_;
            if (hopFrames_ >= hopSamples_) {
                const float meanEnergy = hopEnergy_ / static_cast<float>(hopFrames_ * 2);
                messageStep(std::max(meanEnergy, 1.0e-12F));
                hopEnergy_ = 0.0F;
                hopFrames_ = 0;
            }
        }
        for (int ch = 0; ch < 2; ++ch) {
            peak_[ch] *= peakDecay_;
        }
        publish();
    }

    int meterCount() const override { return kMeters; }
    const char* meterName(int i) const override { return (i >= 0 && i < kMeters) ? kNames[i] : ""; }
    float meter(int i) const override { return meters_[i].load(std::memory_order_relaxed); }

private:
    void messageStep(float meanEnergy) noexcept {
        // meanEnergy is the mean K-weighted squared value over the hop.
        momentaryEnergy_ = momentCoeff_ * momentaryEnergy_ + (1.0F - momentCoeff_) * meanEnergy;
        const float momentary = energyToLufs(momentaryEnergy_);
        momentLufs_ = momentary;
        // Integrated: 400 ms momentary energies, gated at -70 LUFS absolute.
        const float blockEnergy = momentaryEnergy_;
        if (energyToLufs(blockEnergy) > -70.0F) {
            history_.push_back(blockEnergy);
            if (history_.size() > 3000) history_.pop_front();
        }
        float sum = 0.0F;
        for (float e : history_) sum += e;
        if (!history_.empty()) {
            const float meanAll = sum / static_cast<float>(history_.size());
            const float relGate = energyToLufs(meanAll) - 10.0F;
            float sumGated = 0.0F;
            int n = 0;
            for (float e : history_) {
                if (energyToLufs(e) > relGate) {
                    sumGated += e;
                    ++n;
                }
            }
            if (n > 0) integrated_ = energyToLufs(sumGated / static_cast<float>(n));
        }
    }

    static float energyToLufs(float e) noexcept {
        return e > 1.0e-12F ? -0.691F + 10.0F * std::log10(e) : -120.0F;
    }

    void publish() noexcept {
        meters_[0].store(linToDb(peak_[0]), std::memory_order_relaxed);
        meters_[1].store(linToDb(peak_[1]), std::memory_order_relaxed);
        meters_[2].store(linToDb(std::sqrt(std::max(rmsSq_[0], 0.0F))), std::memory_order_relaxed);
        meters_[3].store(linToDb(std::sqrt(std::max(rmsSq_[1], 0.0F))), std::memory_order_relaxed);
        meters_[4].store(momentLufs_, std::memory_order_relaxed);
        meters_[5].store(integrated_, std::memory_order_relaxed);
    }

    Biquad kShelf_[2], kHighPass_[2];
    float peak_[2] = {0.0F, 0.0F};
    float rmsSq_[2] = {0.0F, 0.0F};
    float kSq_[2] = {0.0F, 0.0F};
    float rmsCoeff_ = 0.0F, peakDecay_ = 0.0F, momentCoeff_ = 0.0F;
    float hopEnergy_ = 0.0F;
    int hopFrames_ = 0;
    int hopSamples_ = 4800;
    float momentaryEnergy_ = 0.0F;
    float momentLufs_ = -120.0F;
    float integrated_ = -120.0F;
    std::deque<float> history_;
    std::atomic<float> meters_[kMeters]{};
};

constexpr const char* LevelMeter::kNames[LevelMeter::kMeters];

}  // namespace

std::unique_ptr<Effect> makeLevelMeter() { return std::make_unique<LevelMeter>(); }

}  // namespace ee
