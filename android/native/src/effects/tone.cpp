// Tone effects: autogain, bass enhancer, bass loudness, exciter, loudness.
#include <algorithm>
#include <cmath>
#include <deque>
#include <vector>

#include "common.h"
#include "ee/dsp.h"
#include "ee/effect_base.h"
#include "effects/effects.h"

namespace ee {
namespace {

using namespace fx;

// ---------------------------------------------------------------------------
// EBU R128-style loudness measurement used by autogain and loudness.
// ---------------------------------------------------------------------------
class LoudnessMeter {
public:
    void prepare(double sampleRate, int maxHistorySeconds) {
        sr_ = sampleRate;
        for (int ch = 0; ch < 2; ++ch) {
            shelf_[ch] = designBiquad(FilterShape::HighShelf, sr_, 1681.97, 0.7071, 4.0);
            hp_[ch] = designBiquad(FilterShape::HighPass, sr_, 38.13, 0.5, 0.0);
            shelf_[ch].reset();
            hp_[ch].reset();
        }
        // Energy is updated once per 100 ms hop, not once per sample.
        momentCoeff_ = std::exp(-0.1F / 0.4F);
        shortCoeff_ = std::exp(-0.1F / 3.0F);
        hopSamples_ = std::max(1, static_cast<int>(0.1 * sr_));
        maxHistoryHops_ = std::max(1, maxHistorySeconds * 10);
        reset();
    }

    void reset() {
        for (int ch = 0; ch < 2; ++ch) {
            shelf_[ch].reset();
            hp_[ch].reset();
        }
        hopEnergy_ = 0.0F;
        hopFrames_ = 0;
        momentaryEnergy_ = shortEnergy_ = 0.0F;
        momentary_ = -120.0F;
        integrated_ = -120.0F;
        history_.clear();
    }

    void process(const float* const* audio, int channels, int frames) noexcept {
        if (frames <= 0 || channels <= 0) return;
        for (int i = 0; i < frames; ++i) {
            float e = 0.0F;
            for (int ch = 0; ch < 2; ++ch) {
                const float x = audio[std::min(ch, channels - 1)][i];
                float k = shelf_[ch].process(x);
                k = hp_[ch].process(k);
                e += k * k;
            }
            hopEnergy_ += 0.5F * e;
            if (++hopFrames_ >= hopSamples_) {
                const float mean = hopEnergy_ / static_cast<float>(hopFrames_);
                momentaryEnergy_ = momentCoeff_ * momentaryEnergy_ + (1.0F - momentCoeff_) * mean;
                shortEnergy_ = shortCoeff_ * shortEnergy_ + (1.0F - shortCoeff_) * mean;
                momentary_ = toLufs(momentaryEnergy_);
                if (momentary_ > -70.0F) {
                    history_.push_back(momentaryEnergy_);
                    while (static_cast<int>(history_.size()) > maxHistoryHops_) history_.pop_front();
                }
                hopEnergy_ = 0.0F;
                hopFrames_ = 0;
                integrated_ = computeIntegrated();
            }
        }
    }

    float shortTerm() const noexcept { return toLufs(shortEnergy_); }
    float momentary() const noexcept { return momentary_; }
    float integrated() const noexcept { return integrated_; }
    bool hasSignal() const noexcept { return !history_.empty(); }

private:
    static float toLufs(float e) noexcept { return e > 1.0e-12F ? -0.691F + 10.0F * std::log10(e) : -120.0F; }

    float computeIntegrated() const noexcept {
        if (history_.empty()) return -120.0F;
        double sum = 0.0;
        for (float e : history_) sum += e;
        const float meanAll = static_cast<float>(sum / static_cast<double>(history_.size()));
        const float rel = toLufs(meanAll) - 10.0F;
        double gated = 0.0;
        int n = 0;
        for (float e : history_) {
            if (toLufs(e) > rel) {
                gated += e;
                ++n;
            }
        }
        return n > 0 ? toLufs(static_cast<float>(gated / n)) : -120.0F;
    }

