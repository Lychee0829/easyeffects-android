// EasyEffects Android - Crystalizer and Crusher.
#include <algorithm>
#include <array>
#include <cmath>
#include <deque>
#include <memory>
#include <string>
#include <vector>

#include "common.h"
#include "crystal_dsp.h"
#include "ee/dsp.h"
#include "ee/effect_base.h"
#include "effects/effects.h"

namespace ee {
namespace {

using namespace fx;

const char* internStr(const std::string& s) {
    static std::deque<std::string> pool;
    pool.push_back(s);
    return pool.back().c_str();
}

// ===========================================================================
// Crystalizer.
// ===========================================================================
constexpr int kCrystalBands = 13;
constexpr float kCrystalGamma = 0.413F;

std::vector<ParamDesc> makeCrystalParams() {
    std::vector<ParamDesc> p;
    p.push_back(PC("inputGain", "Input gain", -36, 36, 0, 0.01F, ParamKind::Float, "dB"));
    p.push_back(PC("outputGain", "Output gain", -36, 36, 0, 0.01F, ParamKind::Float, "dB"));
    p.push_back(PB("adaptiveIntensity", "Adaptive intensity", true));
    p.push_back(PB("oversampling", "Oversampling", true));
    p.push_back(PC("oversamplingQuality", "Oversampling quality", 0, 10, 5, 1, ParamKind::Float, ""));
    p.push_back(PB("useFixedQuantum", "Use fixed quantum", false));
    p.push_back(PC("transitionBand", "Transition band", 10, 1000, 120, 1, ParamKind::Float, "Hz"));
    for (int b = 0; b < kCrystalBands; ++b) {
        const std::string n = std::to_string(b);
        p.push_back(PC(internStr("intensityBand" + n), internStr("Band " + n + " intensity"), -40, 32, 0, 0.01F,
                       ParamKind::Float, "dB"));
    }
    for (int b = 0; b < kCrystalBands; ++b) {
        const std::string n = std::to_string(b);
        p.push_back(PB(internStr("muteBand" + n), internStr("Band " + n + " mute"), false));
    }
    for (int b = 0; b < kCrystalBands; ++b) {
        const std::string n = std::to_string(b);
        p.push_back(PB(internStr("bypassBand" + n), internStr("Band " + n + " bypass"), false));
    }
    return p;
}

class Crystalizer : public EffectBase {
public:
    Crystalizer()
        : EffectBase(EffectInfo{"crystalizer", "Crystalizer", "Misc",
                                "Multiband dynamic expansion based on the second derivative of each band.",
                                "native"},
                     makeCrystalParams()) {
        ixInput_ = indexOf("inputGain");
        ixOutput_ = indexOf("outputGain");
        ixAdaptive_ = indexOf("adaptiveIntensity");
        ixOversampling_ = indexOf("oversampling");
        ixQuality_ = indexOf("oversamplingQuality");
        ixFixed_ = indexOf("useFixedQuantum");
        ixTransition_ = indexOf("transitionBand");
        for (int b = 0; b < kCrystalBands; ++b) {
            const std::string n = std::to_string(b);
            ixIntensity_[b] = indexOf("intensityBand" + n);
            ixMute_[b] = indexOf("muteBand" + n);
            ixBypass_[b] = indexOf("bypassBand" + n);
        }
        // Geometric band edges (same formula as upstream).
        const float fmin = 20.0F, fmax = 20000.0F;
        const float r = fmax / fmin;
        for (int i = 0; i <= kCrystalBands; ++i) {
            const float t = static_cast<float>(i) / static_cast<float>(kCrystalBands);
            edges_[i] = fmin * std::pow(r, std::pow(t, kCrystalGamma));
        }
    }

    // Note: EffectBase::prepare() sets sr_/dirty_ and then calls reset().
    void reset() override { resetStream(); }

