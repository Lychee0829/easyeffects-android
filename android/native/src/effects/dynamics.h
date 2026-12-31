// EasyEffects Android - shared dynamics helpers.
#pragma once

#include <algorithm>
#include <cmath>
#include <vector>

#include "ee/dsp.h"

namespace ee {

// Downward compressor gain (dB, <= 0) with soft knee.
inline float compressorGainDb(float inDb, float thresholdDb, float ratio, float kneeDb) {
    if (ratio < 1.0F) ratio = 1.0F;
    const float slope = 1.0F - 1.0F / ratio;
    const float over = inDb - thresholdDb;
    const float knee = std::fabs(kneeDb);
    if (knee > 0.0F && over > -knee * 0.5F && over < knee * 0.5F) {
        const float t = over + knee * 0.5F;
        return -slope * (t * t) / (2.0F * knee);
    }
    if (over > 0.0F) {
        return -slope * over;
    }
    return 0.0F;
}

// Maximum upward gain. Without a ceiling a silent input (floor -140 dB) would
// ask for more than +100 dB of boost, which turns every effect start/reset
// into a full-scale burst until the envelope settles.
inline constexpr float kMaxUpwardGainDb = 30.0F;

// Upward compressor gain (dB, in [0, kMaxUpwardGainDb]): boosts signals below threshold.
inline float upwardCompressorGainDb(float inDb, float thresholdDb, float ratio, float kneeDb) {
    return std::clamp(-compressorGainDb(-inDb, -thresholdDb, ratio, kneeDb), 0.0F, kMaxUpwardGainDb);
}

// Downward expander gain (dB, <= 0) with soft knee.
inline float expanderGainDb(float inDb, float thresholdDb, float ratio, float kneeDb) {
    if (ratio < 1.0F) ratio = 1.0F;
    const float slope = ratio - 1.0F;
    const float under = thresholdDb - inDb;
    const float knee = std::fabs(kneeDb);
    if (knee > 0.0F && under > -knee * 0.5F && under < knee * 0.5F) {
        const float t = under + knee * 0.5F;
        return -slope * (t * t) / (2.0F * knee);
    }
    if (under > 0.0F) {
        return -slope * under;
    }
    return 0.0F;
}

// Upward expander gain (dB, >= 0): boosts signals above threshold.
inline float upwardExpanderGainDb(float inDb, float thresholdDb, float ratio, float kneeDb) {
    return -expanderGainDb(-inDb, -thresholdDb, ratio, kneeDb);
}

// Static compressor transfer curve modelled after the LSP compressor
// (two-knee piecewise log-linear curve with quadratic smooting in the knees).
// Modes: 0 = downward, 1 = upward, 2 = boosting.
// Gain is returned as a linear factor for a linear input amplitude.
struct CompressorCurve {
    struct Knee {
        float start = 1.0F, end = 1.0F, gain = 1.0F;
        float herm[3] = {0.0F, 0.0F, 0.0F};
        float tilt0 = 0.0F, tilt1 = 0.0F;
    } k[2];

    static void hermiteQuadratic(float* p, float x0, float y0, float slope0, float x1, float slope1) {
        // Quadratic through (x0,y0) with derivative slope0 at x0 and slope1 at x1.
        // y = p0*x^2 + p1*x + p2
        p[0] = 0.5F * (slope0 - slope1) / (x0 - x1);
        p[1] = slope0 - 2.0F * p[0] * x0;
        p[2] = y0 - (p[0] * x0 + p[1]) * x0;
    }