    double sr_ = 48000.0;
    Biquad shelf_[2], hp_[2];
    float momentCoeff_ = 0.0F, shortCoeff_ = 0.0F, shortEnergy_ = 0.0F;
    int hopSamples_ = 4800;
    int maxHistoryHops_ = 150;
    float hopEnergy_ = 0.0F, momentaryEnergy_ = 0.0F, momentary_ = -120.0F, integrated_ = -120.0F;
    int hopFrames_ = 0;
    std::deque<float> history_;
};

static const char* const kAutoGainRefLabels[] = {"Momentary", "Shortterm", "Integrated",
    "Geometric Mean (MSI)", "Geometric Mean (MS)", "Geometric Mean (MI)", "Geometric Mean (SI)"};
static const char* const kLoudnessModeLabels[] = {"FFT", "IIR"};
static const char* const kLoudnessFftLabels[] = {"256", "512", "1024", "2048", "4096", "8192", "16384"};
static const char* const kLoudnessStdLabels[] = {"Flat", "ISO226-2003", "Fletcher-Munson", "Robinson-Dadson", "ISO226-2023"};
static const char* const kLoudnessIirLabels[] = {"Fastest", "Low", "Normal", "High", "Best"};

// ---------------------------------------------------------------------------
// Autogain: keeps the output loudness at a target LUFS value.
// ---------------------------------------------------------------------------
class Autogain : public EffectBase {
public:
    Autogain()
        : EffectBase(EffectInfo{"autogain", "Autogain", "Analysis",
                                "Automatically adjusts gain to reach a target output loudness (LUFS).", "native"},
                     {PC("inputGain", "Input gain", -36, 36, 0, 0.01F, ParamKind::Float, "dB"),
                      PC("outputGain", "Output gain", -36, 36, 0, 0.01F, ParamKind::Float, "dB"),
                      PC("target", "Target loudness", -100, 0, -23, 0.01F, ParamKind::Float, "LUFS"),
                      PE("reference", "Reference", kAutoGainRefLabels, 7, 3),
                      PC("maximumHistory", "Maximum history", 6, 3600, 15, 1, ParamKind::Int, "s"),
                      PC("minimumHistory", "Minimum history", 0, 3600, 0, 1, ParamKind::Int, "s"),
                      PB("enableMaximumGain", "Enable maximum gain", false),
                      PC("maximumGain", "Maximum gain", -36, 36, 0, 0.01F, ParamKind::Float, "dB"),
                      PC("resetAfterSilence", "Reset after silence", 0, 3600, 0, 1, ParamKind::Int, "s"),
                      PC("silenceThreshold", "Silence threshold", -100, 0, -70, 0.01F, ParamKind::Float, "dB"),
                      PB("forceSilence", "Force silence", false)}) {
        ixTarget_ = indexOf("target");
        ixReference_ = indexOf("reference");
        ixMaxHist_ = indexOf("maximumHistory");
        ixMinHist_ = indexOf("minimumHistory");
        ixEnableMaxGain_ = indexOf("enableMaximumGain");
        ixMaxGain_ = indexOf("maximumGain");
        ixResetSilence_ = indexOf("resetAfterSilence");
        ixSilenceThr_ = indexOf("silenceThreshold");
        ixForceSilence_ = indexOf("forceSilence");
    }

    void prepare(double sampleRate, int maxBlock, int channels) override {
        EffectBase::prepare(sampleRate, maxBlock, channels);
        meter_.prepare(sr_, 3600);
        meter_.reset();
        gainLin_ = 1.0F;
        gainDb_ = 0.0F;
        activeSamples_ = 0;
        silenceFrames_ = 0;
    }

    void reset() override {
        meter_.reset();
        gainLin_ = 1.0F;
        gainDb_ = 0.0F;
        activeSamples_ = 0;
        silenceFrames_ = 0;
        dirty_.store(true, std::memory_order_release);
    }

