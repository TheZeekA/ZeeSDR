// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/auto_levels.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace zsr {

namespace {
constexpr size_t kMaxSamples = 16384;
constexpr double kFloorTau = 1.0, kPeakUpTau = 0.25, kPeakDownTau = 2.0;
double alpha(double dt, double tau) {
    if (!(dt > 0.0) || !std::isfinite(dt)) return 0.0;  // NaN, negative, zero or infinite dt: no step
    return 1.0 - std::exp(-dt / tau);
}

// p in [0,1] over s (finite-only, non-empty); reorders s.
float pctReorder(std::vector<float>& s, double p) {
    p = std::clamp(p, 0.0, 1.0);  // callers guarantee p is not NaN
    const double pos = p * static_cast<double>(s.size() - 1);
    const size_t lo = static_cast<size_t>(pos);
    const size_t hi = std::min(lo + 1, s.size() - 1);
    std::nth_element(s.begin(), s.begin() + static_cast<std::ptrdiff_t>(lo), s.end());
    const float a = s[lo];
    float b = a;
    if (hi != lo) b = *std::min_element(s.begin() + static_cast<std::ptrdiff_t>(hi), s.end());
    return static_cast<float>(a + (b - a) * (pos - static_cast<double>(lo)));
}
}  // namespace

float percentile(std::span<const float> v, double p, std::vector<float>& scratch) {
    scratch.clear();
    if (std::isnan(p)) return std::numeric_limits<float>::quiet_NaN();
    for (float x : v)
        if (std::isfinite(x)) scratch.push_back(x);
    if (scratch.empty()) return std::numeric_limits<float>::quiet_NaN();
    return pctReorder(scratch, p);
}

void AutoLevels::update(std::span<const float> bins, double dtSec) {
    if (bins.empty()) {
        lastCount_ = 0;
        return;
    }
    const size_t stride = (bins.size() + kMaxSamples - 1) / kMaxSamples;
    samples_.clear();
    for (size_t i = 0; i < bins.size(); i += stride)
        if (std::isfinite(bins[i])) samples_.push_back(bins[i]);
    lastCount_ = samples_.size();
    if (samples_.empty()) return;
    const double fl = pctReorder(samples_, 0.50);
    const double pk = pctReorder(samples_, 0.995);
    if (!valid_) {
        floor_ = fl;
        peak_ = pk;
        valid_ = true;
        return;
    }
    floor_ += (fl - floor_) * alpha(dtSec, kFloorTau);
    peak_ += (pk - peak_) * alpha(dtSec, pk > peak_ ? kPeakUpTau : kPeakDownTau);
}

Levels AutoLevels::levels() const {
    if (!valid_) return {-120.0f, -20.0f};
    const float mn = static_cast<float>(floor_ - 3.0);  // the noise sits at the dark end (final review item 6)
    return {mn, std::max(static_cast<float>(peak_ + 3.0), mn + 25.0f)};
}

void AutoLevels::reset() {
    valid_ = false;
    floor_ = peak_ = 0.0;
}

}  // namespace zsr
