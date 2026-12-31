// EasyEffects Android - Crystalizer DSP helpers.
//
// Self-contained, allocation-free-on-process primitives:
//   * in-place radix-2 complex FFT with precomputed twiddles
//   * windowed-sinc FIR kernel builder (upstream EasyEffects formula)
//   * uniform-partitioned overlap-save convolution, shared input spectrum
//     across all bands, two bands packed into one inverse FFT
//   * 2x half-band polyphase resampler (Kaiser windowed sinc, quality 0..10)
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>
#if defined(__ARM_NEON)
#include <arm_neon.h>
#endif

namespace ee::crystal {

struct Cpx {
    float re = 0.0F;
    float im = 0.0F;
};

inline Cpx cmul(const Cpx& a, const Cpx& b) noexcept {
    return {a.re * b.re - a.im * b.im, a.re * b.im + a.im * b.re};
}

class Fft {
public:
    void init(int n) {
        n_ = n;
        bitrev_.resize(static_cast<std::size_t>(n));
        int lg = 0;
        while ((1 << lg) < n) ++lg;
        for (int i = 0; i < n; ++i) {
            int rev = 0;
            int x = i;
            for (int b = 0; b < lg; ++b) {
                rev = (rev << 1) | (x & 1);
                x >>= 1;
            }
            bitrev_[static_cast<std::size_t>(i)] = rev;
        }
        tw_.resize(static_cast<std::size_t>(n / 2));
        for (int k = 0; k < n / 2; ++k) {
            const double ang = 2.0 * M_PI * static_cast<double>(k) / static_cast<double>(n);
            tw_[static_cast<std::size_t>(k)] = {static_cast<float>(std::cos(ang)),
                                                static_cast<float>(std::sin(ang))};
        }
    }

    int size() const noexcept { return n_; }