    void process(float* const* audio, int channels, int frames) noexcept override {
        if (takeDirty()) {
            const int hist = static_cast<int>(std::lround(value(ixMaxHist_)));
            if (hist != preparedHistory_) {
                preparedHistory_ = hist;
                meter_.prepare(sr_, std::max(1, hist));
            }
            target_ = value(ixTarget_);
            reference_ = valueInt(ixReference_);
            minSamples_ = static_cast<int64_t>(sr_ * value(ixMinHist_));
            enableMaxGain_ = valueBool(ixEnableMaxGain_);
            maxGainDb_ = value(ixMaxGain_);
            resetSilenceSamples_ = static_cast<int64_t>(value(ixResetSilence_) * sr_);
            silenceThrLin_ = dbToLin(value(ixSilenceThr_));
            forceSilence_ = valueBool(ixForceSilence_);
        }
        if (frames <= 0 || channels <= 0) return;

        // Update on a fixed time grid so host buffer size cannot change gain.
        const int tick = std::max(1, static_cast<int>(sr_ / 100));
        const float in = dbToLin(value(indexIn_)), out = dbToLin(value(indexOut_));
        for (int i = 0; i < frames; ++i) {
            float x[2] = {audio[0][i] * in, audio[std::min(1, channels - 1)][i] * in};
            const float* ptr[] = {x, x + 1};
            const bool quiet = forceSilence_ || std::max(std::fabs(x[0]), std::fabs(x[1])) < silenceThrLin_;
            for (int c = 0; c < std::min(2, channels); ++c)
                audio[c][i] = x[c] * gainLin_ * out;
            silenceFrames_ = quiet ? silenceFrames_ + 1 : 0;
            if (resetSilenceSamples_ > 0 && silenceFrames_ == resetSilenceSamples_) {
                meter_.reset();
                activeSamples_ = 0;
                gainDb_ = 0;
                gainLin_ = 1;
            }
            if (forceSilence_ || (quiet && !activeSamples_)) continue;
            meter_.process(ptr, 2, 1);
            ++activeSamples_;
            if (activeSamples_ % tick || silenceFrames_ >= tick || activeSamples_ < minSamples_ ||
                !meter_.hasSignal()) continue;
            const float m = meter_.momentary(), st = meter_.shortTerm(), it = meter_.integrated();
            const float refs[] = {m, st, it, (m + st + it) / 3, (m + st) / 2, (m + it) / 2, (st + it) / 2};
            const float measured = refs[reference_];
            if (measured < -100) continue;
            // Measure pre-gain audio to avoid feeding the correction back into the detector.
            float target = target_ - measured;
            if (enableMaxGain_) target = std::min(target, maxGainDb_);
            const float step = 3.0F * tick / static_cast<float>(sr_);
            gainDb_ = std::clamp(target, gainDb_ - step, gainDb_ + step);
            gainLin_ = dbToLin(gainDb_);
        }
    }

private:
    const uint32_t indexIn_ = indexOf("inputGain"), indexOut_ = indexOf("outputGain");
    int reference_ = 3;
    int64_t activeSamples_ = 0, minSamples_ = 0;
    uint32_t ixTarget_, ixReference_, ixMaxHist_, ixMinHist_, ixEnableMaxGain_, ixMaxGain_, ixResetSilence_,
        ixSilenceThr_, ixForceSilence_;
    LoudnessMeter meter_;
    float gainLin_ = 1.0F, gainDb_ = 0.0F;
    float target_ = -23.0F, ref_ = 3.0F, maxGainDb_ = 0.0F, silenceThrLin_ = 1.0e-6F;
    int preparedHistory_ = -1;
    int64_t resetSilenceSamples_ = 0;
    int64_t silenceFrames_ = 0;
    bool enableMaxGain_ = false, forceSilence_ = false;
};

// ---------------------------------------------------------------------------
// Bass enhancer and exciter share a harmonic generator.
// ---------------------------------------------------------------------------
class HarmonicGenerator : public EffectBase {
public:
    HarmonicGenerator(bool bass)
        : EffectBase(bass ? EffectInfo{"bass_enhancer", "Bass enhancer", "Enhancement",
                                       "Enhances bass frequencies by generating harmonics.", "native"}
                          : EffectInfo{"exciter", "Exciter", "Enhancement",
                                       "Adds harmonics to high frequencies to improve clarity.", "native"},
                     buildParams(bass)),
          bass_(bass) {
        ixAmount_ = indexOf("amount");
        ixHarmonics_ = indexOf("harmonics");
        ixScope_ = indexOf("scope");
        ixFloor_ = bass_ ? indexOf("floor") : 0;
        ixCeil_ = bass_ ? 0 : indexOf("ceil");
        ixBlend_ = indexOf("blend");
        ixFloorActive_ = bass_ ? indexOf("floorActive") : 0;
        ixCeilActive_ = bass_ ? 0 : indexOf("ceilActive");
        ixListen_ = indexOf("listen");
    }

