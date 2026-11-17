// SPDX-License-Identifier: GPL-3.0-or-later
// Percentile-based automatic level tracking for the spectrum/waterfall (P9). Pure C++.
#pragma once
#include <cstddef>
#include <span>
#include <vector>

namespace zsr {

struct Levels {
    float minDb, maxDb;
};

// Percentile p in [0,1] with linear interpolation between order statistics. Non-finite values are ignored; no
// finite values -> NaN. scratch is caller-provided storage (reused to avoid allocation).
float percentile(std::span<const float> v, double p, std::vector<float>& scratch);

// p50 / p99.5 over the visible bins (<= 16384 strided samples). The floor is an EMA with tau 1.0 s; the peak rises
// with tau 0.25 s and falls with tau 2.0 s. min = floor - 3 dB, max = max(peak + 3 dB, min + 25 dB): the noise (the
// median) sits at the dark end of the palette and the 25 dB minimum range grows upward (final review ruling).
class AutoLevels {
public:
    void update(std::span<const float> visibleBins, double dtSec);
    Levels levels() const;
    bool valid() const { return valid_; }
    // Finite bins sampled by the last update() (<= 16384); for tests.
    size_t lastSampleCount() const { return lastCount_; }
    void reset();

private:
    bool valid_ = false;
    double floor_ = 0.0, peak_ = 0.0;
    size_t lastCount_ = 0;
    std::vector<float> samples_;
};

}  // namespace zsr