    void process(float* const* audio, int channels, int frames) noexcept override {
        if (takeDirty()) updateConfig();
        if (!configured_ || frames <= 0 || channels <= 0) return;
        const int ch = std::min(channels, 2);
        const int B = blockSize_;

        for (int i = 0; i < frames; ++i) {
            if (gainFrames_ > 0) {
                inGain_ += (targetIn_ - inGain_) / gainFrames_;
                outGain_ += (targetOut_ - outGain_) / gainFrames_;
                --gainFrames_;
            }
            if (oversampling_) {
                float even[2] = {0.0F, 0.0F};
                float odd[2] = {0.0F, 0.0F};
                for (int c = 0; c < ch; ++c) {
                    resampler_[c].upSample(audio[c][i] * inGain_, even[c], odd[c]);
                }

                // Even phase.
                for (int c = 0; c < ch; ++c) curIn_[c * B + fill_] = even[c];
                if (++fill_ % partition_ == 0) processBlock(ch);
                float y[2] = {0.0F, 0.0F};
                emitSample(ch, y);
                const float yEven[2] = {y[0], y[1]};

                // Odd phase.
                for (int c = 0; c < ch; ++c) curIn_[c * B + fill_] = odd[c];
                if (++fill_ % partition_ == 0) processBlock(ch);
                emitSample(ch, y);

                for (int c = 0; c < ch; ++c) {
                    audio[c][i] = resampler_[c].downSample(yEven[c], y[c]) * outGain_;
                }
            } else {
                float x[2] = {0.0F, 0.0F};
                for (int c = 0; c < ch; ++c) x[c] = audio[c][i] * inGain_;
                for (int c = 0; c < ch; ++c) curIn_[c * B + fill_] = x[c];
                if (++fill_ == B) processBlock(ch);
                float y[2] = {0.0F, 0.0F};
                emitSample(ch, y);
                for (int c = 0; c < ch; ++c) audio[c][i] = y[c] * outGain_;
            }
        }
    }

private:
    static constexpr int kChannels = 2;

    static int nextPow2(int v) {
        int p = 1;
        while (p < v) p <<= 1;
        return p;
    }

    // Center the derivative on the preceding sample. The first sample of
    // this block supplies the real right neighbour of the previous tail.
    // Keep raw history even for muted and bypassed bands.
    struct History {
        float older = 0, last = 0;
        void analyze(const float* x, float* d2, int n) noexcept {
            for (int i = 0; i < n; ++i) {
                d2[i] = x[i] - 2.0F * last + older;
                older = last;
                last = x[i];
            }
        }
    };

    static float computeKurtosis(const float* x, int n) noexcept {
        float sum = 0.0F;
        for (int i = 0; i < n; ++i) sum += x[i];
        const float mean = sum / static_cast<float>(n);
        float m2 = 0.0F, m4 = 0.0F;
        for (int i = 0; i < n; ++i) {
            const float d = x[i] - mean;
            const float d2 = d * d;
            m2 += d2;
            m4 += d2 * d2;
        }
        m2 /= static_cast<float>(n);
        m4 /= static_cast<float>(n);
        if (m2 <= 1.0e-6F) return 3.0F;
        return m4 / (m2 * m2);
    }

    static float computeCrest(const float* x, int n) noexcept {
        float sum = 0.0F;
        for (int i = 0; i < n; ++i) sum += x[i] * x[i];
        const float rms = std::sqrt(sum / static_cast<float>(n));
        if (rms <= 1.0e-6F) return 1.0F;
        float peak = 0.0F;
        for (int i = 0; i < n; ++i) peak = std::max(peak, std::fabs(x[i]));
        return peak / rms;
    }

    static float computeFlux(const float* x, float* previous, int n) noexcept {
        float sum = 0.0F;
        for (int i = 0; i < n; ++i) sum += std::fabs(x[i] - previous[i]);
        sum /= static_cast<float>(n);
        std::memcpy(previous, x, static_cast<std::size_t>(n) * sizeof(float));
        return sum > 1.0e-6F ? sum : 1.0F;
    }

