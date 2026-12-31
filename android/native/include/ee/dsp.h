// EasyEffects Android - small DSP primitives (biquads, smoothers, delay lines).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace ee {

constexpr double kPi = 3.14159265358979323846;
constexpr float kMinDb = -100.0F;

inline float dbToLin(float db) { return std::pow(10.0F, db / 20.0F); }
inline float linToDb(float lin) { return lin <= 1.0e-10F ? kMinDb : 20.0F * std::log10(lin); }
inline float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
inline float midiToHz(float note) { return 440.0F * std::pow(2.0F, (note - 69.0F) / 12.0F); }

// Transposed direct-form II biquad.
struct Biquad {
    float b0 = 1.0F, b1 = 0.0F, b2 = 0.0F, a1 = 0.0F, a2 = 0.0F;
    float z1 = 0.0F, z2 = 0.0F;

    void reset() noexcept { z1 = z2 = 0.0F; }

    inline float process(float x) noexcept {
        const float y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        return y;
    }
};

enum class FilterShape : uint8_t { Bell, LowShelf, HighShelf, LowPass, HighPass, BandPass, Notch, AllPass };

// Designs an RBJ cookbook biquad. For shelves `q` acts as a quality factor
// (alpha = sin(w0)/(2Q)); pass q = 0.7071 for a neutral shelf.
inline Biquad designBiquad(FilterShape shape, double sampleRate, double freq, double q, double gainDb) {
    freq = std::clamp(freq, 1.0, 0.49 * sampleRate);
    if (q < 0.01) q = 0.01;
    const double w0 = 2.0 * kPi * freq / sampleRate;
    const double cw = std::cos(w0);
    const double sw = std::sin(w0);
    const double alpha = sw / (2.0 * q);
    const double A = std::pow(10.0, gainDb / 40.0);
    const double sqrtA = std::sqrt(A);
    double b0 = 1, b1 = 0, b2 = 0, a0 = 1, a1 = 0, a2 = 0;
    switch (shape) {
        case FilterShape::Bell:
            b0 = 1 + alpha * A;
            b1 = -2 * cw;
            b2 = 1 - alpha * A;
            a0 = 1 + alpha / A;
            a1 = -2 * cw;
            a2 = 1 - alpha / A;
            break;
        case FilterShape::LowShelf:
            b0 = A * ((A + 1) - (A - 1) * cw + 2 * sqrtA * alpha);
            b1 = 2 * A * ((A - 1) - (A + 1) * cw);
            b2 = A * ((A + 1) - (A - 1) * cw - 2 * sqrtA * alpha);
            a0 = (A + 1) + (A - 1) * cw + 2 * sqrtA * alpha;
            a1 = -2 * ((A - 1) + (A + 1) * cw);
            a2 = (A + 1) + (A - 1) * cw - 2 * sqrtA * alpha;
            break;
        case FilterShape::HighShelf:
            b0 = A * ((A + 1) + (A - 1) * cw + 2 * sqrtA * alpha);
            b1 = -2 * A * ((A - 1) + (A + 1) * cw);
            b2 = A * ((A + 1) + (A - 1) * cw - 2 * sqrtA * alpha);
            a0 = (A + 1) - (A - 1) * cw + 2 * sqrtA * alpha;
            a1 = 2 * ((A - 1) - (A + 1) * cw);
            a2 = (A + 1) - (A - 1) * cw - 2 * sqrtA * alpha;
            break;
        case FilterShape::LowPass:
            b0 = (1 - cw) / 2;
            b1 = 1 - cw;
            b2 = (1 - cw) / 2;
            a0 = 1 + alpha;
            a1 = -2 * cw;
            a2 = 1 - alpha;
            break;
        case FilterShape::HighPass:
            b0 = (1 + cw) / 2;
            b1 = -(1 + cw);
            b2 = (1 + cw) / 2;
            a0 = 1 + alpha;
            a1 = -2 * cw;
            a2 = 1 - alpha;
            break;
        case FilterShape::BandPass:
            b0 = alpha;
            b1 = 0;
            b2 = -alpha;
            a0 = 1 + alpha;
            a1 = -2 * cw;
            a2 = 1 - alpha;
            break;
        case FilterShape::Notch:
            b0 = 1;
            b1 = -2 * cw;
            b2 = 1;
            a0 = 1 + alpha;
            a1 = -2 * cw;
            a2 = 1 - alpha;
            break;
        case FilterShape::AllPass:
            b0 = 1 - alpha;
            b1 = -2 * cw;
            b2 = 1 + alpha;
            a0 = 1 + alpha;
            a1 = -2 * cw;
            a2 = 1 - alpha;
            break;
    }
    if (std::fabs(a0) < 1.0e-12) a0 = 1.0;
    return Biquad{static_cast<float>(b0 / a0), static_cast<float>(b1 / a0), static_cast<float>(b2 / a0),
                  static_cast<float>(a1 / a0), static_cast<float>(a2 / a0), 0.0F, 0.0F};
}