    void transform(Cpx* a, bool inverse) const noexcept {
        const int n = n_;
        std::vector<int> const& br = bitrev_;
        for (int i = 0; i < n; ++i) {
            const int j = br[static_cast<std::size_t>(i)];
            if (i < j) std::swap(a[i], a[j]);
        }
        for (int len = 2; len <= n; len <<= 1) {
            const int half = len >> 1;
            const int step = n / len;
            for (int i = 0; i < n; i += len) {
                int kidx = 0;
                for (int j = 0; j < half; ++j, kidx += step) {
                    const float wr = tw_[static_cast<std::size_t>(kidx)].re;
                    const float wi = inverse ? tw_[static_cast<std::size_t>(kidx)].im
                                             : -tw_[static_cast<std::size_t>(kidx)].im;
                    const Cpx u = a[i + j];
                    const Cpx v = a[i + j + half];
                    const float vr = v.re * wr - v.im * wi;
                    const float vi = v.re * wi + v.im * wr;
                    a[i + j] = {u.re + vr, u.im + vi};
                    a[i + j + half] = {u.re - vr, u.im - vi};
                }
            }
        }
        if (inverse) {
            const float inv = 1.0F / static_cast<float>(n);
            for (int i = 0; i < n; ++i) {
                a[i].re *= inv;
                a[i].im *= inv;
            }
        }
    }

private:
    int n_ = 0;
    std::vector<int> bitrev_;
    std::vector<Cpx> tw_;
};

// Upstream FirFilterBase kernel order: M = ceil(4 * rate / transition),
// rounded up to an even number. We cap the order to bound memory for extreme
// (sample rate, transition band) combinations.
inline int lowpassOrder(double rate, double transition) {
    const double b = transition / rate;
    int m = static_cast<int>(std::ceil(4.0 / b));
    if (m & 1) ++m;
    if (m < 2) m = 2;
    constexpr int kMaxOrder = 32768;
    if (m > kMaxOrder) m = kMaxOrder;
    return m;
}

// Windowed-sinc lowpass with Blackman window, unit DC gain. Mirrors
// FirFilterBase::create_lowpass_kernel but in double precision for a stable
// telescoping sum of the band kernels.
inline std::vector<double> makeLowpassKernel(double rate, double cutoff, int order) {
    const int m = order;
    std::vector<double> out(static_cast<std::size_t>(m + 1), 0.0);
    const double fc = cutoff / rate;
    const double half = 0.5 * static_cast<double>(m);
    double sum = 0.0;
    for (int n = 0; n <= m; ++n) {
        const double off = static_cast<double>(n) - half;
        double v;
        if (off == 0.0) {
            v = 2.0 * M_PI * fc;
        } else {
            v = std::sin(2.0 * M_PI * fc * off) / off;
        }
        const double w = 0.42 - 0.5 * std::cos(2.0 * M_PI * static_cast<double>(n) / static_cast<double>(m)) +
                         0.08 * std::cos(4.0 * M_PI * static_cast<double>(n) / static_cast<double>(m));
        v *= w;
        out[static_cast<std::size_t>(n)] = v;
        sum += v;
    }
    if (sum != 0.0) {
        for (double& v : out) v /= sum;
    }
    return out;
}

class PartitionedConvolver {
public:
    void configure(int bands, int channels, int blockSize, const std::vector<std::vector<float>>& kernels) {
        bands_ = bands;
        channels_ = channels;
        blockSize_ = blockSize;
        fftSize_ = 2 * blockSize;
        std::size_t maxLen = 0;
        for (const auto& k : kernels) maxLen = std::max(maxLen, k.size());
        blocks_ = static_cast<int>((maxLen + static_cast<std::size_t>(blockSize) - 1U) /
                                   static_cast<std::size_t>(blockSize));
        if (blocks_ < 1) blocks_ = 1;
        fft_.init(fftSize_);

        h_.assign(static_cast<std::size_t>((bands_+1)/2) * static_cast<std::size_t>(blocks_) *
                      static_cast<std::size_t>(fftSize_),
                  Cpx{0.0F, 0.0F});
        xHist_.assign(static_cast<std::size_t>(channels_) * static_cast<std::size_t>(blocks_) *
                          static_cast<std::size_t>(fftSize_),
                      Cpx{0.0F, 0.0F});
        scratch_.assign(static_cast<std::size_t>(fftSize_), Cpx{0.0F, 0.0F});
        tmpA_.assign(static_cast<std::size_t>(fftSize_), Cpx{0.0F, 0.0F});
        out_.assign(static_cast<std::size_t>(channels_) * static_cast<std::size_t>(bands_) *
                        static_cast<std::size_t>(blockSize_),
                    0.0F);

        // Pack adjacent real impulse responses before transforming. By linearity
        // X * (H0 + i H1) yields both outputs with one complex multiply per bin.
        for (int b = 0; b < bands_; b += 2) {
            const auto& kernel = kernels[static_cast<std::size_t>(b)];
            for (int p = 0; p < blocks_; ++p) {
                std::fill(scratch_.begin(), scratch_.end(), Cpx{0.0F, 0.0F});
                for (int i = 0; i < blockSize_; ++i) {
                    const std::size_t idx = static_cast<std::size_t>(p * blockSize_ + i);
                    if (idx < kernel.size()) {
                        scratch_[i].re = kernel[idx];
                    }
                    if (b + 1 < bands_ && idx < kernels[b + 1].size()) {
                        scratch_[i].im = kernels[b + 1][idx];
                    }
                }
                fft_.transform(scratch_.data(), false);
                const std::size_t base =
                    (static_cast<std::size_t>(b/2) * static_cast<std::size_t>(blocks_) + static_cast<std::size_t>(p)) *
                    static_cast<std::size_t>(fftSize_);
                std::memcpy(&h_[base], scratch_.data(), static_cast<std::size_t>(fftSize_) * sizeof(Cpx));
            }
        }
        curSlot_ = blocks_ - 1;
    }

    void reset() noexcept {
        std::fill(xHist_.begin(), xHist_.end(), Cpx{0.0F, 0.0F});
        curSlot_ = blocks_ - 1;
    }

