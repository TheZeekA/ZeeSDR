// SPDX-License-Identifier: GPL-3.0-or-later
// ZeeSDR: the noise helpers shared by the scanner and the signal detector. They moved here unchanged from the
// scanner's scan_logic.h (Phase 5a Task 1, ruling I9); scan_logic.h pulls them in with `using`. Header-only and
// inline: no engine, no threads.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <span>
#include <vector>

namespace zeesdr::detect {

// The 20th percentile of the bins: the noise floor, which signals covering up to 80 % of the view do not raise. NaN
// when there are no bins.
inline float noiseFloor(std::span<const float> bins) {
    if (bins.empty()) return std::numeric_limits<float>::quiet_NaN();
    std::vector<float> v(bins.begin(), bins.end());
    const size_t k = v.size() / 5;
    std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(k), v.end());
    return v[k];
}

// The level the strongest of `bins` noise-only bins typically reaches, from the noise floor (20th percentile). FFT
// noise power per bin is close to exponentially distributed: its 20th percentile is -ln(0.8) = 0.223 times the mean and
// the largest of N bins about ln(N) times the mean. So the peak sits 10*log10(ln(N) / 0.223) dB above the floor (15 dB
// for 1000 bins). Automatic level = this + margin, so the peak search does not stop on plain noise.
inline float expectedNoisePeak(float floorDb, size_t bins) {
    const double n = std::max<double>(static_cast<double>(bins), 2.0);
    return floorDb + static_cast<float>(10.0 * std::log10(std::log(n) / 0.2231435513));
}

}  // namespace zeesdr::detect
