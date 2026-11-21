// SPDX-License-Identifier: GPL-3.0-or-later
// ZeeSDR (Phase 4a Task 5): the VOR receiver's plain-language readouts, as pure functions.
//
// Signal naming (ruling M9): a VOR beacon sends a 30 Hz AM tone whose phase depends on the direction (the VARIABLE
// signal) and a 9960 Hz subcarrier frequency-modulated by 30 Hz with a fixed phase (the REFERENCE). The radial (the
// direction from the beacon to you) is how far the variable signal lags the reference. Upstream's decoder computes
// angle(AM30 * conj(FM30)) and negates it, so its bearing is that lag; Vor.SyntheticBeaconBearing pins this sign.
#pragma once
#include <cmath>
#include <cstdio>
#include <string>

namespace vor {

// Upstream's onBearing value (radians, [0, 2 pi)) as degrees in [0, 360).
inline double bearingDegrees(double radians) {
    double deg = radians * 180.0 / 3.14159265358979323846;
    deg = std::fmod(deg, 360.0);
    if (deg < 0) deg += 360.0;
    if (deg >= 360.0) deg = 0;
    return deg;
}

// The direction of the beacon from you (the opposite of the radial) as one of 8 words.
inline const char* beaconDirectionWord(double radialDeg) {
    static const char* const kWords[8] = { "north", "north-east", "east", "south-east", "south", "south-west", "west", "north-west" };
    double toBeacon = std::fmod(radialDeg + 180.0, 360.0);
    if (toBeacon < 0) toBeacon += 360.0;
    const int sector = static_cast<int>(std::floor((toBeacon + 22.5) / 45.0)) % 8;
    return kWords[sector];
}

// The radial rounded to 0.1 degree for the readout, 360.0 wrapped to 0 (second review M-3).
inline double roundedBearing(double deg) {
    double r = std::round(deg * 10.0) / 10.0;
    if (r >= 360.0) r -= 360.0;
    if (r < 0) r += 360.0;
    return r;
}

// "You are on the 135° radial (from magnetic north): the beacon is to your north-west." VOR radials are measured from
// magnetic north, so the direction words are magnetic too (second review M-2).
inline std::string receivingStatus(double radialDeg) {
    int deg = static_cast<int>(std::lround(radialDeg)) % 360;
    if (deg < 0) deg += 360;
    char buf[200];
    std::snprintf(buf, sizeof buf, "You are on the %d\xC2\xB0 radial (from magnetic north): the beacon is to your %s.", deg,
                  beaconDirectionWord(radialDeg));
    return buf;
}

// Receiving with hysteresis (second review M-1): lost below 40 %; found only after 2 readings in a row of 50 % or more
// (Phase 3c review: one lucky reading on dead air is not a beacon). goodRun = readings in a row at 50 % or more.
inline bool beaconHeard(bool wasHeard, double qualityPct, int goodRun) {
    return wasHeard ? qualityPct >= 40.0 : (qualityPct >= 50.0 && goodRun >= 2);
}

}  // namespace vor