    inline void smoothEnv(float& env, float value) const noexcept {
        const float alpha = value > env ? attackCoeff_ : releaseCoeff_;
        env = alpha * env + (1.0F - alpha) * value;
    }

    void updateGlobalStats(int c, const float* d2) noexcept {
        const int n = blockSize_;
        smoothEnv(globalCrest_[c], computeCrest(d2, n));
        smoothEnv(globalKurt_[c], computeKurtosis(d2, n));
        smoothEnv(globalFlux_[c], computeFlux(d2, &globalFluxPrev_[c * n], n));
    }

    float adaptiveIntensity(int c, int b, float base, const float* d2) noexcept {
        const int n = blockSize_;
        smoothEnv(envCrest_[c][b], computeCrest(d2, n));
        smoothEnv(envKurt_[c][b], computeKurtosis(d2, n));
        smoothEnv(envFlux_[c][b], computeFlux(d2, &bandFluxPrev_[(c * kCrystalBands + b) * n], n));
        const float ratio = (globalCrest_[c] / envCrest_[c][b]) *
                            (globalKurt_[c] / envKurt_[c][b]) *
                            (globalFlux_[c] / envFlux_[c][b]);
        return base * std::cbrt(ratio);
    }

    void enhanceBlock(int ch) noexcept {
        const int B = blockSize_;

        const int ramp = std::clamp(static_cast<int>(0.005 * sr_ * (oversampling_ ? 2 : 1)), 1, B);
        for (int c = 0; c < ch; ++c) {
            float* z = &zOut_[c * B];
            std::fill(z, z + B, 0.0F);
            globalHistory_[c].analyze(&curIn_[c * B], globalD2_.data(), B);
            if (adaptive_) updateGlobalStats(c, globalD2_.data());

            for (int b = 0; b < kCrystalBands; ++b) {
                const float* band = bands_.data() + (c * kCrystalBands + b) * B;
                auto& history = bandHistory_[c][b];
                const float tail = history.last;
                float* d2 = bandD2_.data();
                history.analyze(band, d2, B);
                const float dry = mute_[b] ? 0.0F : 1.0F;
                float wet = baseIntensity_[b];
                if (adaptive_) wet = adaptiveIntensity(c, b, wet, d2);
                if (mute_[b] || bypass_[b]) wet = 0.0F;

                // Smooth both control changes and adaptive gain across block boundaries.
                const float oldDry = firstBuffer_ ? dry : dryPrev_[c][b];
                const float oldWet = firstBuffer_ ? wet : wetPrev_[c][b];
                dryPrev_[c][b] = dry;
                wetPrev_[c][b] = wet;
                if (oldDry == 0 && dry == 0) continue;
                int m = 0;
                if (oldDry != dry || oldWet != wet) {
                    for (; m < ramp; ++m) {
                        const float t = static_cast<float>(m + 1) / ramp;
                        const float x = m ? band[m - 1] : tail;
                        z[m] += (oldDry + t * (dry - oldDry)) * x
                              - (oldWet + t * (wet - oldWet)) * d2[m];
                    }
                }
                for (; m < B; ++m)
                    z[m] += dry * (m ? band[m - 1] : tail) - wet * d2[m];
            }
        }
        firstBuffer_ = false;
    }

