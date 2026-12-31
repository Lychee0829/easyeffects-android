// EasyEffects Android - pitch effects: pitch shift, autotune and harmonizer.
#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <vector>

#include "common.h"
#include "ee/dsp.h"
#include "ee/effect_base.h"
#include "effects/effects.h"

namespace ee {
namespace {

using namespace fx;

// Time-domain granular pitch shifter (Hann-windowed, 50% overlap).
class GranularShifter {
public:
    void prepare(double sr) {
        sr_ = sr;
        ring_.assign(kRing, 0.0F);
        setGrainMs(20.0F);
        reset();
    }

    void setGrainMs(float ms) {
        grainMs_ = std::clamp(ms, 4.0F, 40.0F);
        const int len = std::max(64, static_cast<int>(sr_ * grainMs_ * 0.001F));
        if (len != grainLen_) {
            grainLen_ = len;
            age_[0] = 0;
            age_[1] = grainLen_ / 2;
            started_ = false;
        }
    }

    void setRatio(float ratio) {
        if (ratio < 0.125F) ratio = 0.125F;
        if (ratio > 8.0F) ratio = 8.0F;
        ratio_ = ratio;
    }

    void reset() {
        std::fill(ring_.begin(), ring_.end(), 0.0F);
        writePos_ = 0;
        age_[0] = 0;
        age_[1] = grainLen_ / 2;
        started_ = false;
        read_[0] = read_[1] = 0.0F;
        for (auto& c : ratioSmooth_) c = 1.0F;
    }

    float process(float x) noexcept {
        ring_[static_cast<size_t>(writePos_) & kMask] = x;
        const float currentWrite = static_cast<float>(writePos_ + 1);
        float out = 0.0F;
        for (int g = 0; g < 2; ++g) {
            if (age_[g] == 0) {
                read_[g] = currentWrite - static_cast<float>(grainLen_) * ratio_;
            }
            const float w = 0.5F - 0.5F * std::cos(2.0F * static_cast<float>(kPi) *
                                                    (static_cast<float>(age_[g]) + 0.5F) /
                                                    static_cast<float>(grainLen_));
            const float s = interpolate(read_[g]);
            out += w * s;
            read_[g] += ratio_;
            if (++age_[g] >= grainLen_) age_[g] = 0;
        }
        ++writePos_;
        return out;
    }

private:
    static constexpr int kRing = 65536;
    static constexpr int kMask = kRing - 1;

    float interpolate(float pos) const noexcept {
        if (pos < 0.0F) return 0.0F;
        const int i0 = static_cast<int>(pos);
        const float frac = pos - static_cast<float>(i0);
        const float a = ring_[static_cast<size_t>(i0) & kMask];
        const float b = ring_[static_cast<size_t>(i0 + 1) & kMask];
        return a + frac * (b - a);
    }

    double sr_ = 48000.0;
    float grainMs_ = 20.0F;
    int grainLen_ = 960;
    std::vector<float> ring_;
    int writePos_ = 0;
    int age_[2] = {0, 480};
    float read_[2] = {0.0F, 0.0F};
    float ratio_ = 1.0F;
    float ratioSmooth_[2] = {1.0F, 1.0F};
    bool started_ = false;
};

// ---------------------------------------------------------------------------
// Pitch shift.
// ---------------------------------------------------------------------------
class PitchShift : public EffectBase {
public:
    PitchShift()
        : EffectBase(EffectInfo{"pitch_shift", "Pitch shift", "Pitch and Harmonizer",
                                "Pitch shifting via granular resampling (SoundTouch-compatible controls).", "native"},
                     {PC("inputGain", "Input gain", -36, 36, 0, 0.01F, ParamKind::Float, "dB"),
                      PC("outputGain", "Output gain", -36, 36, 0, 0.01F, ParamKind::Float, "dB"),
                      PC("dry", "Dry", -100, 20, -100, 0.01F, ParamKind::Float, "dB"),
                      PC("wet", "Wet", -100, 20, 0, 0.01F, ParamKind::Float, "dB"),
                      PC("cents", "Cents", -100, 100, 0, 1, ParamKind::Float, "cents"),
                      PC("semitones", "Semitones", -12, 12, 0, 1, ParamKind::Int, "st"),
                      PC("octaves", "Octaves", -3, 3, 0, 1, ParamKind::Int, "oct"),
                      PB("quickSeek", "Quick seek", false),
                      PB("antiAlias", "Anti-alias", false),
                      PInt("sequenceLength", "Sequence length", 0, 100, 40),
                      PInt("seekWindow", "Seek window", 0, 100, 15),
                      PInt("overlapLength", "Overlap length", 0, 100, 8),
                      PC("tempoDifference", "Tempo difference", -50, 100, 0, 1, ParamKind::Float, "%"),
                      PC("rateDifference", "Rate difference", -50, 100, 0, 1, ParamKind::Float, "%")}) {
        ixDry_ = indexOf("dry");
        ixWet_ = indexOf("wet");
        ixCents_ = indexOf("cents");
        ixSemis_ = indexOf("semitones");
        ixOctaves_ = indexOf("octaves");
        ixAntiAlias_ = indexOf("antiAlias");
        ixOverlap_ = indexOf("overlapLength");
        ixTempo_ = indexOf("tempoDifference");
        ixRate_ = indexOf("rateDifference");
    }

