// SPDX-License-Identifier: GPL-3.0-or-later
// Phase 4c: the pass finder. A pass is one spell of a satellite above the observer's horizon (or above a minimum height).
// AOS ("acquisition of signal") is when it rises, LOS ("loss of signal") when it sets. Pure: the window is a parameter,
// no clock is read, nothing is kept between calls.
#pragma once
#include <functional>
#include <vector>
#include "frames.h"

namespace zeesdr::orbit {

constexpr double kMaxPassWindowHours = 72.0;
constexpr size_t kMaxPassesPerCall = 200;
// The coarse scan looks every 20 s, so a pass that is above the minimum height for less than 20 s in total (only possible
// when minElevation is near 0, at the very edge of visibility) can be missed. Passes of 20 s or more are always found.
constexpr double kPassScanStepSeconds = 20.0;

struct Pass {
    double aosUnix = 0, losUnix = 0, tcaUnix = 0;  // seconds since 1970 UTC (fractions kept)
    double maxElDeg = 0;
    double aosAzDeg = 0, losAzDeg = 0, tcaAzDeg = 0;
    bool inProgress = false;   // already above the minimum height at the start of the window (aos is then the window start)
    bool endsAtScanEnd = false;  // still above when the scan ended: losUnix is the end of the scan (about 45 minutes past the window), not a real set (a geostationary satellite)
    bool daylight = false;     // the Sun is above the observer's horizon at the time of the highest point
    double durationS() const { return losUnix - aosUnix; }
};

struct PassQuery {
    double fromUnix = 0;
    double hours = 24;            // clamped to 0..kMaxPassWindowHours
    double minElevationDeg = 0;   // the height that counts as above the horizon
    size_t maxPasses = kMaxPassesPerCall;
    // Optional: asked every few hundred propagations; true makes the scan stop and return what it has (the caller owns the
    // clock, this library has none). Used to bound the total work of a call.
    std::function<bool()> shouldStop;
};

struct PassResult {
    bool stopped = false;         // shouldStop asked for an early end
    bool tooOld = false;          // a time was out of range for the model (stale orbit data)
    std::vector<Pass> passes;     // sorted by AOS
    bool truncated = false;       // stopped at maxPasses
    bool propagationFailed = false;  // at least one time could not be computed (decayed or invalid orbit); those times count as below the horizon
};

// Passes that start within [from, from + hours]. A pass that is still going at the end of the window is followed to its
// end (up to 45 minutes further), so it is reported whole. A pass already in progress at `from` starts at `from`.
PassResult findPasses(const Satellite& sat, const Observer& obs, const PassQuery& q);

// Azimuth and elevation every `stepS` seconds from `fromUnix` to `toUnix` (at most `maxPoints` points). Points where
// the orbit cannot be computed are left out.
struct TrackPoint {
    double offsetS;
    double azDeg;
    double elDeg;
};
std::vector<TrackPoint> sampleTrack(const Satellite& sat, const Observer& obs, double fromUnix, double toUnix, double stepS, size_t maxPoints);

}  // namespace zeesdr::orbit