    void processBlock(int ch) noexcept {
        const int B = blockSize_;
        // Partition the FIR independently from the statistics window. A short
        // callback no longer pays for all 2048 samples at the block boundary.
        const int offset = fill_ - partition_;
        const float* curPtr[] = {curIn_.data() + offset, curIn_.data() + B + offset};
        const float* prevPtr[] = {prevIn_.data(), prevIn_.data() + partition_};
        conv_.process(ch, curPtr, prevPtr);
        for (int c = 0; c < ch; ++c) {
            std::copy_n(curPtr[c], partition_, prevIn_.data() + c * partition_);
            for (int b = 0; b < kCrystalBands; ++b)
                std::copy_n(conv_.band(c,b), partition_,
                            bands_.data() + (c * kCrystalBands + b) * B + offset);
        }
        if (fill_ < B) return;
        enhanceBlock(ch);
        for (int c = 0; c < ch; ++c) {
            for (int i = 0; i < B; ++i) {
                fifo_[c * fifoCap_ + ((fifoWrite_ + i) & fifoMask_)] = zOut_[c * B + i];
            }
        }
        fifoWrite_ = (fifoWrite_ + B) & fifoMask_;
        fifoCount_ += B;
        fill_ = 0;
    }

    inline void emitSample(int ch, float* y) noexcept {
        if (procIndex_ >= static_cast<std::uint64_t>(outputDelay_)) {
            if (fifoCount_ > 0) {
                for (int c = 0; c < ch; ++c) y[c] = fifo_[c * fifoCap_ + fifoRead_];
                fifoRead_ = (fifoRead_ + 1) & fifoMask_;
                --fifoCount_;
            } else {
                for (int c = 0; c < ch; ++c) y[c] = 0.0F;
            }
        } else {
            for (int c = 0; c < ch; ++c) y[c] = 0.0F;
        }
        ++procIndex_;
    }

    void resetStream() noexcept {
        fill_ = 0;
        gainFrames_ = 0;
        inGain_ = targetIn_;
        outGain_ = targetOut_;
        firstBuffer_ = true;
        procIndex_ = 0;
        fifoWrite_ = 0;
        fifoRead_ = 0;
        fifoCount_ = 0;
        if (!curIn_.empty()) {
            std::fill(curIn_.begin(), curIn_.end(), 0.0F);
            std::fill(prevIn_.begin(), prevIn_.end(), 0.0F);
            std::fill(zOut_.begin(), zOut_.end(), 0.0F);
            std::fill(fifo_.begin(), fifo_.end(), 0.0F);
            std::fill(globalD2_.begin(), globalD2_.end(), 0.0F);
            std::fill(bandD2_.begin(), bandD2_.end(), 0.0F);
            std::fill(globalFluxPrev_.begin(), globalFluxPrev_.end(), 0.0F);
            std::fill(bandFluxPrev_.begin(), bandFluxPrev_.end(), 0.0F);
        }
        conv_.reset();
        for (int c = 0; c < kChannels; ++c) {
            resampler_[c].reset();
            globalHistory_[c] = {};
            globalKurt_[c] = 1.0F;
            globalCrest_[c] = 1.0F;
            globalFlux_[c] = 1.0F;
            for (int b = 0; b < kCrystalBands; ++b) {
                bandHistory_[c][b] = {};
                envKurt_[c][b] = 3.0F;
                envCrest_[c][b] = 1.0F;
                envFlux_[c][b] = 1.0F;
            }
        }
    }

