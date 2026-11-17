// SPDX-License-Identifier: GPL-3.0-or-later
// The renderer's timebase: QueryPerformanceCounter converted to ns exactly like the engine's FFT ring timestamps.
#pragma once
#include <cstdint>
#include <climits>

namespace zsr {

// (counter / freq) * 1e9 + (counter % freq) * 1e9 / freq, as engine/zeesdr/fft/fft_ring.cpp nowNs() (R39).
// Evaluated in unsigned arithmetic so a huge counter wraps like the engine's does instead of being undefined.
int64_t qpcToNs(int64_t counter, int64_t freq);
int64_t qpcNowNs();

// a - b saturated to [INT64_MIN, INT64_MAX]. Ring timestamps are untrusted (final review item 9): their differences
// never overflow.
inline int64_t satSubNs(int64_t a, int64_t b) {
    if (b < 0 && a > INT64_MAX + b) return INT64_MAX;
    if (b > 0 && a < INT64_MIN + b) return INT64_MIN;
    return a - b;
}

}  // namespace zsr