    void prepare(double sampleRate, int maxBlock, int channels) override {
        EffectBase::prepare(sampleRate, maxBlock, channels);
        for (int ch = 0; ch < 2; ++ch) {
            lp_[ch].setLowPass(sr_, bass_ ? 100.0F : 7500.0F);
            hp_[ch].setHighPass(sr_, bass_ ? 20.0F : 2000.0F);
            lp2_[ch].setLowPass(sr_, 20000.0F);
            hp2_[ch].setHighPass(sr_, 10.0F);
            lp_[ch].reset(); hp_[ch].reset(); lp2_[ch].reset(); hp2_[ch].reset();
        }
    }

    void reset() override {
        for (int ch = 0; ch < 2; ++ch) {
            lp_[ch].reset(); hp_[ch].reset(); lp2_[ch].reset(); hp2_[ch].reset();
        }
        dirty_.store(true, std::memory_order_release);
    }

    void process(float* const* audio, int channels, int frames) noexcept override {
        if (takeDirty()) updateConfig();
        if (frames <= 0 || channels <= 0) return;
        for (int ch = 0; ch < channels; ++ch) {
            const int c = std::min(ch, 1);
            float* x = audio[ch];
            for (int i = 0; i < frames; ++i) {
                float band;
                if (bass_) {
                    band = lp_[c].lowPass(x[i]);
                } else {
                    // high-pass by subtracting the low-passed part
                    const float low = lp_[c].lowPass(x[i]);
                    band = x[i] - low;
                }
                band = hp_[c].highPass(band);
                float shaped = std::tanh(band * drive_);
                if (bass_ && floorActive_) shaped = hp2_[c].highPass(shaped);
                if (!bass_ && ceilActive_) shaped = lp2_[c].lowPass(shaped);
                if (bass_ && floorActive_) shaped = lp2_[c].lowPass(shaped);
                if (bass_ && floorActive_) shaped = hp2_[c].highPass(shaped);
                if (listen_) {
                    x[i] = shaped * amp_;
                } else {
                    x[i] = x[i] + shaped * amp_ * blendGain_;
                }
            }
        }
    }

private:
    static std::vector<ParamDesc> buildParams(bool bass) {
        std::vector<ParamDesc> v = {
            PC("inputGain", "Input gain", -36, 36, 0, 0.01F, ParamKind::Float, "dB"),
            PC("outputGain", "Output gain", -36, 36, 0, 0.01F, ParamKind::Float, "dB"),
            PC("amount", "Amount", -100, 36, 0, 0.01F, ParamKind::Float, "dB"),
            PC("harmonics", "Harmonics", 0.1F, 10, 8.5F),
        };
        if (bass) {
            v.push_back(PC("scope", "Scope", 10, 250, 100, 0.01F, ParamKind::Float, "Hz"));
            v.push_back(PC("floor", "Floor", 10, 120, 20, 0.01F, ParamKind::Float, "Hz"));
            v.push_back(PC("blend", "Blend", -10, 10, 0));
            v.push_back(PB("floorActive", "Floor active", false));
        } else {
            v.push_back(PC("scope", "Scope", 2000, 12000, 7500, 0.01F, ParamKind::Float, "Hz"));
            v.push_back(PC("ceil", "Ceiling", 10000, 20000, 16000, 0.01F, ParamKind::Float, "Hz"));
            v.push_back(PC("blend", "Blend", -10, 10, 0));
            v.push_back(PB("ceilActive", "Ceiling active", false));
        }
        v.push_back(PB("listen", "Listen", false));
        return v;
    }