    void configure(int mode, float thresholdDb, float boostThresholdDb, float boostAmountDb, float ratio,
                   float kneeDb) {
        const float T = std::max(dbToLin(thresholdDb), 1.0e-9F);
        // LSP clamps the linear knee to [0, 1] in set_knee().
        const float K = std::clamp(dbToLin(kneeDb), 0.0F, 1.0F);
        const float th1 = std::log(T);
        auto resetKnee = [](Knee& k) {
            k = Knee{};
            k.start = 1.0e10F;
            k.end = 1.0e10F;
            k.gain = 1.0F;
        };
        resetKnee(k[0]);
        resetKnee(k[1]);
        if (mode == 1) {
            // Upward compression (LSP CM_UPWARD).
            const float rr = 1.0F / ratio;
            const float B = std::max(dbToLin(boostThresholdDb), 1.0e-30F);
            const float th2 = std::log(B);
            const float b = (rr - 1.0F) * (th2 - th1);
            k[0].start = T * K;
            k[0].end = T / K;
            k[0].gain = 1.0F;
            k[0].tilt0 = 1.0F - rr;
            k[0].tilt1 = (rr - 1.0F) * th1;
            k[1].start = B * K;
            k[1].end = B / K;
            k[1].gain = std::exp(b);
            k[1].tilt0 = rr - 1.0F;
            k[1].tilt1 = (1.0F - rr) * th1;
            hermiteQuadratic(k[0].herm, std::log(k[0].start), 0.0F, 0.0F, std::log(k[0].end), k[0].tilt0);
            hermiteQuadratic(k[1].herm, std::log(k[1].start), b, 0.0F, std::log(k[1].end), k[1].tilt0);
        } else if (mode == 2) {
            // Boosting compression (LSP CM_BOOSTING). In this mode the plugin
            // feeds the "boost amount" port into the LSP boost threshold.
            const float rr = 1.0F / std::max(ratio, 1.0F + 1.0e-5F);
            const float B = std::max(dbToLin(boostAmountDb), 1.0e-30F);
            const float b = std::log(B);
            const float th2 = th1 + b / (rr - 1.0F);
            const float eth2 = std::exp(th2);
            k[0].start = T * K;
            k[0].end = T / K;
            k[0].gain = 1.0F;
            if (B >= 1.0F) {
                k[0].tilt0 = 1.0F - rr;
                k[0].tilt1 = (rr - 1.0F) * th1;
                k[1].start = eth2 * K;
                k[1].end = eth2 / K;
                k[1].gain = B;
                k[1].tilt0 = rr - 1.0F;
                k[1].tilt1 = (1.0F - rr) * th1;
                hermiteQuadratic(k[1].herm, std::log(k[1].start), b, 0.0F, std::log(k[1].end), k[1].tilt0);
            } else {
                k[0].tilt0 = rr - 1.0F;
                k[0].tilt1 = (1.0F - rr) * th1;
                k[1].start = eth2 * K;
                k[1].end = eth2 / K;
                k[1].gain = 1.0F;
                k[1].tilt0 = 1.0F - rr;
                k[1].tilt1 = (rr - 1.0F) * th2;
                hermiteQuadratic(k[1].herm, std::log(k[1].start), 0.0F, 0.0F, std::log(k[1].end), k[1].tilt0);
            }
            hermiteQuadratic(k[0].herm, std::log(k[0].start), 0.0F, 0.0F, std::log(k[0].end), k[0].tilt0);
        } else {
            // Downward compression (LSP CM_DOWNWARD).
            const float rr = 1.0F / ratio;
            k[0].start = T * K;
            k[0].end = T / K;
            k[0].gain = 1.0F;
            k[0].tilt0 = rr - 1.0F;
            k[0].tilt1 = (1.0F - rr) * th1;
            k[1].start = 1.0e10F;
            k[1].end = 1.0e10F;
            k[1].gain = 1.0F;
            k[1].tilt0 = 0.0F;
            k[1].tilt1 = 0.0F;
            hermiteQuadratic(k[0].herm, std::log(k[0].start), 0.0F, 0.0F, std::log(k[0].end), k[0].tilt0);
        }
    }

    float gain(float x) const noexcept {
        x = std::fabs(x);
        if (x <= k[0].start && x <= k[1].start) return k[0].gain * k[1].gain;
        // LSP compressor_x2_gain() takes logf(x) directly once the input is
        // outside the both-knees-below-start shortcut.
        const float lx = std::log(x);
        auto eval = [&](const Knee& kk) -> float {
            if (x <= kk.start) return kk.gain;
            if (x >= kk.end) return std::exp(lx * kk.tilt0 + kk.tilt1);
            return std::exp((kk.herm[0] * lx + kk.herm[1]) * lx + kk.herm[2]);
        };
        return eval(k[0]) * eval(k[1]);
    }
};

// Direct-form-II transposed biquad matching LSP's dsp::biquad_x1 processing
// order. The feedback coefficients use the LSP sign convention (the standard
// denominator coefficients negated).
struct LspBiquad {
    float b0 = 1.0F, b1 = 0.0F, b2 = 0.0F, a1 = 0.0F, a2 = 0.0F;
    float d0 = 0.0F, d1 = 0.0F;

