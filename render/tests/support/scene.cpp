// SPDX-License-Identifier: GPL-3.0-or-later
#include "support/scene.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace zsr_test {

namespace {

uint64_t splitmix64(uint64_t x) {
    x += 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}

double unit(uint64_t seed) { return static_cast<double>(splitmix64(seed) >> 11) * (1.0 / 9007199254740992.0); }

}  // namespace

uint32_t sceneBin(double offsetHz, uint32_t bins) {
    const double binHz = kSceneSpanHz / bins;
    const double i = std::floor((offsetHz + kSceneSpanHz / 2) / binHz);
    return static_cast<uint32_t>(std::clamp(i, 0.0, static_cast<double>(bins - 1)));
}

void feedSceneA(FakeRing& ring, int rows, uint32_t bins, double centerHz, int firstRow, float noiseDb) {
    std::vector<float> data(bins);
    const uint32_t c300 = sceneBin(300e3, bins);
    const uint32_t b500lo = sceneBin(-510e3, bins), b500hi = sceneBin(-490e3, bins);
    const uint32_t c700 = sceneBin(700e3, bins);
    const uint32_t drift0 = sceneBin(-200e3, bins);
    for (int row = firstRow; row < firstRow + rows; ++row) {
        for (uint32_t b = 0; b < bins; ++b) {
            const uint64_t seed = static_cast<uint64_t>(row) * 1315423911ull + b;
            data[b] = static_cast<float>(noiseDb + 6.0 * (unit(seed) - 0.5));
        }
        data[c300] = -45.0f;
        if (c300 + 1 < bins) data[c300 + 1] = -45.0f;
        for (uint32_t b = b500lo; b < b500hi; ++b) data[b] = -60.0f;  // [-510 kHz, -490 kHz)
        data[c700] = -72.0f;
        data[std::min<uint32_t>(drift0 + static_cast<uint32_t>(row), bins - 1)] = -55.0f;
        ring.write(data, centerHz, kSceneSpanHz, kSceneFirstTsNs + static_cast<int64_t>(row) * kSceneRowNs);
    }
}

}  // namespace zsr_test