    void configure() {
        const double rate = sr_ > 1000.0 ? sr_ : 48000.0;
        const bool os = oversampling_;
        const double blockrate = os ? 2.0 * rate : rate;

        // Internal analysis block (independent of the host maxBlock so that
        // results are invariant to the host block size).
        blockSize_ = os ? (fixed_ ? 1024 : 2048) : 1024;
        kernelOrder_ = crystal::lowpassOrder(blockrate, static_cast<double>(transition_));
        kernelDelay_ = kernelOrder_ / 2;

        for (int c = 0; c < kChannels; ++c) resampler_[c].configure(rate, quality_);
        const int resamplerLatency = os ? resampler_[0].baseLatency() : 0;

        // Convolution result is produced at the end of each analysis block;
        // align its centre (kernelDelay) and then delay by one more block so
        // that the FIFO never underruns. With oversampling make the total
        // processing-rate delay even so that it maps to an integer base-rate
        // delay.
        outputDelay_ = blockSize_;
        if (os && (((kernelDelay_ + outputDelay_) & 1) != 0)) ++outputDelay_;
        baseLatency_ = os ? (resamplerLatency + (kernelDelay_ + outputDelay_) / 2)
                          : (kernelDelay_ + outputDelay_);

        // The derivative and dry path now carry one processing sample.
        // The first FIFO entry is already available at index B-1.
        --outputDelay_;
        std::array<std::vector<double>, kCrystalBands + 1> lp;
        for (int e = 1; e < kCrystalBands; ++e) {
            const double cutoff = std::min(static_cast<double>(edges_[e]), 0.49 * blockrate);
            lp[e] = crystal::makeLowpassKernel(blockrate, cutoff, kernelOrder_);
        }
        std::vector<std::vector<float>> kernels(kCrystalBands);
        const int len = kernelOrder_ + 1;
        const int center = kernelOrder_ / 2;
        for (int b = 0; b < kCrystalBands; ++b) {
            kernels[b].assign(static_cast<std::size_t>(len), 0.0F);
            if (b == 0) {
                for (int i = 0; i < len; ++i) kernels[b][i] = static_cast<float>(lp[1][i]);
            } else if (b == kCrystalBands - 1) {
                for (int i = 0; i < len; ++i) kernels[b][i] = static_cast<float>(-lp[kCrystalBands - 1][i]);
                kernels[b][center] += 1.0F;
            } else {
                for (int i = 0; i < len; ++i) {
                    kernels[b][i] = static_cast<float>(lp[b + 1][i] - lp[b][i]);
                }
            }
        }

        partition_ = os ? 512 : blockSize_;
        conv_.configure(kCrystalBands, kChannels, partition_, kernels);
        bands_.assign(kChannels * kCrystalBands * blockSize_, 0);

        curIn_.assign(static_cast<std::size_t>(kChannels * blockSize_), 0.0F);
        prevIn_.assign(static_cast<std::size_t>(kChannels * blockSize_), 0.0F);
        zOut_.assign(static_cast<std::size_t>(kChannels * blockSize_), 0.0F);
        globalD2_.assign(static_cast<std::size_t>(blockSize_), 0.0F);
        bandD2_.assign(static_cast<std::size_t>(blockSize_), 0.0F);
        globalFluxPrev_.assign(static_cast<std::size_t>(kChannels * blockSize_), 0.0F);
        bandFluxPrev_.assign(static_cast<std::size_t>(kChannels * kCrystalBands * blockSize_), 0.0F);
        fifoCap_ = nextPow2(outputDelay_ + blockSize_ + 8);
        fifoMask_ = fifoCap_ - 1;
        fifo_.assign(static_cast<std::size_t>(kChannels * fifoCap_), 0.0F);

        // Statistics advance once per processed block, including fixed 2x mode.
        const double blockTime = static_cast<double>(blockSize_) / blockrate;
        attackCoeff_ = static_cast<float>(std::exp(-blockTime / 0.4));
        releaseCoeff_ = static_cast<float>(std::exp(-blockTime / 3.0));

        resetStream();
        configured_ = true;
        cfgRate_ = rate;
        cfgOversampling_ = os;
        cfgFixed_ = fixed_;
        cfgQuality_ = quality_;
        cfgTransition_ = transition_;
    }