// Per-sample exponential parameter smoother (independent left/right states).
class Smoother {
public:
    void prepare(double sampleRate, float initial, float timeMs) {
        setTime(sampleRate, timeMs);
        current_ = initial;
        target_ = initial;
    }
    void setTime(double sampleRate, float timeMs) {
        coeff_ = 1.0F - std::exp(-1.0F / static_cast<float>(std::max(timeMs, 0.1F) * 0.001 * sampleRate));
    }
    void setTarget(float target) { target_ = target; }
    float current() const { return current_; }
    float target() const { return target_; }
    float next() noexcept {
        current_ += coeff_ * (target_ - current_);
        return current_;
    }
    void snap(float v) { current_ = target_ = v; }

private:
    float coeff_ = 1.0F;
    float current_ = 0.0F;
    float target_ = 0.0F;
};

// Mono one-pole high/low pass used for sidechain and analysis.
class OnePole {
public:
    void setLowPass(double sampleRate, double freq) {
        if (freq <= 0.0) {
            a_ = 1.0F;
            return;
        }
        const double x = std::exp(-2.0 * kPi * freq / sampleRate);
        a_ = static_cast<float>(x);
    }
    void setHighPass(double sampleRate, double freq) {
        if (freq <= 0.0) {
            a_ = 0.0F;
            return;
        }
        const double x = std::exp(-2.0 * kPi * freq / sampleRate);
        a_ = static_cast<float>(x);
    }
    void reset() noexcept { y_ = 0.0F; }
    inline float lowPass(float x) noexcept {
        y_ = (1.0F - a_) * x + a_ * y_;
        return y_;
    }
    inline float highPass(float x) noexcept {
        y_ = a_ * (y_ + x - lastX_);
        lastX_ = x;
        return y_;
    }

private:
    float a_ = 0.0F;
    float y_ = 0.0F;
    float lastX_ = 0.0F;
};

// Fractional delay line with linear interpolation.
class DelayLine {
public:
    void prepare(int maxDelaySamples, int channels) {
        maxDelay_ = std::max(maxDelaySamples + 4, 8);
        channels_ = std::max(channels, 1);
        buffer_.assign(static_cast<std::size_t>(maxDelay_) * channels_, 0.0F);
        writePos_ = 0;
    }
    void reset() noexcept {
        std::fill(buffer_.begin(), buffer_.end(), 0.0F);
        writePos_ = 0;
    }
    void push(int ch, float x) noexcept {
        buffer_[static_cast<std::size_t>(writePos_) * channels_ + ch] = x;
        if (ch == channels_ - 1) {
            writePos_ = (writePos_ + 1) % maxDelay_;
        }
    }
    // delay in samples, >= 0
    float read(int ch, float delaySamples) const noexcept {
        if (maxDelay_ <= 0 || buffer_.empty()) {
            return 0.0F;
        }
        // push() advances writePos_, so the newest written sample sits at writePos_-1.
        float pos = static_cast<float>(writePos_ - 1) - delaySamples;
        while (pos < 0.0F) pos += static_cast<float>(maxDelay_);
        const int i0 = static_cast<int>(pos) % maxDelay_;
        const int i1 = (i0 + 1) % maxDelay_;
        const float frac = pos - std::floor(pos);
        const float s0 = buffer_[static_cast<std::size_t>(i0) * channels_ + ch];
        const float s1 = buffer_[static_cast<std::size_t>(i1) * channels_ + ch];
        return s0 + frac * (s1 - s0);
    }
    void advance() noexcept { writePos_ = (writePos_ + 1) % maxDelay_; }

private:
    std::vector<float> buffer_;
    int maxDelay_ = 0;
    int channels_ = 1;
    int writePos_ = 0;
};

}  // namespace ee
