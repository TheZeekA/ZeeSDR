// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace zeesdr::meter {

// Port of ImGui::WaterFall::calculateVFOSignalInfo (core/src/gui/widgets/waterfall.cpp at the pinned commit), on one
// FFT frame instead of the waterfall's raw FFT line:
//   fftDb             `bins` dBFS values covering the band [-spanHz/2, +spanHz/2] (bin 0 = lowest frequency)
//   vfoCenterOffsetHz centre of the VFO passband relative to the band centre (tuning::centerOffsetOf, NOT the VFO's
//                     reference-point offset)
//   vfoBandwidthHz    passband width
// strengthDbfs = maximum over the passband; snrDb = strengthDbfs - mean of the side bands (one bandwidth on each side
// beyond the passband edges, minus the passband).
// Upstream index math is kept (double -> int truncation, integer bins/2), with two fixes (ZeeSDR preflight P7):
//  - the passband bounds are inclusive indices: they are clamped to [0, bins-1] (upstream clamps to bins and reads
//    fftLine[bins] when the VFO reaches the upper band edge); the side-band bounds are exclusive and stay in [0, bins];
//  - no side bins (the band too narrow) returns false; upstream divides by zero;
// and false when the passband lies entirely outside the band (its lower edge >= +span/2 or upper edge <= -span/2).
// Also false for a null frame, bins == 0, a non-positive/non-finite span or non-finite VFO geometry. On false the
// outputs are left untouched.
inline bool vfoSignalInfo(const float* fftDb, uint32_t bins, double spanHz, double vfoCenterOffsetHz,
                          double vfoBandwidthHz, float& strengthDbfs, float& snrDb) {
    if (fftDb == nullptr || bins == 0) { return false; }
    if (!std::isfinite(spanHz) || spanHz <= 0 || !std::isfinite(vfoCenterOffsetHz) || !std::isfinite(vfoBandwidthHz)) {
        return false;
    }
    const int size = (int)bins;
    const int half = size / 2;
    // Upstream: std::clamp<int>(((f / (wholeBandwidth / 2.0)) * (double)(rawFFTSize / 2)) + (rawFFTSize / 2), 0, hi).
    // Clamped as a double first (a huge offset must not overflow the int conversion); the truncation is the same.
    auto index = [&](double f, int hi) {
        const double x = ((f / (spanHz / 2.0)) * (double)half) + half;
        return (int)std::clamp(x, 0.0, (double)hi);
    };
    const double vfoMinSizeFreq = vfoCenterOffsetHz - vfoBandwidthHz;
    const double vfoMinFreq = vfoCenterOffsetHz - (vfoBandwidthHz / 2.0);
    const double vfoMaxFreq = vfoCenterOffsetHz + (vfoBandwidthHz / 2.0);
    const double vfoMaxSizeFreq = vfoCenterOffsetHz + vfoBandwidthHz;
    // Ruling (fix round 1): a passband entirely outside the band cannot be measured; the clamps would otherwise turn
    // the band edge bins into a bogus passband and side band.
    if (vfoMinFreq >= spanHz / 2.0 || vfoMaxFreq <= -spanHz / 2.0) { return false; }
    const int vfoMinSideOffset = index(vfoMinSizeFreq, size);  // first left side bin
    const int vfoMinOffset = index(vfoMinFreq, size - 1);      // inclusive
    const int vfoMaxOffset = index(vfoMaxFreq, size - 1);      // inclusive
    const int vfoMaxSideOffset = index(vfoMaxSizeFreq, size);  // exclusive

    double avg = 0;
    float max = -INFINITY;
    int avgCount = 0;

    // Left average
    for (int i = vfoMinSideOffset; i < vfoMinOffset; i++) {
        avg += fftDb[i];
        avgCount++;
    }
    // Right average
    for (int i = vfoMaxOffset + 1; i < vfoMaxSideOffset; i++) {
        avg += fftDb[i];
        avgCount++;
    }
    if (avgCount == 0) { return false; }
    avg /= (double)avgCount;

    // Max
    for (int i = vfoMinOffset; i <= vfoMaxOffset; i++) {
        if (fftDb[i] > max) { max = fftDb[i]; }
    }

    strengthDbfs = max;
    snrDb = (float)(max - avg);
    return true;
}

}  // namespace zeesdr::meter