    void updateConfig() {
        amp_ = dbToLin(value(ixAmount_));
        drive_ = 1.0F + value(ixHarmonics_);
        floorActive_ = valueBool(ixFloorActive_);
        ceilActive_ = valueBool(ixCeilActive_);
        listen_ = valueBool(ixListen_);
        blendGain_ = 1.0F + value(ixBlend_) * 0.1F;
        const float scope = value(ixScope_);
        for (int ch = 0; ch < 2; ++ch) {
            if (bass_) {
                lp_[ch].setLowPass(sr_, scope);
                hp_[ch].setHighPass(sr_, value(ixFloor_));
                hp_[ch].reset();
                lp_[ch].reset();
            } else {
                lp_[ch].setLowPass(sr_, scope);
                lp2_[ch].setLowPass(sr_, value(ixCeil_));
                lp2_[ch].reset();
                lp_[ch].reset();
            }
        }
    }

    bool bass_;
    uint32_t ixAmount_, ixHarmonics_, ixScope_, ixFloor_, ixCeil_, ixBlend_, ixFloorActive_, ixCeilActive_, ixListen_;
    OnePole lp_[2], hp_[2], lp2_[2], hp2_[2];
    float amp_ = 1.0F, drive_ = 9.5F, blendGain_ = 1.0F;
    bool floorActive_ = false, ceilActive_ = false, listen_ = false;
};

// ---------------------------------------------------------------------------
// Bass loudness (MDA-style low-frequency loudness).
// ---------------------------------------------------------------------------
class BassLoudness : public EffectBase {
public:
    BassLoudness()
        : EffectBase(EffectInfo{"bass_loudness", "Bass loudness", "Enhancement",
                                "Increases perceived bass loudness with a low-band compressor.", "native"},
                     {PC("inputGain", "Input gain", -36, 36, 0, 0.01F, ParamKind::Float, "dB"),
                      PC("outputGain", "Output gain", -36, 36, 0, 0.01F, ParamKind::Float, "dB"),
                      PC("loudness", "Loudness", -100, 0, -3.1F, 0.01F, ParamKind::Float, "dB"),
                      PC("output", "Output", -100, 0, -6, 0.01F, ParamKind::Float, "dB"),
                      PC("link", "Link", -100, 0, -9.1F, 0.01F, ParamKind::Float, "dB")}) {
        ixLoudness_ = indexOf("loudness");
        ixOutput_ = indexOf("output");
        ixLink_ = indexOf("link");
    }

    void prepare(double sampleRate, int maxBlock, int channels) override {
        EffectBase::prepare(sampleRate, maxBlock, channels);
        for (int ch = 0; ch < 2; ++ch) {
            lp_[ch].setLowPass(sr_, 150.0F);
            hp_[ch].setHighPass(sr_, 150.0F);
            lp_[ch].reset(); hp_[ch].reset();
            env_[ch] = 0.0F;
            gain_[ch] = 1.0F;
        }
    }

    void reset() override {
        for (int ch = 0; ch < 2; ++ch) {
            lp_[ch].reset(); hp_[ch].reset();
            env_[ch] = 0.0F;
            gain_[ch] = 1.0F;
        }
        dirty_.store(true, std::memory_order_release);
    }