    // `cur` and `prev` are arrays of `channels` pointers, each holding
    // `blockSize` samples (previous/current input block).
    void process(int channels, const float* const* cur, const float* const* prev) noexcept {
        channels = std::min(channels, channels_);
        const int n = fftSize_;
        const int bsz = blockSize_;
        const int nb = blocks_;
        const int bandCount = bands_;
        const int slot = (curSlot_ + 1) % nb;

        for (int c = 0; c < channels; ++c) {
            for (int i = 0; i < bsz; ++i) {
                scratch_[static_cast<std::size_t>(i)] = {prev[c][i], 0.0F};
                scratch_[static_cast<std::size_t>(bsz + i)] = {cur[c][i], 0.0F};
            }
            fft_.transform(scratch_.data(), false);
            const std::size_t base =
                (static_cast<std::size_t>(c) * static_cast<std::size_t>(nb) + static_cast<std::size_t>(slot)) *
                static_cast<std::size_t>(n);
            std::memcpy(&xHist_[base], scratch_.data(), static_cast<std::size_t>(n) * sizeof(Cpx));
        }

        for (int b0 = 0; b0 < bandCount; b0 += 2) {
            const int b1 = (b0 + 1 < bandCount) ? b0 + 1 : -1;
            for (int c = 0; c < channels; ++c) {
                const Cpx* h = h_.data() + (b0 / 2) * nb * n;
                for (int p = 0; p < nb; ++p, h += n) {
                    const int pos = slot >= p ? slot - p : slot - p + nb;
                    const Cpx* x = xHist_.data() + (c * nb + pos) * n;
                    if (!p) {
                        for (int k = 0; k < n; ++k) tmpA_[k] = cmul(x[k], h[k]);
                    } else {
                        for (int k = 0; k < n; ++k) {
                            const Cpx v = cmul(x[k], h[k]);
                            tmpA_[k].re += v.re;
                            tmpA_[k].im += v.im;
                        }
                    }
                }
                fft_.transform(tmpA_.data(), true);
                float* real = band(c, b0);
                for (int i = 0; i < bsz; ++i) real[i] = tmpA_[bsz + i].re;
                if (b1 >= 0) {
                    float* imag = band(c, b1);
                    for (int i = 0; i < bsz; ++i) imag[i] = tmpA_[bsz + i].im;
                }
            }
        }
        curSlot_ = slot;
    }

    float* band(int c, int b) noexcept {
        return &out_[(static_cast<std::size_t>(c) * static_cast<std::size_t>(bands_) + static_cast<std::size_t>(b)) *
                     static_cast<std::size_t>(blockSize_)];
    }
    const float* band(int c, int b) const noexcept {
        return &out_[(static_cast<std::size_t>(c) * static_cast<std::size_t>(bands_) + static_cast<std::size_t>(b)) *
                     static_cast<std::size_t>(blockSize_)];
    }

    int blockSize() const noexcept { return blockSize_; }
    int fftSize() const noexcept { return fftSize_; }

private:
    int bands_ = 0;
    int channels_ = 0;
    int blockSize_ = 0;
    int fftSize_ = 0;
    int blocks_ = 0;
    int curSlot_ = 0;
    Fft fft_;
    std::vector<Cpx> h_;
    std::vector<Cpx> xHist_;
    std::vector<Cpx> scratch_;
    std::vector<Cpx> tmpA_;
    std::vector<float> out_;
};

// 2x polyphase half-band resampler. Both directions use a Kaiser-windowed
// sinc lowpass centered at half the base sample rate (base Nyquist), with DC
// gain 2 for interpolation and 1 for decimation. With the order a multiple of
// 4 the even polyphase phase degenerates to a single unity tap, so the
// interpolation filter is an exact delay plus an odd-phase FIR.
class HalfbandResampler {
public:
    void configure(double baseRate, int quality) {
        quality = std::clamp(quality, 0, 10);
        const double fp = std::min(20000.0, 0.46 * baseRate);
        const double stop = baseRate - fp;
        double delta = stop - fp;
        if (delta < 1.0) delta = 1.0;
        // Quality 0..10 maps to roughly 60..140 dB stopband attenuation.
        const double att = 60.0 + 8.0 * static_cast<double>(quality);
        const double dw = 2.0 * M_PI * delta / (2.0 * baseRate);
        double nEst = (att - 7.95) / (2.285 * dw);
        int n = static_cast<int>(std::ceil(nEst));
        if (n < 8) n = 8;
        n = ((n + 3) / 4) * 4;  // multiple of four: order N, length N+1, Np=N/2 even
        if (n > 8192) n = 8192;
        nP_ = n / 2;
        upDelay_ = nP_ / 2;

        double beta;
        if (att > 50.0) {
            beta = 0.1102 * (att - 8.7);
        } else if (att >= 21.0) {
            beta = 0.5842 * std::pow(att - 21.0, 0.4) + 0.07886 * (att - 21.0);
        } else {
            beta = 0.0;
        }
        const double denom = besselI0(beta);

        upOdd_.assign(static_cast<std::size_t>(nP_), 0.0F);
        downOdd_.assign(static_cast<std::size_t>(nP_), 0.0F);
        for (int j = 0; j < nP_; ++j) {
            const int k = 2 * j + 1;
            const double m = static_cast<double>(k) - 0.5 * static_cast<double>(n);
            const double x = 0.5 * m;
            const double sinc = (std::fabs(x) < 1.0e-12) ? 1.0 : std::sin(M_PI * x) / (M_PI * x);
            const double val = 0.5 * sinc;
            const double ratio = 2.0 * static_cast<double>(k) / static_cast<double>(n) - 1.0;
            double arg = 1.0 - ratio * ratio;
            if (arg < 0.0) arg = 0.0;
            const double w = besselI0(beta * std::sqrt(arg)) / denom;
            downOdd_[static_cast<std::size_t>(j)] = static_cast<float>(val * w);
            upOdd_[static_cast<std::size_t>(j)] = static_cast<float>(2.0 * val * w);
        }

        // Mirror the ring to make the entire FIR history contiguous.
        // Only the odd decimation phase needs a full dot product.
        upHist_.assign(2 * nP_, 0);
        downHist_.assign(2 * nP_, 0);
        evenHist_.assign(upDelay_ + 1, 0);
        upPos_ = downPos_ = evenPos_ = 0;
    }