    void prepare(double sampleRate, int maxBlock, int channels) override {
        EffectBase::prepare(sampleRate, maxBlock, channels);
        shifter_[0].prepare(sampleRate);
        shifter_[1].prepare(sampleRate);
        reset();
    }

    void reset() override {
        shifter_[0].reset();
        shifter_[1].reset();
        dirty_.store(true, std::memory_order_release);
    }

    void process(float* const* audio, int channels, int frames) noexcept override {
        if (takeDirty()) updateConfig();
        if (frames <= 0 || channels <= 0) return;
        const float dryLin = dbToLin(dry_);
        const float wetLin = dbToLin(wet_);
        for (int i = 0; i < frames; ++i) {
            const float l = audio[0][i];
            const float r = channels > 1 ? audio[1][i] : l;
            const float sl = shifter_[0].process(l);
            const float sr = shifter_[1].process(r);
            if (antiAlias_) {
                // Post-shift low-pass for upward shifts.
                aa_[0] = aaBq_[0].process(sl);
                aa_[1] = aaBq_[1].process(sr);
            } else {
                aa_[0] = sl;
                aa_[1] = sr;
            }
            audio[0][i] = l * dryLin + aa_[0] * wetLin;
            if (channels > 1) audio[1][i] = r * dryLin + aa_[1] * wetLin;
        }
    }

private:
    void updateConfig() {
        dry_ = value(ixDry_);
        wet_ = value(ixWet_);
        antiAlias_ = valueBool(ixAntiAlias_);
        const float semis = value(ixSemis_) + 12.0F * value(ixOctaves_);
        const float cents = value(ixCents_) + 100.0F * value(ixRate_);
        float ratio = std::pow(2.0F, (semis + cents / 100.0F) / 12.0F);
        // SoundTouch tempo/rate differences are approximated as additional shift.
        ratio *= 1.0F + value(ixTempo_) / 100.0F;
        shifter_[0].setRatio(ratio);
        shifter_[1].setRatio(ratio);
        const float grainMs = 4.0F + value(ixOverlap_) * 0.3F;
        shifter_[0].setGrainMs(grainMs);
        shifter_[1].setGrainMs(grainMs);
        if (antiAlias_) {
            const float cutoff = std::min(0.45F * static_cast<float>(sr_), 0.45F * static_cast<float>(sr_) / ratio);
            aaBq_[0] = designBiquad(FilterShape::LowPass, sr_, cutoff, 0.7071, 0.0);
            aaBq_[1] = aaBq_[0];
        }
    }

    uint32_t ixDry_, ixWet_, ixCents_, ixSemis_, ixOctaves_, ixAntiAlias_, ixOverlap_, ixTempo_, ixRate_;
    GranularShifter shifter_[2];
    float dry_ = -100, wet_ = 0;
    float aa_[2] = {0, 0};
    Biquad aaBq_[2];
    bool antiAlias_ = false;
};

// ---------------------------------------------------------------------------
// Autotune.
// ---------------------------------------------------------------------------
static const char* const kAutoTuneModeLabels[] = {"Auto", "Manual"};

class Autotune : public EffectBase {
public:
    static constexpr int kFrame = 2048;