    void reset() noexcept { d0 = d1 = 0.0F; }
    float process(float x) noexcept {
        const float y = b0 * x + d0;
        const float p1 = b1 * x + a1 * y;
        const float p2 = b2 * x + a2 * y;
        d0 = d1 + p1;
        d1 = p2;
        return y;
    }
};

// Bilinear Butterworth cascade from LSP (BT_BWC, quality = 0). `mode` is the
// LSP slope selector used by EasyEffects' sidechain HPF/LPF ports:
// 0 = off, 1 = 12 dB/oct, 2 = 24 dB/oct, 3 = 36 dB/oct.
struct BwcCascade {
    static constexpr int kMaxStages = 3;
    LspBiquad stages[kMaxStages];
    int count = 0;

    void reset() noexcept {
        for (auto& s : stages) s.reset();
    }
    void configure(bool highpass, int mode, float freqHz, double sr) noexcept {
        count = std::clamp(mode, 0, kMaxStages);
        reset();
        if (count <= 0) return;
        const float srF = static_cast<float>(sr);
        const float pi = 3.14159265358979323846F;
        const float f = std::clamp(freqHz, 0.0F, 0.49F * srF);
        const float kf = 1.0F / std::tan(f * pi / srF);
        const float kf2 = kf * kf;
        const int nSlope = count * 2;
        for (int j = 0; j < count; ++j) {
            const float theta = (static_cast<float>(2 * j + 1) * pi) / static_cast<float>(2 * nSlope);
            const float c = 2.0F * std::cos(theta);
            const float t0 = highpass ? 0.0F : 1.0F;
            const float t1 = 0.0F;
            const float t2 = highpass ? 1.0F : 0.0F;
            const float b0 = 1.0F, b1 = c, b2 = 1.0F;
            const float T0 = t0, T1 = t1 * kf, T2 = t2 * kf2;
            const float B0 = b0, B1 = b1 * kf, B2 = b2 * kf2;
            const float N = 1.0F / (B0 + B1 + B2);
            LspBiquad& q = stages[j];
            q.b0 = (T0 + T1 + T2) * N;
            q.b1 = 2.0F * (T0 - T2) * N;
            q.b2 = (T0 - T1 + T2) * N;
            q.a1 = 2.0F * (B2 - B0) * N;
            q.a2 = (B1 - B2 - B0) * N;
            q.reset();
        }
    }
    float process(float x) noexcept {
        for (int i = 0; i < count; ++i) x = stages[i].process(x);
        return x;
    }
};

// LSP Gate static transfer curve (two hysteretic cubic curves).
struct GateCurveState {
    struct Curve {
        float start = 1.0F, end = 1.0F, gainStart = 1.0F, gainEnd = 1.0F;
        float herm[4] = {0.0F, 0.0F, 0.0F, 1.0F};
    } curves[2];
    int current = 0;

    static void hermiteCubic(float* p, double x0, double y0, double k0, double x1, double y1, double k1) {
        const double dx = x1 - x0;
        const double dy = y1 - y0;
        const double kx = dy / dx;
        const double xx1 = x1 * x1;
        const double xx2 = x0 + x1;
        const double a = ((k0 + k1) * dx - 2.0 * dy) / (dx * dx * dx);
        const double b = ((kx - k0) + a * ((2.0 * x0 - x1) * x0 - xx1)) / dx;
        const double c = kx - a * (xx1 + xx2 * x0) - b * xx2;
        const double d = y0 - x0 * (c + x0 * (b + x0 * a));
        p[0] = static_cast<float>(a);
        p[1] = static_cast<float>(b);
        p[2] = static_cast<float>(c);
        p[3] = static_cast<float>(d);
    }
    void configure(float thresholdLin, float zoneLin, float hThresholdLin, float hZoneLin, float reductionLin) {
        auto build = [](Curve& c, float th, float zone, float reduction) {
            c.start = th * zone;
            c.end = th;
            c.gainStart = (reduction <= 1.0F) ? reduction : 1.0F;
            c.gainEnd = (reduction <= 1.0F) ? 1.0F : 1.0F / reduction;
            hermiteCubic(c.herm, std::log(static_cast<double>(c.start)),
                         std::log(static_cast<double>(c.gainStart)), 0.0,
                         std::log(static_cast<double>(c.end)),
                         std::log(static_cast<double>(c.gainEnd)), 0.0);
        };
        build(curves[0], thresholdLin, zoneLin, reductionLin);
        build(curves[1], hThresholdLin, hZoneLin, reductionLin);
    }
    float gain(const Curve& c, float x) const noexcept {
        x = std::fabs(x);
        if (x <= c.start) return c.gainStart;
        if (x >= c.end) return c.gainEnd;
        const float lx = std::log(x);
        return std::exp(((c.herm[0] * lx + c.herm[1]) * lx + c.herm[2]) * lx + c.herm[3]);
    }
};

// LSP Expander static transfer curve (quadratic-smooth ratio curve).
struct ExpanderCurve {
    struct Knee {
        float start = 1.0F, end = 1.0F, tilt0 = 0.0F, tilt1 = 0.0F;
        float herm[3] = {0.0F, 0.0F, 0.0F};
    } k;
    bool upward = false;
    float threshold = 0.0F;

