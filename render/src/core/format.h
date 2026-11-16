// SPDX-License-Identifier: GPL-3.0-or-later
// Axis ticks and the text formats used by the overlay. Pure C++.
#pragma once
#include <string>
#include <string_view>
#include <vector>

namespace zsr {

struct Tick {
    double value;
    std::string label;
};
// Absolute-frequency ticks over [lowAbsHz, highAbsHz]: step from {1,2,5}*10^k Hz, the smallest whose pixel
// spacing is >= minSpacingPx. Labels are MHz with max(0, ceil(-log10(step / 1e6))) decimals.
std::vector<Tick> frequencyTicks(double lowAbsHz, double highAbsHz, double widthPx, double minSpacingPx);
// The same into `out` (cleared first; its capacity and the labels' buffers are reused).
void frequencyTicks(double lowAbsHz, double highAbsHz, double widthPx, double minSpacingPx, std::vector<Tick>& out);
// Steps {1,2,5,10,20} dB (the largest if none is wide enough).
std::vector<Tick> dbTicks(double minDb, double maxDb, double heightPx, double minSpacingPx);
void dbTicks(double minDb, double maxDb, double heightPx, double minSpacingPx, std::vector<Tick>& out);
// Smallest of {1,2,5,10,15,30,60,120,300,600} s with interval / secondsPerPx >= minSpacingPx.
double timeTickIntervalSec(double secondsPerPx, double minSpacingPx);

std::string formatChipFrequency(double hz);  // "100.300 MHz"; "145.012 500 MHz" if not a multiple of 1 kHz
std::string formatBandwidth(double hz);      // "500 Hz", "12.5 kHz", "200 kHz", "2.4 MHz"
// MHz at 10^ceil(log10(hzPerPx)) Hz resolution, decimals grouped in threes like the chip.
std::string formatReadoutFrequency(double hz, double hzPerPx);
std::string formatSecondsAgo(double s);  // "0.4 s ago", "12 s ago", "2 min 05 s ago"
// "LABEL <middle dot> 100.300 MHz <middle dot> 200 kHz" (U+00B7 separators); an empty label is omitted.
std::string formatChip(std::string_view label, double absHz, double bwHz);

}  // namespace zsr