    Autotune()
        : EffectBase(EffectInfo{"autotune", "Autotune", "Pitch and Harmonizer",
                                "Pitch correction to a musical scale.", "native"},
                     {PC("inputGain", "Input gain", -36, 36, 0, 0.01F, ParamKind::Float, "dB"),
                      PC("outputGain", "Output gain", -36, 36, 0, 0.01F, ParamKind::Float, "dB"),
                      PE("mode", "Mode", kAutoTuneModeLabels, 2, 0),
                      PInt("channelFilter", "Channel filter", 0, 16, 0),
                      PC("tuning", "Tuning", 400, 480, 440, 0.1F, ParamKind::Float, "Hz"),
                      PC("bias", "Bias", 0, 1, 0.5F),
                      PC("filter", "Filter", 0.02F, 0.5F, 0.1F),
                      PC("correction", "Correction", 0, 1, 1.0F),
                      PC("offset", "Offset", -2, 2, 0, 0.01F, ParamKind::Float, "st"),
                      PInt("bendRange", "Bend range", 0, 7, 2),
                      PB("fastMode", "Fast mode", false),
                      PB("noteC", "Note C", true), PB("noteCSharp", "Note C#", true),
                      PB("noteD", "Note D", true), PB("noteDSharp", "Note D#", true),
                      PB("noteE", "Note E", true), PB("noteF", "Note F", true),
                      PB("noteFSharp", "Note F#", true), PB("noteG", "Note G", true),
                      PB("noteGSharp", "Note G#", true), PB("noteA", "Note A", true),
                      PB("noteASharp", "Note A#", true), PB("noteB", "Note B", true)}) {
        ixMode_ = indexOf("mode");
        ixTuning_ = indexOf("tuning");
        ixBias_ = indexOf("bias");
        ixFilter_ = indexOf("filter");
        ixCorrection_ = indexOf("correction");
        ixOffset_ = indexOf("offset");
        ixBendRange_ = indexOf("bendRange");
        ixFast_ = indexOf("fastMode");
        static constexpr const char* kNotes[12] = {"noteC", "noteCSharp", "noteD", "noteDSharp",
                                                   "noteE", "noteF", "noteFSharp", "noteG",
                                                   "noteGSharp", "noteA", "noteASharp", "noteB"};
        for (int i = 0; i < 12; ++i) noteIx_[i] = indexOf(kNotes[i]);
    }

    void prepare(double sampleRate, int maxBlock, int channels) override {
        EffectBase::prepare(sampleRate, maxBlock, channels);
        shifter_[0].prepare(sampleRate);
        shifter_[1].prepare(sampleRate);
        shifter_[0].setGrainMs(18.0F);
        shifter_[1].setGrainMs(18.0F);
        frame_.assign(static_cast<size_t>(kFrame), 0.0F);
        reset();
    }

    void reset() override {
        shifter_[0].reset();
        shifter_[1].reset();
        std::fill(frame_.begin(), frame_.end(), 0.0F);
        framePos_ = 0;
        hopCounter_ = 0;
        curRatio_ = 1.0F;
        targetRatio_ = 1.0F;
        dirty_.store(true, std::memory_order_release);
    }

    void process(float* const* audio, int channels, int frames) noexcept override {
        if (takeDirty()) updateConfig();
        if (frames <= 0 || channels <= 0) return;
        const float smooth = 1.0F - std::exp(-1.0F / (filterMs_ * 0.001F * static_cast<float>(sr_)));
        const float hop = std::max(64.0F, static_cast<float>(sr_) * 0.01F);
        for (int i = 0; i < frames; ++i) {
            const float l = audio[0][i];
            const float r = channels > 1 ? audio[1][i] : l;
            frame_[static_cast<size_t>(framePos_)] = 0.5F * (l + r);
            if (++framePos_ >= kFrame) framePos_ = 0;
            if (++hopCounter_ >= static_cast<int>(hop)) {
                hopCounter_ = 0;
                detect();
            }
            curRatio_ += smooth * (targetRatio_ - curRatio_);
            const float ratio = std::clamp(curRatio_, 0.5F, 2.0F);
            shifter_[0].setRatio(ratio);
            shifter_[1].setRatio(ratio);
            // The shifter ratio is sampled at grain start, so set it before processing.
            audio[0][i] = shifter_[0].process(l);
            if (channels > 1) audio[1][i] = shifter_[1].process(r);
        }
    }

private:
    void updateConfig() {
        tuning_ = value(ixTuning_);
        bias_ = value(ixBias_);
        correction_ = value(ixCorrection_);
        offset_ = value(ixOffset_);
        bendRange_ = valueInt(ixBendRange_);
        fast_ = valueBool(ixFast_);
        for (int i = 0; i < 12; ++i) noteEnabled_[i] = valueBool(noteIx_[i]);
        filterMs_ = 2.0F + value(ixFilter_) * 200.0F;
        const float g = fast_ ? 12.0F : 18.0F;
        shifter_[0].setGrainMs(g);
        shifter_[1].setGrainMs(g);
    }

