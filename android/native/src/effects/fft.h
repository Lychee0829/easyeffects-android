// Minimal radix-2 FFT used by the convolver and crystalizer.
#pragma once

#include <cmath>
#include <vector>

namespace ee {

inline void fftInPlace(std::vector<float>& re, std::vector<float>& im, bool inverse) {
    const int n = static_cast<int>(re.size());
    // bit reversal
    for (int i = 1, j = 0; i < n; ++i) {
        int bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) {
            std::swap(re[i], re[j]);
            std::swap(im[i], im[j]);
        }
    }
    for (int len = 2; len <= n; len <<= 1) {
        const double ang = 2.0 * M_PI / len * (inverse ? 1.0 : -1.0);
        const float wlenR = static_cast<float>(std::cos(ang));
        const float wlenI = static_cast<float>(std::sin(ang));
        for (int i = 0; i < n; i += len) {
            float wr = 1.0F, wi = 0.0F;
            for (int j = 0; j < len / 2; ++j) {
                const int u = i + j;
                const int v = i + j + len / 2;
                const float vr = re[v] * wr - im[v] * wi;
                const float vi = re[v] * wi + im[v] * wr;
                re[v] = re[u] - vr;
                im[v] = im[u] - vi;
                re[u] += vr;
                im[u] += vi;
                const float nwr = wr * wlenR - wi * wlenI;
                wi = wr * wlenI + wi * wlenR;
                wr = nwr;
            }
        }
    }
    if (inverse) {
        const float inv = 1.0F / static_cast<float>(n);
        for (int i = 0; i < n; ++i) {
            re[i] *= inv;
            im[i] *= inv;
        }
    }
}

}  // namespace ee