    void updateConfig() {
        const float in = dbToLin(value(ixInput_));
        const float out = dbToLin(value(ixOutput_));
        if (in != targetIn_ || out != targetOut_) {
            targetIn_ = in;
            targetOut_ = out;
            if (!procIndex_) {
                inGain_ = in;
                outGain_ = out;
                gainFrames_ = 0;
            } else {
                gainFrames_ = std::max(1, static_cast<int>(sr_ * 0.005));
            }
        }
        adaptive_ = valueBool(ixAdaptive_);
        oversampling_ = valueBool(ixOversampling_);
        quality_ = std::clamp(static_cast<int>(std::lround(value(ixQuality_))), 0, 10);
        fixed_ = valueBool(ixFixed_);
        transition_ = std::clamp(value(ixTransition_), 10.0F, 1000.0F);
        for (int b = 0; b < kCrystalBands; ++b) {
            baseIntensity_[b] = dbToLin(value(ixIntensity_[b]));
            mute_[b] = valueBool(ixMute_[b]);
            bypass_[b] = valueBool(ixBypass_[b]);
        }
        const double rate = sr_ > 1000.0 ? sr_ : 48000.0;
        const bool need = !configured_ || cfgRate_ != rate || cfgOversampling_ != oversampling_ ||
                          (oversampling_ && (cfgFixed_ != fixed_ || cfgQuality_ != quality_)) ||
                          cfgTransition_ != transition_;
        if (need) configure();
    }

    int ixInput_ = 0;
    int ixOutput_ = 0;
    int ixAdaptive_ = 0;
    int ixOversampling_ = 0;
    int ixQuality_ = 0;
    int ixFixed_ = 0;
    int ixTransition_ = 0;
    int ixIntensity_[kCrystalBands]{};
    int ixMute_[kCrystalBands]{};
    int ixBypass_[kCrystalBands]{};
    std::array<float, kCrystalBands + 1> edges_{};

    bool adaptive_ = true;
    bool oversampling_ = true;
    bool fixed_ = false;
    int quality_ = 5;
    float transition_ = 120.0F;
    int gainFrames_ = 0;
    float targetIn_ = 1.0F, targetOut_ = 1.0F;
    float inGain_ = 1.0F;
    float outGain_ = 1.0F;
    float baseIntensity_[kCrystalBands]{};
    bool mute_[kCrystalBands]{};
    bool bypass_[kCrystalBands]{};

    bool configured_ = false;
    double cfgRate_ = 0.0;
    bool cfgOversampling_ = false;
    bool cfgFixed_ = false;
    int cfgQuality_ = -1;
    float cfgTransition_ = -1.0F;

    int partition_ = 512;
    std::vector<float> bands_;
    int blockSize_ = 1024;
    int kernelOrder_ = 0;
    int kernelDelay_ = 0;
    int outputDelay_ = 0;
    int baseLatency_ = 0;
    float attackCoeff_ = 0.0F;
    float releaseCoeff_ = 0.0F;