    void reset() noexcept {
        std::fill(upHist_.begin(), upHist_.end(), 0);
        std::fill(downHist_.begin(), downHist_.end(), 0);
        std::fill(evenHist_.begin(), evenHist_.end(), 0);
        upPos_ = downPos_ = evenPos_ = 0;
    }

    static float dot(const float* x, const float* h, int n) noexcept {
        int j = 0;
        float sum = 0;
#if defined(__ARM_NEON)
        float32x4_t v = vdupq_n_f32(0);
        for (; j + 4 <= n; j += 4)
            v = vmlaq_f32(v, vld1q_f32(x + j), vld1q_f32(h + j));
        const float32x2_t pair = vadd_f32(vget_low_f32(v), vget_high_f32(v));
        sum = vget_lane_f32(pair, 0) + vget_lane_f32(pair, 1);
#else
        float a = 0, b = 0, c = 0, d = 0;
        for (; j + 4 <= n; j += 4) {
            a += x[j] * h[j]; b += x[j+1] * h[j+1];
            c += x[j+2] * h[j+2]; d += x[j+3] * h[j+3];
        }
        sum = (a + c) + (b + d);
#endif
        for (; j < n; ++j) sum += x[j] * h[j];
        return sum;
    }

    void upSample(float x, float& even, float& odd) noexcept {
        if (--upPos_ < 0) upPos_ = nP_ - 1;
        upHist_[upPos_] = upHist_[upPos_ + nP_] = x;
        even = upHist_[upPos_ + upDelay_];
        odd = dot(upHist_.data() + upPos_, upOdd_.data(), nP_);
    }

    float downSample(float yEven, float yOdd) noexcept {
        // Decimate at even indices: the most recent odd sample is from
        // the preceding pair, so consume the history before inserting yOdd.
        const float s = dot(downHist_.data() + downPos_, downOdd_.data(), nP_);
        if (--downPos_ < 0) downPos_ = nP_ - 1;
        downHist_[downPos_] = downHist_[downPos_ + nP_] = yOdd;
        evenHist_[evenPos_] = yEven;
        if (++evenPos_ > upDelay_) evenPos_ = 0;
        return 0.5F * evenHist_[evenPos_] + s;
    }

    // Total base-rate sample delay of upsampler + downsampler.
    int baseLatency() const noexcept { return nP_; }

private:
    static int nextPow2(int v) {
        int p = 1;
        while (p < v) p <<= 1;
        return p;
    }

    static double besselI0(double x) {
        double sum = 1.0;
        double term = 1.0;
        const double y = 0.25 * x * x;
        for (int k = 1; k < 64; ++k) {
            term *= y / (static_cast<double>(k) * static_cast<double>(k));
            sum += term;
            if (term < sum * 1.0e-16) break;
        }
        return sum;
    }

    int nP_ = 0;
    int upDelay_ = 0;
    int upPos_ = 0, downPos_ = 0, evenPos_ = 0;
    std::vector<float> evenHist_;
    std::vector<float> upOdd_;
    std::vector<float> downOdd_;
    std::vector<float> upHist_;
    std::vector<float> downHist_;
};

}  // namespace ee::crystal