    void detect() {
        // Autocorrelation pitch detection on the last kFrame samples.
        std::vector<float> x(kFrame);
        for (int i = 0; i < kFrame; ++i) x[i] = frame_[static_cast<size_t>((framePos_ + i) % kFrame)];
        double energy = 0.0;
        for (float v : x) energy += static_cast<double>(v) * v;
        if (energy < 1e-7) {
            targetRatio_ = 1.0F;
            return;
        }
        const int minLag = std::max(2, static_cast<int>(sr_ / 1200.0));
        const int maxLag = std::min(kFrame / 2, static_cast<int>(sr_ / 60.0));
        double best = 0.0;
        int bestLag = 0;
        for (int lag = minLag; lag <= maxLag; ++lag) {
            double r = 0.0;
            for (int i = 0; i + lag < kFrame; ++i) r += static_cast<double>(x[i]) * x[i + lag];
            r /= static_cast<double>(kFrame - lag);
            if (r > best) {
                best = r;
                bestLag = lag;
            }
        }
        if (bestLag <= 0 || best < 0.25 * energy / static_cast<double>(kFrame)) {
            targetRatio_ = 1.0F;
            return;
        }
        double refined = bestLag;
        if (bestLag > minLag && bestLag < maxLag) {
            auto rAt = [&](int lag) {
                double r = 0.0;
                for (int i = 0; i + lag < kFrame; ++i) r += static_cast<double>(x[i]) * x[i + lag];
                return r;
            };
            const double r0 = rAt(bestLag - 1), r1 = rAt(bestLag), r2 = rAt(bestLag + 1);
            const double denom = r0 - 2 * r1 + r2;
            if (std::fabs(denom) > 1e-12) refined += 0.5 * (r0 - r2) / denom;
        }
        const double f0 = sr_ / refined;
        if (f0 < 50.0 || f0 > 1500.0) {
            targetRatio_ = 1.0F;
            return;
        }
        const double midi = 69.0 + 12.0 * std::log2(f0 / tuning_);
        const int nearest = static_cast<int>(std::lround(midi));
        int chosen = nearest;
        double bestDist = 1e9;
        for (int n = nearest - bendRange_ - 1; n <= nearest + bendRange_ + 1; ++n) {
            const int note = ((n % 12) + 12) % 12;
            if (!noteEnabled_[note]) continue;
            const double dist = std::fabs(midi - n);
            if (dist < bestDist) {
                bestDist = dist;
                chosen = n;
            }
        }
        if (bestDist > bendRange_) {
            targetRatio_ = 1.0F;
            return;
        }
        const double targetMidi = chosen + offset_;
        const double targetHz = tuning_ * std::pow(2.0, (targetMidi - 69.0) / 12.0);
        double ratio = targetHz / f0;
        ratio = 1.0 + correction_ * (ratio - 1.0);
        ratio = 1.0 + bias_ * (ratio - 1.0);
        targetRatio_ = static_cast<float>(std::clamp(ratio, 0.5, 2.0));
    }

