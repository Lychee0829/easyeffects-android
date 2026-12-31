// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "ee/dsp.h"

namespace ee {
// Butterworth pole pairs; LR is two cascaded identical Butterworth filters.
// RLC and direct-form APO use the specified Q. Odd modes use matched poles.
inline Biquad passSection(FilterShape shape, double sr, double freq, double q,
                          int mode, int stages, int section) {
    if (mode >= 2 && mode <= 5) {
        const double theta = (2 * (section % stages) + 1) * kPi / (4 * stages);
        q = 0.5 / std::cos(theta);
    }
    if (mode != 1 && mode != 3 && mode != 5)
        return designBiquad(shape, sr, freq, q, 0);
    // Map the normalized analog roots through z=exp(sT). Handle real poles
    // separately to avoid cancellation in the overdamped case.
    const double w = 2 * kPi * std::clamp(freq / sr, 0.0001, 0.49);
    const double d = 0.5 / q;
    const double r = std::exp(-w * d);
    const double a1 = d <= 1 ? -2*r*std::cos(w*std::sqrt(1-d*d))
                             : -2*r*std::cosh(w*std::sqrt(d*d-1));
    const double a2 = r*r;
    Biquad f;
    f.a1 = static_cast<float>(a1);
    f.a2 = static_cast<float>(a2);
    if (shape == FilterShape::HighPass) {
        f.b0 = f.b2 = static_cast<float>((1-a1+a2)/4);
        f.b1 = -2*f.b0;
    } else {
        f.b0 = static_cast<float>(1+a1+a2);
        f.b1 = f.b2 = 0;
    }
    return f;
}
inline int passCount(int mode, int stages) {
    return (mode == 4 || mode == 5) ? 2 * stages : stages;
}
} // namespace ee
