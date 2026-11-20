// SPDX-License-Identifier: GPL-3.0-or-later
// Synthetic dBFS spectra for the signal detector tests: exponential (chi-square 2) noise power per bin, optional
// flat-topped tones, a centre spike, an edge roll-off and a sloping floor. Deterministic for a seed.
#pragma once
#include <zeesdr/detect/signal_detector.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <random>
#include <vector>

namespace zeesdr::test {

struct Tone {
    double offsetHz;  // from the centre frequency
    double widthHz;
    float levelDb;  // above the noise floor (floorDb)
};

// One raw frame. `floorDb` is the noise floor the detector will measure on the averaged spectrum: the mean noise power
// is meanAboveFloorDb above it (synthAveraged works the offset out from its alpha). A tone adds power floorDb + levelDb
// (plus the slope at its centre) to the bins whose centres lie inside it (at least the nearest bin). Bin i is at
// centre - sampleRate/2 + i * binHz, so the centre is bin bins/2. dcSpike adds a bin of floorDb + 25 at the centre.
// rollOff fades the outer 2 % at each edge by up to 10 dB. slopeDb tilts the floor by that many dB from the first bin
// to the last (-slope/2 .. +slope/2).
inline std::vector<float> synthSpectrum(size_t bins, double sampleRate, float floorDb, const std::vector<Tone>& tones, uint32_t seed,
                                        bool dcSpike = false, bool rollOff = false, float slopeDb = 0, float meanAboveFloorDb = 3.6f) {
    std::mt19937 rng(seed);
    const double binHz = sampleRate / static_cast<double>(bins);
    std::vector<double> power(bins);
    for (size_t i = 0; i < bins; i++) {
        const double u = (static_cast<double>(rng()) + 0.5) / 4294967296.0;
        const double slope = bins > 1 ? slopeDb * (static_cast<double>(i) / static_cast<double>(bins - 1) - 0.5) : 0.0;
        power[i] = -std::log(u) * std::pow(10.0, (floorDb + meanAboveFloorDb + slope) / 10.0);
    }
    for (const Tone& t : tones) {
        const double lo = t.offsetHz - t.widthHz / 2, hi = t.offsetHz + t.widthHz / 2;
        const double slopeHere = slopeDb * (std::clamp(t.offsetHz / sampleRate + 0.5, 0.0, 1.0) - 0.5);
        const double p = std::pow(10.0, (floorDb + t.levelDb + slopeHere) / 10.0);
        const long mid = static_cast<long>(bins / 2);
        long a = static_cast<long>(std::ceil(lo / binHz)) + mid, b = static_cast<long>(std::floor(hi / binHz)) + mid;
        if (b < a) a = b = static_cast<long>(std::lround(t.offsetHz / binHz)) + mid;
        for (long i = std::max(a, 0L); i <= b && i < static_cast<long>(bins); i++) power[static_cast<size_t>(i)] += p;
    }
    if (dcSpike) power[bins / 2] += std::pow(10.0, (floorDb + 25.0f) / 10.0);
    if (rollOff) {
        const size_t edge = static_cast<size_t>(0.02 * static_cast<double>(bins));
        for (size_t k = 0; k < edge; k++) {
            const double fade = std::pow(10.0, -1.0 * (1.0 - static_cast<double>(k) / static_cast<double>(edge)));  // 0..-10 dB
            power[k] *= fade;
            power[bins - 1 - k] *= fade;
        }
    }
    std::vector<float> db(bins);
    for (size_t i = 0; i < bins; i++) db[i] = static_cast<float>(10.0 * std::log10(power[i]));
    return db;
}

// What the module's analysis sees: the spectrum after `frames` frames (new noise each, seeds seed..seed+frames-1)
// through the dB exponential average. One raw frame is far too noisy for an 8 dB threshold; alpha 0.1 (the module uses
// 0.3, whose noise leaves a few spurious regions per analysis that the tracker confirms away) keeps these tests exact.
// The averaged noise sits 2.5 dB (the dB-of-exponential bias) below its mean power and its 20th percentile 0.84 sigma
// lower still, sigma = 5.57 dB * sqrt(alpha / (2 - alpha)).
inline std::vector<float> synthAveraged(size_t bins, double sampleRate, float floorDb, const std::vector<Tone>& tones, uint32_t seed,
                                        int frames = 60, bool dcSpike = false, bool rollOff = false, float slopeDb = 0, float alpha = 0.1f) {
    const double sigma = 5.57 * std::sqrt(alpha / (2.0 - alpha));
    const float meanAbove = static_cast<float>(2.51 + 0.84 * sigma);
    zeesdr::detect::Averager avg;
    for (int f = 0; f < frames; f++)
        avg.add(synthSpectrum(bins, sampleRate, floorDb, tones, seed + static_cast<uint32_t>(f), dcSpike, rollOff, slopeDb, meanAbove),
                100e6, sampleRate, alpha);
    return std::vector<float>(avg.value().begin(), avg.value().end());
}

}  // namespace zeesdr::test