    crystal::PartitionedConvolver conv_;
    crystal::HalfbandResampler resampler_[kChannels];
    std::vector<float> curIn_;
    std::vector<float> prevIn_;
    std::vector<float> zOut_;
    std::vector<float> globalD2_;
    std::vector<float> bandD2_;
    std::vector<float> globalFluxPrev_;
    std::vector<float> bandFluxPrev_;
    std::vector<float> fifo_;
    int fifoCap_ = 0;
    int fifoMask_ = 0;
    int fifoWrite_ = 0;
    int fifoRead_ = 0;
    int fifoCount_ = 0;
    std::uint64_t procIndex_ = 0;
    int fill_ = 0;
    bool firstBuffer_ = true;
    History globalHistory_[kChannels]{};
    History bandHistory_[kChannels][kCrystalBands]{};
    float dryPrev_[kChannels][kCrystalBands]{};
    float wetPrev_[kChannels][kCrystalBands]{};
    float envKurt_[kChannels][kCrystalBands]{};
    float envCrest_[kChannels][kCrystalBands]{};
    float envFlux_[kChannels][kCrystalBands]{};
    float globalKurt_[kChannels]{};
    float globalCrest_[kChannels]{};
    float globalFlux_[kChannels]{};
};

// ===========================================================================
// Crusher (Calf bitcrusher algorithm, clean-room reimplementation).
// ===========================================================================
const char* const kModeLabels[2] = {"Linear", "Logarithmic"};

class Crusher : public EffectBase {
public:
    Crusher()
        : EffectBase(EffectInfo{"crusher", "Crusher", "Misc",
                                "Bit-depth and sample-rate reduction (Calf bitcrusher algorithm).", "native"},
                     {PC("inputGain", "Input gain", -36, 36, 0, 0.01F, ParamKind::Float, "dB"),
                      PC("outputGain", "Output gain", -36, 36, 0, 0.01F, ParamKind::Float, "dB"),
                      PE("mode", "Mode", kModeLabels, 2, 0),
                      PC("bitReduction", "Bit reduction", 1, 16, 4, 0.01F, ParamKind::Float, "bit"),
                      PC("morph", "Mix", 0, 1, 0.5F, 0.001F, ParamKind::Float, ""),
                      PC("dc", "DC offset", -12.041F, 12.041F, 0, 0.001F, ParamKind::Float, "dB"),
                      PC("antiAliasing", "Anti-aliasing", 0, 1, 0.5F, 0.001F, ParamKind::Float, ""),
                      PInt("sampleReduction", "Sample reduction", 1, 250, 1),
                      PB("lfoActive", "LFO active", false),
                      PInt("lfoRange", "LFO range", 1, 250, 20),
                      PC("lfoRate", "LFO rate", 0.01F, 200, 0.3F, 0.01F, ParamKind::Float, "Hz")}) {
        ixMode_ = indexOf("mode");
        ixBitReduction_ = indexOf("bitReduction");
        ixMorph_ = indexOf("morph");
        ixDc_ = indexOf("dc");
        ixAntiAliasing_ = indexOf("antiAliasing");
        ixSampleReduction_ = indexOf("sampleReduction");
        ixLfoActive_ = indexOf("lfoActive");
        ixLfoRange_ = indexOf("lfoRange");
        ixLfoRate_ = indexOf("lfoRate");
    }

    void prepare(double sampleRate, int maxBlock, int channels) override {
        EffectBase::prepare(sampleRate, maxBlock, channels);
        reset();
    }

    void reset() override {
        for (auto& r : reducer_) r = Reducer{};
        lfoPhase_ = 0.0F;
        dirty_.store(true, std::memory_order_release);
    }

    void process(float* const* audio, int channels, int frames) noexcept override {
        if (takeDirty()) updateConfig();
        if (frames <= 0 || channels <= 0) return;
        const int ch = std::min(channels, 2);
        for (int i = 0; i < frames; ++i) {
            float amount = static_cast<float>(sampleReduction_);
            if (lfoActive_) {
                lfoPhase_ += lfoRate_ / static_cast<float>(sr_);
                if (lfoPhase_ >= 1.0F) lfoPhase_ -= 1.0F;
                amount += std::sin(2.0F * static_cast<float>(kPi) * lfoPhase_) * static_cast<float>(lfoRange_);
            }
            amount = std::clamp(amount, 1.0F, 250.0F);
            for (int c = 0; c < ch; ++c) {
                const float held = reducer_[c].process(audio[c][i], amount);
                audio[c][i] = quantize(held);
            }
        }
    }

private:
    struct Reducer {
        double samples = 0.0, target = 0.0, real = 0.0;
        float last = 0.0F;
        unsigned round = 1;
        float process(float value, float amount) noexcept {
            round = static_cast<unsigned>(std::lround(amount));
            if (round < 1) round = 1;
            ++samples;
            if (samples >= static_cast<double>(round)) {
                target += static_cast<double>(amount);
                real += static_cast<double>(round);
                if (target + static_cast<double>(amount) >= real + 1.0) {
                    last = value;
                    target = 0.0;
                    real = 0.0;
                }
                samples = 0.0;
            }
            return last;
        }
    };