    uint32_t ixMode_, ixTuning_, ixBias_, ixFilter_, ixCorrection_, ixOffset_, ixBendRange_, ixFast_;
    uint32_t noteIx_[12]{};
    float tuning_ = 440, bias_ = 0.5F, filterMs_ = 22, correction_ = 1, offset_ = 0;
    int bendRange_ = 2;
    bool fast_ = false;
    bool noteEnabled_[12]{};
    GranularShifter shifter_[2];
    std::vector<float> frame_;
    int framePos_ = 0, hopCounter_ = 0;
    float curRatio_ = 1.0F, targetRatio_ = 1.0F;
};

// ---------------------------------------------------------------------------
// Harmonizer.
// ---------------------------------------------------------------------------
constexpr int kChordCount = 34;
constexpr int8_t kChords[kChordCount][2] = {
    {0, 7},  {0, 4},  {0, 3},  {0, 5},  {0, 8},  {0, 9},  {0, 10}, {-12, 7}, {7, 12}, {4, 7},
    {3, 7},  {5, 7},  {8, 12}, {9, 12}, {10, 12}, {7, 14}, {4, 12}, {3, 12}, {5, 12}, {8, 16},
    {9, 16}, {10, 16}, {7, 16}, {12, 19}, {4, 16}, {3, 16}, {5, 16}, {8, 19}, {9, 19}, {10, 19},
    {0, 12}, {12, 24}, {7, 19}, {4, 19}};

class Harmonizer : public EffectBase {
public:
    Harmonizer()
        : EffectBase(EffectInfo{"harmonizer", "Harmonizer", "Pitch and Harmonizer",
                                "Adds pitch-shifted harmonies.", "native"},
                     {PC("inputGain", "Input gain", -36, 36, 0, 0.01F, ParamKind::Float, "dB"),
                      PC("outputGain", "Output gain", -36, 36, 0, 0.01F, ParamKind::Float, "dB"),
                      PInt("dryWet", "Dry/wet", 0, 127, 63),
                      PC("intervalLeft", "Interval left", -12, 12, 4, 1, ParamKind::Int, "st"),
                      PC("intervalRight", "Interval right", -12, 12, 7, 1, ParamKind::Int, "st"),
                      PInt("note", "Note", 0, 11, 0),
                      PInt("chord", "Chord", 0, kChordCount - 1, 0),
                      PB("chordMode", "Chord mode", true),
                      PInt("gainLeft", "Gain left", -64, 64, 0),
                      PInt("gainRight", "Gain right", -64, 64, 0)}) {
        ixDryWet_ = indexOf("dryWet");
        ixIntL_ = indexOf("intervalLeft");
        ixIntR_ = indexOf("intervalRight");
        ixNote_ = indexOf("note");
        ixChord_ = indexOf("chord");
        ixChordMode_ = indexOf("chordMode");
        ixGainL_ = indexOf("gainLeft");
        ixGainR_ = indexOf("gainRight");
    }

    void prepare(double sampleRate, int maxBlock, int channels) override {
        EffectBase::prepare(sampleRate, maxBlock, channels);
        for (auto& v : voice_) v.prepare(sampleRate);
        reset();
    }

    void reset() override {
        for (auto& v : voice_) v.reset();
        dirty_.store(true, std::memory_order_release);
    }

    void process(float* const* audio, int channels, int frames) noexcept override {
        if (takeDirty()) updateConfig();
        if (frames <= 0 || channels < 2) return;
        for (int i = 0; i < frames; ++i) {
            const float l = audio[0][i];
            const float r = audio[1][i];
            const float vlL = voice_[0].process(l);
            const float vlR = voice_[1].process(r);
            const float vrL = voice_[2].process(l);
            const float vrR = voice_[3].process(r);
            const float wetL = vlL * gainL_ + vrL * gainR_;
            const float wetR = vlR * gainL_ + vrR * gainR_;
            audio[0][i] = l * (1.0F - wetMix_) + wetL * wetMix_ * 0.5F;
            audio[1][i] = r * (1.0F - wetMix_) + wetR * wetMix_ * 0.5F;
        }
    }

private:
    void updateConfig() {
        wetMix_ = std::clamp(value(ixDryWet_) / 127.0F, 0.0F, 1.0F);
        const bool chordMode = valueBool(ixChordMode_);
        const int chord = std::clamp(valueInt(ixChord_), 0, kChordCount - 1);
        int intL = valueInt(ixIntL_);
        int intR = valueInt(ixIntR_);
        if (chordMode) {
            const int note = valueInt(ixNote_);
            intL = note + kChords[chord][0];
            intR = note + kChords[chord][1];
        }
        gainL_ = dbToLin(value(ixGainL_));
        gainR_ = dbToLin(value(ixGainR_));
        voice_[0].setRatio(std::pow(2.0F, intL / 12.0F));
        voice_[1].setRatio(std::pow(2.0F, intL / 12.0F));
        voice_[2].setRatio(std::pow(2.0F, intR / 12.0F));
        voice_[3].setRatio(std::pow(2.0F, intR / 12.0F));
        for (auto& v : voice_) v.setGrainMs(24.0F);
    }

    uint32_t ixDryWet_, ixIntL_, ixIntR_, ixNote_, ixChord_, ixChordMode_, ixGainL_, ixGainR_;
    float wetMix_ = 0.5F, gainL_ = 1.0F, gainR_ = 1.0F;
    GranularShifter voice_[4];
};

}  // namespace

std::unique_ptr<Effect> makePitchShift() { return std::make_unique<PitchShift>(); }
std::unique_ptr<Effect> makeAutotune() { return std::make_unique<Autotune>(); }
std::unique_ptr<Effect> makeHarmonizer() { return std::make_unique<Harmonizer>(); }

}  // namespace ee
