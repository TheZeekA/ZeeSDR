// SPDX-License-Identifier: GPL-3.0-or-later
// Analogue SSTV (slow-scan television) mode tables, pinned as literals. ZeeSDR-own code, written for Phase 4b.
//
// Sources (public mode descriptions; no code was copied):
//  - Martin Bruchanov, OK2MNM, "Specifications of the SSTV modes" (the Robot 36, Martin M1, Scottie S1 and PD tables);
//  - J. L. Barber, N7CXI, "Proposal for SSTV Mode Specifications" (Dayton Hamvention 2000; the VIS code list);
//  - the mode timing tables published with the open-source slowrx receiver (cross-check of every number below);
//  - the PD modes' timings as published by their designer, Paul Turner (VK3EEJ), through the same tables.
// Tone map (all modes): 1200 Hz sync pulse, 1500 Hz black, 2300 Hz white, 1900 Hz leader and chroma centre. VIS
// header: 300 ms of 1900 Hz, a 10 ms break at 1200 Hz, 300 ms of 1900 Hz, then 30 ms bits: start 1200 Hz, seven data
// bits least significant first (1100 Hz = 1, 1300 Hz = 0), an even-parity bit, a 1200 Hz stop bit.
//
// A "unit" is what repeats: one line for Martin, Scottie and Robot 36, a pair of lines for PD. Times are milliseconds
// from the start of the unit. For Scottie the unit is placed by its sync pulse, which sits in the middle of the line
// (after green and blue, before red); the line start is the sync minus syncStartMs.
#pragma once
#include <cstdint>

namespace sstv {

constexpr double kSampleRate = 12000.0;  // audio rate the decoder works at
constexpr int kOutWidth = 640;            // the view's fixed width; 320-wide modes are doubled in both directions
constexpr int kOutMaxRows = 512;          // 256 lines doubled (and 496 for PD)

enum class Layout { RgbSequential, Pd, Robot36 };
enum class Chan : uint8_t { G, B, R, Y0, Cr, Cb, Y1, Y, Chroma };

struct Segment {
    Chan chan;
    double startMs, lenMs;
    int pixels;  // pixels across this segment
};

struct Mode {
    const char* name;
    int vis;
    Layout layout;
    int width, height;     // transmitted picture
    double unitMs;         // one unit (a line, or a line pair for PD)
    int linesPerUnit;
    double syncStartMs;    // the 1200 Hz sync pulse inside the unit
    double syncLenMs;
    int nSeg;
    Segment seg[4];
};

// Martin M1: sync 4.862, porch 0.572, then G, B, R of 146.432 ms each with 0.572 ms separators (VIS 44).
constexpr Mode kMartinM1 = { "Martin M1", 44, Layout::RgbSequential, 320, 256, 446.446, 1, 0.0, 4.862, 3,
    { { Chan::G, 4.862 + 0.572, 146.432, 320 },
      { Chan::B, 4.862 + 0.572 + 146.432 + 0.572, 146.432, 320 },
      { Chan::R, 4.862 + 0.572 + 2 * (146.432 + 0.572), 146.432, 320 } } };

// Scottie S1: separator 1.5, G 138.24, separator 1.5, B 138.24, sync 9.0, porch 1.5, R 138.24 (VIS 60).
constexpr Mode kScottieS1 = { "Scottie S1", 60, Layout::RgbSequential, 320, 256, 428.22, 1, 1.5 + 138.24 + 1.5 + 138.24, 9.0, 3,
    { { Chan::G, 1.5, 138.24, 320 },
      { Chan::B, 1.5 + 138.24 + 1.5, 138.24, 320 },
      { Chan::R, 1.5 + 138.24 + 1.5 + 138.24 + 9.0 + 1.5, 138.24, 320 } } };

// Robot 36 colour: sync 9.0, porch 3.0, Y 88 ms, separator 4.5 (1500 Hz before a R-Y line, 2300 Hz before a B-Y
// line), porch 1.5, then the chroma line of 44 ms for half the width (VIS 8). 150 ms a line.
constexpr Mode kRobot36 = { "Robot 36", 8, Layout::Robot36, 320, 240, 150.0, 1, 0.0, 9.0, 3,
    { { Chan::Y, 9.0 + 3.0, 88.0, 320 },
      { Chan::Chroma, 9.0 + 3.0 + 88.0 + 4.5 + 1.5, 44.0, 160 },
      { Chan::Chroma, 9.0 + 3.0 + 88.0, 4.5, 1 } } };  // the separator, read to learn which chroma this line carries

// PD120: sync 20, porch 2.08, then Y (odd line), R-Y, B-Y, Y (even line) of 121.6 ms each (VIS 95).
constexpr Mode kPd120 = { "PD120", 95, Layout::Pd, 640, 496, 20.0 + 2.08 + 4 * 121.6, 2, 0.0, 20.0, 4,
    { { Chan::Y0, 22.08, 121.6, 640 }, { Chan::Cr, 22.08 + 121.6, 121.6, 640 },
      { Chan::Cb, 22.08 + 2 * 121.6, 121.6, 640 }, { Chan::Y1, 22.08 + 3 * 121.6, 121.6, 640 } } };

// PD180: the same layout with 183.04 ms scans (VIS 97).
constexpr Mode kPd180 = { "PD180", 97, Layout::Pd, 640, 496, 20.0 + 2.08 + 4 * 183.04, 2, 0.0, 20.0, 4,
    { { Chan::Y0, 22.08, 183.04, 640 }, { Chan::Cr, 22.08 + 183.04, 183.04, 640 },
      { Chan::Cb, 22.08 + 2 * 183.04, 183.04, 640 }, { Chan::Y1, 22.08 + 3 * 183.04, 183.04, 640 } } };

constexpr const Mode* kModes[] = { &kRobot36, &kMartinM1, &kScottieS1, &kPd120, &kPd180 };
constexpr int kModeCount = 5;

inline const Mode* modeForVis(int vis) {
    for (const Mode* m : kModes)
        if (m->vis == vis) return m;
    return nullptr;
}

// Even parity over seven data bits: the parity bit makes the count of ones even.
inline int visParityBit(int vis) {
    int ones = 0;
    for (int i = 0; i < 7; i++) ones += (vis >> i) & 1;
    return ones & 1;
}

}  // namespace sstv
