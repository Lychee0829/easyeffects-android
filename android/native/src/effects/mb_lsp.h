// LSP (lsp-dsp-units) filter design primitives ported for the multiband effects.
// Header-only so it does not need to be added to CMakeLists.txt (which lists sources explicitly).
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace ee {
namespace mblsp {

static constexpr float kPi = 3.14159265358979323846f;
static constexpr float kPiDiv2 = 1.57079632679489661923f;
static constexpr int kMaxCascades = 32;

enum FilterType {
    FT_NONE = 0,
    FT_AMPLIFIER,
    FT_BT_RLC_LOPASS,
    FT_BT_RLC_HIPASS,
    FT_BT_RLC_LOSHELF,
    FT_BT_RLC_HISHELF,
    FT_BT_RLC_ALLPASS,
    FT_BT_RLC_LADDERPASS,
    FT_BT_RLC_LADDERREJ,
    FT_BT_RLC_ENVELOPE,
    FT_MT_RLC_ENVELOPE,
    FT_BT_BWC_LOPASS,
    FT_BT_BWC_HIPASS,
    FT_BT_BWC_LOSHELF,
    FT_BT_BWC_HISHELF,
    FT_BT_BWC_ALLPASS,
    FT_BT_BWC_LADDERPASS,
    FT_BT_BWC_LADDERREJ,
    FT_BT_LRX_LOPASS,
    FT_BT_LRX_HIPASS,
    FT_BT_LRX_LOSHELF,
    FT_BT_LRX_HISHELF,
    FT_BT_LRX_ALLPASS,
    FT_BT_LRX_LADDERPASS,
};

struct FilterParams {
    int type = FT_NONE;
    float freq = 1000.0f;
    float freq2 = 1000.0f;
    float gain = 1.0f;
    float quality = 0.0f;
    int slope = 1;
};

struct Cascade {
    float t[3] = {0.0f, 0.0f, 0.0f};
    float b[3] = {0.0f, 0.0f, 0.0f};
};

struct Biquad {
    float b0 = 1.0f, b1 = 0.0f, b2 = 0.0f, a1 = 0.0f, a2 = 0.0f, z1 = 0.0f, z2 = 0.0f;

    inline float process(float x) noexcept {
        const float y = b0 * x + z1;
        z1 = b1 * x + a1 * y + z2;
        z2 = b2 * x + a2 * y;
        return y;
    }
    void reset() noexcept { z1 = 0.0f; z2 = 0.0f; }
};

class Filter {
public:
    void configure(const FilterParams& cfg, float sr) {
        for (int i = 0; i < kMaxCascades; ++i) q_[i].reset();
        cfg_ = cfg;
        sr_ = sr;
        kfValid_ = false;
        f2Valid_ = false;
        build_();
    }

    // Change only the gain of an already configured filter, keeping the filter state.
    // Used by the Modern multiband mode where each band's VCA is the time-varying gain
    // of the crossover filter (LSP DynamicFilters).
    void setGain(float g) {
        if (cfg_.type == FT_NONE || cfg_.gain == g) return;
        cfg_.gain = g;
        build_();
    }

    void build_() {
        const FilterParams& cfg = cfg_;
        const float sr = sr_;
        bypass_ = true;
        ncasc_ = 0;
        const int type = cfg.type;
        if (type == FT_NONE) return;

        if (type == FT_AMPLIFIER) {
            ncasc_ = 1;
            Biquad& q = q_[0];
            q.b0 = cfg.gain;
            q.b1 = 0.0f;
            q.b2 = 0.0f;
            q.a1 = 0.0f;
            q.a2 = 0.0f;
            bypass_ = false;
            return;
        }

        Cascade items[kMaxCascades];
        int n = 0;
        auto add = [&]() -> Cascade& {
            if (n >= kMaxCascades) n = kMaxCascades - 1;
            Cascade& c = items[n++];
            c.t[0] = c.t[1] = c.t[2] = 0.0f;
            c.b[0] = c.b[1] = c.b[2] = 0.0f;
            return c;
        };

        const bool isLadder = (type == FT_BT_RLC_LADDERPASS || type == FT_BT_RLC_LADDERREJ ||
                               type == FT_BT_BWC_LADDERPASS || type == FT_BT_BWC_LADDERREJ ||
                               type == FT_BT_LRX_LADDERPASS);
        float freq2 = 1.0f;
        if (isLadder) {
            if (cfg.freq2 > 0.0f && cfg.freq > 0.0f) {
                if (!f2Valid_ || f2Freq_ != cfg.freq || f2Freq2_ != cfg.freq2 || f2Sr_ != sr) {
                    f2Cache_ = float(std::tan(cfg.freq * kPi / sr) / std::tan(cfg.freq2 * kPi / sr));
                    f2Freq_ = cfg.freq;
                    f2Freq2_ = cfg.freq2;
                    f2Sr_ = sr;
                    f2Valid_ = true;
                }
                freq2 = f2Cache_;
            }
        }

        int rtype = type;
        int slope = cfg.slope;
        float gain = cfg.gain;
        float quality = cfg.quality;

        // Map LRX onto two BWC passes (handled inside calcLrx)
        if (rtype >= FT_BT_LRX_LOPASS) {
            calcLrx(rtype, items, n, add, cfg.freq, freq2, gain, quality, slope);
        } else if (rtype >= FT_BT_BWC_LOPASS) {
            calcBwc(rtype, items, n, add, freq2, gain, quality, slope);
        } else if (rtype == FT_MT_RLC_ENVELOPE) {
            // Envelope boost MT: calc_rlc(FLT_BT_RLC_ENVELOPE) then matched transform
            calcRlc(FT_BT_RLC_ENVELOPE, items, n, add, freq2, gain, quality, slope);
        } else {
            calcRlc(rtype, items, n, add, freq2, gain, quality, slope);
        }

        if (n <= 0) return;

        if (type == FT_MT_RLC_ENVELOPE) {
            const double td = 2.0 * 3.14159265358979323846 / double(sr);
            const double f = double(cfg.freq);
            for (int i = 0; i < n; ++i) {
                double P[2][3];
                const float* polys[2] = {items[i].t, items[i].b};
                for (int k = 0; k < 2; ++k) {
                    const float* p = polys[k];
                    double P0, P1, P2;
                    if (p[2] == 0.0f) {
                        if (p[1] == 0.0f) {
                            P0 = p[0];
                            P1 = 0.0;
                            P2 = 0.0;
                        } else {
                            const double kk = double(p[1]) / f;
                            const double R = -double(p[0]) / kk;
                            P0 = kk;
                            P1 = -kk * std::exp(R * td);
                            P2 = 0.0;
                        }
                    } else {
                        const double kk = double(p[2]);
                        const double a = 1.0 / (f * f);
                        const double b = double(p[1]) / (f * double(p[2]));
                        const double c = double(p[0]) / double(p[2]);
                        const double D = b * b - 4.0 * a * c;
                        if (D >= 0.0) {
                            const double sq = std::sqrt(D);
                            const double R0 = (-b + sq) / (2.0 * a);
                            const double R1 = (-b - sq) / (2.0 * a);
                            P0 = kk;
                            P1 = -kk * (std::exp(R0 * td) + std::exp(R1 * td));
                            P2 = kk * std::exp((R0 + R1) * td);
                        } else {
                            const double R = -b / (2.0 * a);
                            const double K = std::sqrt(-D) / (2.0 * a);
                            P0 = kk;
                            P1 = -2.0 * kk * std::exp(R * td) * std::cos(K * td);
                            P2 = kk * std::exp(2.0 * R * td);
                        }
                    }
                    P[k][0] = P0;
                    P[k][1] = P1;
                    P[k][2] = P2;
                }
                // Normalization factor: match magnitude at w = pi*0.2*f/sr and digital/analog at 0.1
                double A[2], I[2];
                for (int k = 0; k < 2; ++k) {
                    const double w = 3.14159265358979323846 * 0.2 * f / double(sr);
                    const double cw = std::cos(w);
                    const double sw = std::sin(w);
                    const double c2w = std::cos(2.0 * w);
                    const double s2w = std::sin(2.0 * w);
                    const double re = P[k][0] * c2w + P[k][1] * cw + P[k][2];
                    const double im = P[k][0] * s2w + P[k][1] * sw;
                    A[k] = std::sqrt(re * re + im * im);
                    const double p0 = (k == 0) ? items[i].t[0] : items[i].b[0];
                    const double p1 = (k == 0) ? items[i].t[1] : items[i].b[1];
                    const double p2 = (k == 0) ? items[i].t[2] : items[i].b[2];
                    const double w2 = 0.1;
                    const double re2 = p0 - p2 * w2 * w2;
                    const double im2 = p1 * w2;
                    I[k] = std::sqrt(re2 * re2 + im2 * im2);
                }
                (void)A;
                (void)I;
                // The digital filter remains normalized at the bias point where P[1] (the denominator)
                // matches the original biquad gain. Use the LSP formula:
                // an = A(B)*I(T) / (A(T)*I(B)); then scale numerator by an, denominator by B0.
                // A/I are computed above for T and B at their 0.2*f point.
                const double AN = (A[1] * I[0]) / (A[0] * I[1]);
                const double Nn = 1.0 / P[1][0];
                Biquad& q = q_[i];
                q.b0 = float(P[0][0] * Nn * AN);
                q.b1 = float(P[0][1] * Nn * AN);
                q.b2 = float(P[0][2] * Nn * AN);
                q.a1 = float(-P[1][1] * Nn);
                q.a2 = float(-P[1][2] * Nn);
            }
        } else {
            if (!kfValid_ || kfFreq_ != cfg.freq || kfSr_ != sr) {
                kfCache_ = 1.0 / std::tan(double(cfg.freq) * 3.14159265358979323846 / double(sr));
                kfFreq_ = cfg.freq;
                kfSr_ = sr;
                kfValid_ = true;
            }
            const double kf = kfCache_;
            const double kf2 = kf * kf;
            for (int i = 0; i < n; ++i) {
                const Cascade& c = items[i];
                const double T0 = c.t[0], T1 = c.t[1] * kf, T2 = c.t[2] * kf2;
                const double B0 = c.b[0], B1 = c.b[1] * kf, B2 = c.b[2] * kf2;
                const double N = 1.0 / (B0 + B1 + B2);
                Biquad& q = q_[i];
                if (B2 != 0.0) {
                    q.b0 = float((T0 + T1 + T2) * N);
                    q.b1 = float(2.0 * (T0 - T2) * N);
                    q.b2 = float((T0 - T1 + T2) * N);
                    q.a1 = float(2.0 * (B2 - B0) * N);
                    q.a2 = float((B1 - B2 - B0) * N);
                } else {
                    q.b0 = float((T0 + T1) * N);
                    q.b1 = float((T0 - T1) * N);
                    q.b2 = 0.0f;
                    q.a1 = float((B1 - B0) * N);
                    q.a2 = 0.0f;
                }
            }
        }
        ncasc_ = n;
        bypass_ = false;
    }

    void reset() noexcept {
        for (int i = 0; i < kMaxCascades; ++i) q_[i].reset();
    }

    inline float process(float x) noexcept {
        if (bypass_) return x;
        for (int i = 0; i < ncasc_; ++i) x = q_[i].process(x);
        return x;
    }

    void process(float* out, const float* in, int n) noexcept {
        if (bypass_) {
            if (out != in) std::copy(in, in + n, out);
            return;
        }
        for (int i = 0; i < n; ++i) out[i] = process(in[i]);
    }

    bool bypass() const noexcept { return bypass_; }

private:
    template <typename AddFn>
    static void calcRlc(int type, Cascade* items, int& n, AddFn& add, float freq2, float gain, float quality, int slope) {
        (void)items;
        (void)n;
        switch (type) {
            case FT_BT_RLC_LOPASS: {
                const float k = 2.0f / (1.0f + quality);
                float g = gain;
                int i = slope;
                for (; i >= 2; i -= 2) {
                    Cascade& c = add();
                    c.t[0] = g;
                    c.b[0] = 1.0f;
                    c.b[1] = k;
                    c.b[2] = 1.0f;
                    g = 1.0f;
                }
                if (i) {
                    Cascade& c = add();
                    c.t[0] = g;
                    c.b[0] = 1.0f;
                    c.b[1] = 1.0f;
                }
                break;
            }
            case FT_BT_RLC_HIPASS: {
                const float k = 2.0f / (1.0f + quality);
                float g = gain;
                int i = slope;
                for (; i >= 2; i -= 2) {
                    Cascade& c = add();
                    c.t[2] = g;
                    c.b[0] = 1.0f;
                    c.b[1] = k;
                    c.b[2] = 1.0f;
                    g = 1.0f;
                }
                if (i) {
                    Cascade& c = add();
                    c.t[1] = g;
                    c.b[0] = 1.0f;
                    c.b[1] = 1.0f;
                }
                break;
            }
            case FT_BT_RLC_LOSHELF:
            case FT_BT_RLC_HISHELF: {
                const float sl = float(slope * 2);
                const float g = std::sqrt(gain);
                const float fg = std::exp(std::log(g) / sl);
                const float k = 2.0f / (1.0f + quality);
                for (int j = 0; j < slope; ++j) {
                    Cascade& c = add();
                    float* t = (type == FT_BT_RLC_LOSHELF) ? c.t : c.b;
                    float* b = (type == FT_BT_RLC_LOSHELF) ? c.b : c.t;
                    t[0] = fg;
                    t[1] = k;
                    t[2] = 1.0f / fg;
                    b[0] = 1.0f / fg;
                    b[1] = k;
                    b[2] = fg;
                    if (j == 0) {
                        c.t[0] *= g;
                        c.t[1] *= g;
                        c.t[2] *= g;
                    }
                }
                break;
            }
            case FT_BT_RLC_LADDERPASS:
            case FT_BT_RLC_LADDERREJ: {
                const float sl = float(slope * 2);
                const float gain1 = (type == FT_BT_RLC_LADDERREJ) ? std::sqrt(1.0f / gain) : std::sqrt(gain);
                const float gain2 = (type == FT_BT_RLC_LADDERREJ) ? std::sqrt(gain) : std::sqrt(1.0f / gain);
                const float fg1 = std::exp(std::log(gain1) / sl);
                const float fg2 = std::exp(std::log(gain2) / sl);
                const float kf = freq2;
                const float k = 2.0f / (1.0f + quality);
                for (int j = 0; j < slope; ++j) {
                    Cascade& c1 = add();
                    float* t = (type == FT_BT_RLC_LADDERREJ) ? c1.t : c1.b;
                    float* b = (type == FT_BT_RLC_LADDERREJ) ? c1.b : c1.t;
                    const float fg = (type == FT_BT_RLC_LADDERREJ) ? fg2 : fg1;
                    const float g = (type == FT_BT_RLC_LADDERREJ) ? gain2 : gain1;
                    t[0] = fg;
                    t[1] = k;
                    t[2] = 1.0f / fg;
                    b[0] = 1.0f / fg;
                    b[1] = k;
                    b[2] = fg;
                    if (j == 0) {
                        c1.t[0] *= g;
                        c1.t[1] *= g;
                        c1.t[2] *= g;
                    }
                    Cascade& c2 = add();
                    t = c2.b;
                    b = c2.t;
                    t[0] = fg2;
                    t[1] = 2.0f * kf / (1.0f + quality);
                    t[2] = kf * kf / fg2;
                    b[0] = 1.0f / fg2;
                    b[1] = 2.0f * kf / (1.0f + quality);
                    b[2] = fg2 * kf * kf;
                    if (j == 0) {
                        c2.t[0] *= gain2;
                        c2.t[1] *= gain2;
                        c2.t[2] *= gain2;
                    }
                }
                break;
            }
            case FT_BT_RLC_ALLPASS: {
                const float k = 2.0f / (1.0f + quality);
                float g = gain;
                int i = slope;
                for (; i >= 2; i -= 2) {
                    Cascade& c = add();
                    c.t[0] = g;
                    c.t[1] = -g * k;
                    c.t[2] = g;
                    c.b[0] = 1.0f;
                    c.b[1] = k;
                    c.b[2] = 1.0f;
                    g = 1.0f;
                }
                if (i) {
                    Cascade& c = add();
                    c.t[0] = g;
                    c.t[1] = -g;
                    c.b[0] = 1.0f;
                    c.b[1] = 1.0f;
                }
                break;
            }
            case FT_BT_RLC_ENVELOPE: {
                int sl = slope;
                int cj = 0;
                if (sl & 1) {
                    float k = 1.0f;
                    for (int i = 0; i < 3; ++i) {
                        Cascade& c = add();
                        c.t[0] = 1.0f;
                        c.t[1] = (1.0f + 0.25f) * k;
                        c.t[2] = 0.25f * k * k;
                        c.b[0] = 1.0f;
                        c.b[1] = (0.5f + 0.125f) * k;
                        c.b[2] = 0.5f * 0.125f * k * k;
                        k *= 0.0625f;
                        if (!(cj++)) {
                            c.t[0] *= gain;
                            c.t[1] *= gain;
                            c.t[2] *= gain;
                        }
                    }
                }
                sl >>= 1;
                for (int j = 0; j < sl; ++j) {
                    Cascade& c = add();
                    c.t[0] = (cj == 0) ? gain : 1.0f;
                    c.t[1] = (cj == 0) ? gain : 1.0f;
                    c.b[0] = 1.0f;
                    c.b[1] = 0.0005f;
                    ++cj;
                }
                break;
            }
            default:
                break;
        }
    }

    template <typename AddFn>
    static void calcBwc(int type, Cascade* items, int& n, AddFn& add, float freq2, float gain, float quality, int slope) {
        (void)items;
        (void)n;
        switch (type) {
            case FT_BT_BWC_LOPASS:
            case FT_BT_BWC_HIPASS: {
                const float k = 1.0f / (1.0f + quality);
                const int i = slope & 1;
                if (i) {
                    Cascade& c = add();
                    c.b[0] = 1.0f;
                    c.b[1] = 1.0f;
                    if (type == FT_BT_BWC_LOPASS) c.t[0] = gain;
                    else c.t[1] = gain;
                }
                for (int j = i; j < slope; j += 2) {
                    const float theta = ((j - i + 1) * kPiDiv2) / float(slope);
                    const float tsin = std::sin(theta);
                    const float tcos = std::sqrt(1.0f - tsin * tsin);
                    const float kf = tsin * tsin + k * k * tcos * tcos;
                    Cascade& c = add();
                    if (type == FT_BT_BWC_HIPASS) {
                        c.t[2] = (j == 0) ? gain : 1.0f;
                        c.b[0] = 1.0f / kf;
                        c.b[1] = 2.0f * k * tcos / kf;
                        c.b[2] = 1.0f;
                    } else {
                        c.t[0] = (j == 0) ? gain : 1.0f;
                        c.b[0] = 1.0f;
                        c.b[1] = 2.0f * k * tcos / kf;
                        c.b[2] = 1.0f / kf;
                    }
                }
                break;
            }
            case FT_BT_BWC_ALLPASS: {
                const float k = 1.0f / (1.0f + quality);
                const int i = slope & 1;
                if (i) {
                    Cascade& c = add();
                    c.t[0] = -gain;
                    c.t[1] = gain;
                    c.b[0] = 1.0f;
                    c.b[1] = 1.0f;
                }
                for (int j = i; j < slope; j += 2) {
                    const float theta = ((j - i + 1) * kPiDiv2) / float(slope);
                    const float tsin = std::sin(theta);
                    const float tcos = std::sqrt(1.0f - tsin * tsin);
                    const float kf = tsin * tsin + k * k * tcos * tcos;
                    Cascade& c = add();
                    c.t[0] = 1.0f;
                    c.t[1] = -2.0f * tcos;
                    c.t[2] = 1.0f;
                    c.b[0] = 1.0f / kf;
                    c.b[1] = 2.0f * k * tcos / kf;
                    c.b[2] = 1.0f;
                    if (j == 0) {
                        c.t[0] *= gain;
                        c.t[1] *= gain;
                        c.t[2] *= gain;
                    }
                }
                break;
            }
            case FT_BT_BWC_LOSHELF:
            case FT_BT_BWC_HISHELF: {
                const float g = std::sqrt(gain);
                const float fg = std::exp(std::log(g) / (2.0f * slope));
                const float k = 1.0f / (1.0f + quality * (1.0f - std::exp(2.0f - g - 1.0f / g)));
                for (int j = 0; j < slope; ++j) {
                    const float theta = ((2 * j + 1) * kPiDiv2) / (2.0f * slope);
                    const float tsin = std::sin(theta);
                    const float tcos = std::sqrt(1.0f - tsin * tsin);
                    const float kf = tsin * tsin + k * k * tcos * tcos;
                    Cascade& c = add();
                    float* t = (type == FT_BT_BWC_HISHELF) ? c.t : c.b;
                    float* b = (type == FT_BT_BWC_HISHELF) ? c.b : c.t;
                    t[0] = kf / fg;
                    t[1] = 2.0f * k * tcos;
                    t[2] = fg;
                    b[0] = fg;
                    b[1] = 2.0f * k * tcos;
                    b[2] = kf / fg;
                    if (j == 0) {
                        c.t[0] *= g;
                        c.t[1] *= g;
                        c.t[2] *= g;
                    }
                }
                break;
            }
            case FT_BT_BWC_LADDERPASS:
            case FT_BT_BWC_LADDERREJ: {
                const float sl = float(slope * 2);
                const float gain1 = (type == FT_BT_BWC_LADDERPASS) ? std::sqrt(gain) : std::sqrt(1.0f / gain);
                const float gain2 = (type == FT_BT_BWC_LADDERPASS) ? std::sqrt(1.0f / gain) : std::sqrt(gain);
                const float fg1 = std::exp(std::log(gain1) / (2.0f * slope));
                const float fg2 = std::exp(std::log(gain2) / (2.0f * slope));
                const float k1 = 1.0f / (1.0f + quality * (1.0f - std::exp(2.0f - gain1 - 1.0f / gain1)));
                const float k2 = 1.0f / (1.0f + quality * (1.0f - std::exp(2.0f - gain2 - 1.0f / gain2)));
                const float xf = freq2;
                const float xf2 = xf * xf;
                for (int j = 0; j < slope; ++j) {
                    const float theta = ((2 * j + 1) * kPiDiv2) / sl;
                    const float tsin = std::sin(theta);
                    const float tcos = std::sqrt(1.0f - tsin * tsin);
                    const float k = (type == FT_BT_BWC_LADDERPASS) ? k1 : k2;
                    const float fg = (type == FT_BT_BWC_LADDERPASS) ? fg1 : fg2;
                    const float g = (type == FT_BT_BWC_LADDERPASS) ? gain1 : gain2;
                    float kf = tsin * tsin + k * k * tcos * tcos;
                    Cascade& c1 = add();
                    float* t = (type == FT_BT_BWC_LADDERPASS) ? c1.t : c1.b;
                    float* b = (type == FT_BT_BWC_LADDERPASS) ? c1.b : c1.t;
                    t[0] = kf / fg;
                    t[1] = 2.0f * k * tcos;
                    t[2] = fg;
                    b[0] = fg;
                    b[1] = t[1];
                    b[2] = t[0];
                    if (j == 0) {
                        c1.t[0] *= g;
                        c1.t[1] *= g;
                        c1.t[2] *= g;
                    }
                    kf = tsin * tsin + k1 * k1 * tcos * tcos;
                    Cascade& c2 = add();
                    t = c2.b;
                    b = c2.t;
                    t[0] = kf / fg1;
                    t[1] = 2.0f * k1 * xf * tcos;
                    t[2] = fg1 * xf2;
                    b[0] = fg1;
                    b[1] = t[1];
                    b[2] = t[0] * xf2;
                    if (j == 0) {
                        c2.t[0] *= gain2;
                        c2.t[1] *= gain2;
                        c2.t[2] *= gain2;
                    }
                }
                break;
            }
            default:
                break;
        }
    }

    template <typename AddFn>
    static void calcLrx(int type, Cascade* items, int& n, AddFn& add, float freq, float freq2, float gain, float quality, int slope) {
        (void)freq;
        (void)items;
        (void)n;
        if (type == FT_BT_LRX_ALLPASS) {
            const float k = 1.0f / (1.0f + quality);
            const int i = slope * 2;
            const float piDi = kPi / float(i);
            for (int j = 0; j < i; j += 2) {
                const float theta = ((j + 1) * kPiDiv2) / float(i);
                const float tsin = std::sin(theta);
                const float tcos = k * std::sqrt(1.0f - tsin * tsin);
                const float rkf = 1.0f / (tsin * tsin + tcos * tcos);
                Cascade& c1 = add();
                Cascade& c2 = add();
                const float xeta1 = (j + 0.5f) * piDi;
                c1.t[0] = 1.0f;
                c1.t[1] = -2.0f * std::cos(xeta1);
                c1.t[2] = 1.0f;
                const float xeta2 = (j + 1.5f) * piDi;
                c2.t[0] = 1.0f;
                c2.t[1] = -2.0f * std::cos(xeta2);
                c2.t[2] = 1.0f;
                c1.b[0] = rkf;
                c1.b[1] = 2.0f * tcos * rkf;
                c1.b[2] = 1.0f;
                c2.b[0] = c1.b[0];
                c2.b[1] = c1.b[1];
                c2.b[2] = c1.b[2];
                if (j == 0) {
                    c1.t[0] *= gain;
                    c1.t[1] *= gain;
                    c1.t[2] *= gain;
                }
            }
            return;
        }
        int bwcType = FT_NONE;
        switch (type) {
            case FT_BT_LRX_LOPASS: bwcType = FT_BT_BWC_LOPASS; break;
            case FT_BT_LRX_HIPASS: bwcType = FT_BT_BWC_HIPASS; break;
            case FT_BT_LRX_LOSHELF: bwcType = FT_BT_BWC_LOSHELF; break;
            case FT_BT_LRX_HISHELF: bwcType = FT_BT_BWC_HISHELF; break;
            case FT_BT_LRX_LADDERPASS: bwcType = FT_BT_BWC_LADDERPASS; break;
            default: return;
        }
        const float g = std::sqrt(gain);
        calcBwc(bwcType, items, n, add, freq2, g, quality, slope * 2);
        calcBwc(bwcType, items, n, add, freq2, g, quality, slope * 2);
    }

    Biquad q_[kMaxCascades];
    int ncasc_ = 0;
    bool bypass_ = true;
    FilterParams cfg_;
    float sr_ = 48000.0f;
    double kfCache_ = 1.0;
    float kfFreq_ = -1.0f;
    float kfSr_ = -1.0f;
    bool kfValid_ = false;
    double f2Cache_ = 1.0;
    float f2Freq_ = -1.0f;
    float f2Freq2_ = -1.0f;
    float f2Sr_ = -1.0f;
    bool f2Valid_ = false;
};

}  // namespace mblsp
}  // namespace ee
