// SPDX-License-Identifier: GPL-3.0-or-later
// Synthetic FFT scenes for pixel tests and goldens (R1, R26).
#pragma once
#include <cstdint>

#include "support/fake_ring.h"

namespace zsr_test {

constexpr double kSceneSpanHz = 2.048e6;
constexpr int64_t kSceneFirstTsNs = 1'000'000'000'000;  // row r has timestamp kSceneFirstTsNs + r * 50 ms
constexpr int64_t kSceneRowNs = 50'000'000;

// Writes rows firstRow .. firstRow + rows - 1 of scene A. The ring needs slotCount >= rows (FakeRing(bins, rows)),
// and the test drains (Offscreen::drain) before the measured frame.
// Noise noiseDb (default -100) + 6 (u - 0.5) dB, u from splitmix64 seeded with row * 1315423911 + bin. Carriers: -45 dB at +300 kHz
// (2 bins), -60 dB over 20 kHz at -500 kHz, -72 dB at +700 kHz (1 bin), and -55 dB drifting +1 bin per row from
// -200 kHz.
void feedSceneA(FakeRing& ring, int rows, uint32_t bins = 4096, double centerHz = 100e6, int firstRow = 0,
               float noiseDb = -100.0f);

// The bin of `bins` over kSceneSpanHz that contains offsetHz (relative to the centre), clamped to the band.
uint32_t sceneBin(double offsetHz, uint32_t bins);

}  // namespace zsr_test