    static void hermiteQuadratic(float* p, float x0, float y0, float slope0, float x1, float slope1) {
        p[0] = 0.5F * (slope0 - slope1) / (x0 - x1);
        p[1] = slope0 - 2.0F * p[0] * x0;
        p[2] = y0 - (p[0] * x0 + p[1]) * x0;
    }
    static void squareRoots(const float* p, float y, float& x1, float& x2) {
        const float a = p[0];
        const float b = -p[1];
        const float c = p[2] - y;
        const float d = std::sqrt(b * b - 4.0F * a * c);
        const float k = 1.0F / (2.0F * a);
        x1 = (b + d) * k;
        x2 = (b - d) * k;
    }
    void configure(bool isUpward, float attackThreshLin, float kneeLin, float ratio) {
        upward = isUpward;
        const float log_th = std::log(std::max(attackThreshLin, 1.0e-30F));
        const float tilt0 = ratio - 1.0F;
        const float tilt1 = log_th * (1.0F - ratio);
        const float start = attackThreshLin * kneeLin;
        const float end = attackThreshLin / std::max(kneeLin, 1.0e-30F);
        k.tilt0 = tilt0;
        k.tilt1 = tilt1;
        if (upward) {
            constexpr float UPPER_THRESHOLD = 13.815510558F;  // log(1e6)
            hermiteQuadratic(k.herm, std::log(start), 0.0F, 0.0F, std::log(end), tilt0);
            float ut = std::exp((UPPER_THRESHOLD - tilt1) / std::max(tilt0, 0.001F));
            if (ut < end) {
                float x1 = 0.0F, x2 = 0.0F;
                squareRoots(k.herm, UPPER_THRESHOLD, x1, x2);
                ut = std::exp(std::max(x1, x2));
            }
            threshold = std::min(ut, 1.0e6F);
        } else {
            constexpr float LOWER_THRESHOLD = -16.118095651F;  // log(1e-7)
            hermiteQuadratic(k.herm, std::log(end), 0.0F, 0.0F, std::log(start), tilt0);
            float dt = std::exp((LOWER_THRESHOLD - tilt1) / std::max(tilt0, 0.001F));
            if (dt > start) {
                float x1 = 0.0F, x2 = 0.0F;
                squareRoots(k.herm, LOWER_THRESHOLD, x1, x2);
                dt = std::exp(std::min(x1, x2));
            }
            threshold = std::max(dt, 1.0e-7F);
        }
        k.start = start;
        k.end = end;
    }
    float gain(float x) const noexcept {
        x = std::fabs(x);
        if (upward) {
            if (x > threshold) x = threshold;
            if (x > k.start) {
                const float lx = std::log(x);
                if (x >= k.end) return std::exp(k.tilt0 * lx + k.tilt1);
                return std::exp((k.herm[0] * lx + k.herm[1]) * lx + k.herm[2]);
            }
            return 1.0F;
        }
        if (x < threshold) return 0.0F;
        if (x < k.end) {
            const float lx = std::log(x);
            if (x <= k.start) return std::exp(k.tilt0 * lx + k.tilt1);
            return std::exp((k.herm[0] * lx + k.herm[1]) * lx + k.herm[2]);
        }
        return 1.0F;
    }
};

// Sidechain level detector with the four LSP modes:
// 0 = peak, 1 = sliding RMS, 2 = low-pass, 3 = sliding mean absolute value.
// The window length is the reactivity in milliseconds.
class SidechainDetector {
public:
    void prepare(double sr, float maxReactivityMs = 250.0F) {
        sr_ = sr;
        maxN_ = std::max(1, static_cast<int>(sr * maxReactivityMs * 0.001F) + 2);
        buffer_.assign(static_cast<std::size_t>(maxN_), 0.0F);
        mode_ = -1;
        setMode(0, 10.0F);
    }
    void setMode(int mode, float reactivityMs) {
        // LSP: millis_to_samples() truncates, then nReactivity = max(react, 1).
        const int n = static_cast<int>(std::max(0.0F, reactivityMs) * 0.001F * static_cast<float>(sr_));
        const int nn = std::clamp(n, 1, maxN_);
        if (mode_ == mode && n_ == nn) return;
        n_ = nn;
        mode_ = mode;
        // LSP's LPF time constant: 1-exp(log(1-sqrt(0.5))/n)
        tau_ = 1.0F - std::exp(std::log(1.0F - 0.70710678F) / static_cast<float>(n_));
        reset();
    }
    void reset() noexcept {
        std::fill(buffer_.begin(), buffer_.end(), 0.0F);
        pos_ = 0;
        sum_ = 0.0F;
        sumSq_ = 0.0F;
        lpf_ = 0.0F;
    }
    float process(float x) noexcept {
        const float a = std::fabs(x);
        switch (mode_) {
            case 0:
                return a;
            case 1: {
                const float old = buffer_[static_cast<std::size_t>(pos_)];
                sumSq_ += a * a - old * old;
                buffer_[static_cast<std::size_t>(pos_)] = a;
                pos_ = (pos_ + 1) % n_;
                return std::sqrt(std::max(sumSq_, 0.0F) / static_cast<float>(n_));
            }
            case 2:
                lpf_ += tau_ * (a - lpf_);
                return std::max(lpf_, 0.0F);
            default: {
                const float old = buffer_[static_cast<std::size_t>(pos_)];
                sum_ += a - old;
                buffer_[static_cast<std::size_t>(pos_)] = a;
                pos_ = (pos_ + 1) % n_;
                return std::max(sum_, 0.0F) / static_cast<float>(n_);
            }
        }
    }

private:
    double sr_ = 48000.0;
    int maxN_ = 1, n_ = 1, pos_ = 0;
    int mode_ = 0;
    float tau_ = 0.0F;
    float sum_ = 0.0F, sumSq_ = 0.0F, lpf_ = 0.0F;
    std::vector<float> buffer_;
};

// Compressor/limiter style level envelope with attack, release and hold.
// The time constants follow the LSP formula (one time constant is defined as
// the point where 70.7% of the target is reached).
class DynamicsEnvelope {
public:
    void prepare(double sr) { sr_ = sr; }
    void setInitialValue(float v) noexcept { initial_ = v; }
    void configure(float attackMs, float releaseMs, float holdMs, float releaseThreshold = 0.0F) {
        holdSamples_ = std::max(0, static_cast<int>(std::max(0.0F, holdMs) * 0.001F * static_cast<float>(sr_)));
        attackCoeff_ = timeCoeff(attackMs);
        releaseCoeff_ = timeCoeff(releaseMs);
        releaseThreshold_ = releaseThreshold;
    }
    void reset() noexcept {
        level_ = initial_;
        peak_ = initial_;
        holdCounter_ = 0;
    }
    float process(float x) noexcept {
        const float d = x - level_;
        if (d < 0.0F) {
            if (holdCounter_ > 0) {
                --holdCounter_;
            } else {
                const float coef = level_ > releaseThreshold_ ? releaseCoeff_ : attackCoeff_;
                level_ += coef * d;
                peak_ = level_;
            }
        } else {
            level_ += attackCoeff_ * d;
            if (level_ >= peak_) {
                peak_ = level_;
                holdCounter_ = holdSamples_;
            }
        }
        return std::max(level_, 0.0F);
    }
    float value() const noexcept { return level_; }

private:
    float timeCoeff(float ms) const {
        ms = std::max(ms, 0.0F);
        // LSP: 1 - exp(log(1 - sqrt(0.5)) / millis_to_samples(sr, ms))
        const float samples = ms * 0.001F * static_cast<float>(sr_);
        if (samples <= 0.0F) return 1.0F;
        return 1.0F - std::exp(std::log(1.0F - 0.70710678F) / samples);
    }
    double sr_ = 48000.0;
    float attackCoeff_ = 0.0F, releaseCoeff_ = 0.0F;
    float level_ = 1.0F, peak_ = 1.0F, releaseThreshold_ = 0.0F;
    float initial_ = 1.0F;
    int holdSamples_ = 0, holdCounter_ = 0;
};

// Peak/RMS envelope follower with independent attack/release (ms).
class EnvelopeFollower {
public:
    void prepare(double sr, float attackMs, float releaseMs, bool rms) {
        sr_ = sr;
        rms_ = rms;
        setTimes(attackMs, releaseMs);
        reset();
    }
    void setTimes(float attackMs, float releaseMs) {
        attackCoeff_ = timeCoeff(attackMs);
        releaseCoeff_ = timeCoeff(releaseMs);
    }
    void reset() noexcept {
        env_ = 0.0F;
        rmsSq_ = 0.0F;
    }
    float process(float x) noexcept {
        const float level = rms_ ? (rmsSq_ = rmsSq_ + 0.001F * (x * x - rmsSq_), std::sqrt(std::max(rmsSq_, 0.0F)))
                                 : std::fabs(x);
        const float coeff = level > env_ ? attackCoeff_ : releaseCoeff_;
        env_ = level + coeff * (env_ - level);
        return env_;
    }
    float value() const noexcept { return env_; }

private:
    float timeCoeff(float ms) const {
        if (ms <= 0.0F) return 0.0F;
        return std::exp(-1.0F / static_cast<float>(ms * 0.001 * sr_));
    }
    double sr_ = 48000.0;
    bool rms_ = false;
    float attackCoeff_ = 0.0F, releaseCoeff_ = 0.0F;
    float env_ = 0.0F, rmsSq_ = 0.0F;
};

// Simple look-ahead brickwall limiter state helper.
// Delay the signal by `lookahead` samples and compute the minimum gain the
// block requires; gain is smoothed with attack/release.
class LookaheadLimiter {
public:
    void prepare(double sr, int maxBlock, int channels) {
        sr_ = sr;
        channels_ = std::max(channels, 1);
        delay_.prepare(static_cast<int>(sr * 0.05) + maxBlock + 8, channels_);
        reset();
    }
    void reset() noexcept {
        delay_.reset();
        gain_ = 1.0F;
        holdCounter_ = 0;
        currentDelaySamples_ = 0.0F;
    }
    void configure(float lookaheadMs, float attackMs, float releaseMs, int delaySamples) {
        (void)attackMs;
        (void)releaseMs;
        currentDelaySamples_ = static_cast<float>(std::max(0, delaySamples));
        attackCoeff_ = std::exp(-1.0F / static_cast<float>(std::max(0.05F, lookaheadMs) * 0.001 * sr_));
        releaseCoeff_ = std::exp(-1.0F / static_cast<float>(std::max(0.05F, releaseMs) * 0.001 * sr_));
    }
    // Returns applied gain (linear) for this sample; audio must be read/written
    // through push()/delayed().
    float computeGain(float keyPeak, float thresholdLin) noexcept {
        const float required = keyPeak > thresholdLin ? thresholdLin / keyPeak : 1.0F;
        if (required < gain_) {
            gain_ = required + attackCoeff_ * (gain_ - required);
        } else {
            gain_ = required + releaseCoeff_ * (gain_ - required);
        }
        return gain_;
    }
    void push(int ch, float x) noexcept { delay_.push(ch, x); }
    // Call after all channels are pushed.
    float delayed(int ch) const noexcept { return delay_.read(ch, currentDelaySamples_); }

private:
    DelayLine delay_;
    double sr_ = 48000.0;
    int channels_ = 2;
    float gain_ = 1.0F;
    float attackCoeff_ = 0.0F, releaseCoeff_ = 0.0F;
    int holdCounter_ = 0;
    float currentDelaySamples_ = 0.0F;
};

}  // namespace ee