    void process(float* const* audio, int channels, int frames) noexcept override {
        if (takeDirty()) {
            loudnessLin_ = dbToLin(value(ixLoudness_));
            outLin_ = dbToLin(value(ixOutput_));
            linkFrac_ = std::clamp(1.0F + value(ixLink_) / 20.0F, 0.0F, 1.0F);
        }
        if (frames <= 0 || channels <= 0) return;
        const float attack = std::exp(-1.0F / static_cast<float>(0.02 * sr_));
        const float release = std::exp(-1.0F / static_cast<float>(0.3 * sr_));
        for (int i = 0; i < frames; ++i) {
            for (int ch = 0; ch < channels; ++ch) {
                const int c = std::min(ch, 1);
                const float x = audio[ch][i];
                const float low = lp_[c].lowPass(x);
                const float high = x - low;
                float a = std::fabs(low);
                env_[c] = a > env_[c] ? a + attack * (env_[c] - a) : a + release * (env_[c] - a);
                float target = 1.0F;
                if (env_[c] > loudnessLin_) target = loudnessLin_ / env_[c];
                gain_[c] = target < gain_[c] ? target + attack * (gain_[c] - target)
                                             : target + release * (gain_[c] - target);
                const float lowGain = gain_[c];
                const float highGain = 1.0F - (1.0F - gain_[c]) * linkFrac_;
                audio[ch][i] = (low * lowGain + high * highGain) * outLin_;
            }
        }
    }

private:
    uint32_t ixLoudness_, ixOutput_, ixLink_;
    OnePole lp_[2], hp_[2];
    float env_[2] = {0, 0};
    float gain_[2] = {1, 1};
    float loudnessLin_ = 0.7F, outLin_ = 0.5F, linkFrac_ = 0.5F;
};

// ---------------------------------------------------------------------------
// Loudness: static volume with approximate bass compensation.
// ---------------------------------------------------------------------------
class Loudness : public EffectBase {
public:
    Loudness()
        : EffectBase(EffectInfo{"loudness", "Loudness", "Analysis",
                                "Volume control with approximate bass compensation at low levels.", "native"},
                     {PC("inputGain", "Input gain", -36, 36, 0, 0.01F, ParamKind::Float, "dB"),
                      PC("outputGain", "Output gain", -36, 36, 0, 0.01F, ParamKind::Float, "dB"),
                      PE("mode", "Mode", kLoudnessModeLabels, 2, 0),
                      PE("fft", "FFT size", kLoudnessFftLabels, 7, 4),
                      PE("std", "Standard", kLoudnessStdLabels, 5, 4),
                      PC("volume", "Volume", -83, 7, 0, 0.01F, ParamKind::Float, "dB"),
                      PB("compensate", "Compensate", false),
                      PB("clipping", "Clipping", false),
                      PC("clippingRange", "Clipping range", 0, 24, 6, 0.01F, ParamKind::Float, "dB"),
                      PE("iirApproximation", "IIR approximation", kLoudnessIirLabels, 5, 2)}) {
        ixVolume_ = indexOf("volume");
        ixCompensate_ = indexOf("compensate");
        ixClipping_ = indexOf("clipping");
        ixClipRange_ = indexOf("clippingRange");
    }

    void reset() override {
        for (auto& f : shelves_) f.reset();
        dirty_.store(true, std::memory_order_release);
    }

    void process(float* const* audio, int channels, int frames) noexcept override {
        if (takeDirty()) {
            const float volume = value(ixVolume_);
            // Approximate low-frequency contour. At reference level and
            // for Flat the response is unity before the volume control.
            const float bass = valueInt(ixStd_) == 0 ? 0.0F : std::clamp(-volume * 0.3F, 0.0F, 12.0F);
            shelves_[0] = shelves_[1] = designBiquad(FilterShape::LowShelf, sr_, 160, 0.7071, bass);
            gain_ = dbToLin(value(ixIn_) + value(ixOut_) + volume -
                            (valueBool(ixCompensate_) ? bass : 0));
            clipping_ = valueBool(ixClipping_);
            clipLin_ = dbToLin(-value(ixClipRange_));
        }
        for (int ch = 0; ch < std::min(2, channels); ++ch) {
            for (int i = 0; i < frames; ++i) {
                const float y = shelves_[ch].process(audio[ch][i]) * gain_;
                audio[ch][i] = clipping_ ? std::clamp(y, -clipLin_, clipLin_) : y;
            }
        }
    }

private:
    const uint32_t ixIn_ = indexOf("inputGain"), ixOut_ = indexOf("outputGain"), ixStd_ = indexOf("std");
    uint32_t ixVolume_, ixCompensate_, ixClipping_, ixClipRange_;
    Biquad shelves_[2];
    float gain_ = 1, clipLin_ = 1;
    bool clipping_ = false;
};

}  // namespace

std::unique_ptr<Effect> makeAutogain() { return std::make_unique<Autogain>(); }
std::unique_ptr<Effect> makeBassEnhancer() { return std::make_unique<HarmonicGenerator>(true); }
std::unique_ptr<Effect> makeBassLoudness() { return std::make_unique<BassLoudness>(); }
std::unique_ptr<Effect> makeExciter() { return std::make_unique<HarmonicGenerator>(false); }
std::unique_ptr<Effect> makeLoudness() { return std::make_unique<Loudness>(); }

}  // namespace ee