    float quantize(float input) const noexcept {
        const float dc = dbToLin(dcDb_);
        input = input > 0.0F ? input * dc : input / dc;

        const float coefficient = std::pow(2.0F, bitReduction_) - 1.0F;
        const float scale = std::sqrt(coefficient / 2.0F);
        const float aa1 = (1.0F - antiAliasing_) / 2.0F;
        double rounded = 0.0;
        if (mode_ == 0) {
            const double y = static_cast<double>(input) * coefficient;
            const double k = std::round(y);
            if (antiAliasing_ == 0.0F || (k - aa1 <= y && y <= k + aa1)) {
                rounded = k / coefficient;
            } else if (y > k + aa1) {
                const double lo = k / coefficient;
                rounded = lo + ((k + 1.0) / coefficient - lo) * 0.5 *
                                    (std::sin(static_cast<double>(kPi) * (std::abs(y - k) - aa1) / antiAliasing_ -
                                              static_cast<double>(kPi) / 2.0) +
                                     1.0);
            } else {
                const double hi = k / coefficient;
                rounded = hi - (hi - (k - 1.0) / coefficient) * 0.5 *
                                    (std::sin(static_cast<double>(kPi) * (std::abs(y - k) - aa1) / antiAliasing_ -
                                              static_cast<double>(kPi) / 2.0) +
                                     1.0);
            }
        } else {
            const double y = input == 0.0F ? 0.0 : scale * std::log(std::abs(input)) + scale * scale;
            const double k = std::round(y);
            if (input == 0.0F) {
                rounded = 0.0;
            } else if (antiAliasing_ == 0.0F || (k - aa1 <= y && y <= k + aa1)) {
                rounded = std::copysign(std::exp(k / scale - scale), input);
            } else if (y > k + aa1) {
                const double v0 = std::exp(k / scale - scale);
                const double v1 = std::exp((k + 1.0) / scale - scale);
                rounded = std::copysign(
                    v0 + (v1 - v0) * 0.5 *
                             (std::sin(static_cast<double>(kPi) * (std::abs(y - k) - aa1) / antiAliasing_ -
                                       static_cast<double>(kPi) / 2.0) +
                              1.0),
                    input);
            } else {
                const double v0 = std::exp(k / scale - scale);
                const double v1 = std::exp((k - 1.0) / scale - scale);
                rounded = std::copysign(
                    v0 - (v0 - v1) * 0.5 *
                             (std::sin(static_cast<double>(kPi) * (std::abs(y - k) - aa1) / antiAliasing_ -
                                       static_cast<double>(kPi) / 2.0) +
                              1.0),
                    input);
            }
        }
        float wet = static_cast<float>(rounded);
        wet += (input - wet) * (1.0F - morph_);
        return wet > 0.0F ? wet / dc : wet * dc;
    }

    void updateConfig() {
        mode_ = valueInt(ixMode_);
        bitReduction_ = value(ixBitReduction_);
        morph_ = value(ixMorph_);
        dcDb_ = value(ixDc_);
        antiAliasing_ = value(ixAntiAliasing_);
        sampleReduction_ = valueInt(ixSampleReduction_);
        lfoActive_ = valueBool(ixLfoActive_);
        lfoRange_ = valueInt(ixLfoRange_);
        lfoRate_ = value(ixLfoRate_);
    }

    uint32_t ixMode_, ixBitReduction_, ixMorph_, ixDc_, ixAntiAliasing_, ixSampleReduction_, ixLfoActive_, ixLfoRange_,
        ixLfoRate_;
    int mode_ = 0, bitReduction_ = 4, sampleReduction_ = 1, lfoRange_ = 20;
    float morph_ = 0.5F, dcDb_ = 0.0F, antiAliasing_ = 0.5F, lfoRate_ = 0.3F, lfoPhase_ = 0.0F;
    bool lfoActive_ = false;
    Reducer reducer_[2];
};

}  // namespace

std::unique_ptr<Effect> makeCrystalizer() { return std::make_unique<Crystalizer>(); }
std::unique_ptr<Effect> makeCrusher() { return std::make_unique<Crusher>(); }

}  // namespace ee
