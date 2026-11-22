// SPDX-License-Identifier: GPL-3.0-or-later
#include "passes.h"
#include <algorithm>
#include <cmath>

namespace zeesdr::orbit {

namespace {

struct Sampler {
    const Satellite& sat;
    const Observer& obs;
    bool failed = false;
    bool tooOld = false;
    bool stopped = false;
    const std::function<bool()>* stopFn = nullptr;
    unsigned evals = 0;
    // Elevation at a Unix time; a time that cannot be computed counts as far below the horizon.
    double el(double unixT, LookAngles* out = nullptr) {
        LookAngles l;
        if (stopFn && *stopFn && (++evals & 255u) == 0 && (*stopFn)()) stopped = true;
        if (stopped) return -90.0;
        const SgpStatus st = lookAt(sat, obs, julianFromUnix(unixT), l);
        if (st != SgpStatus::Ok) {
            failed = true;
            if (st == SgpStatus::TimeOutOfRange) tooOld = true;
            return -90.0;
        }
        if (out) *out = l;
        return l.elDeg;
    }
    double az(double unixT) {
        LookAngles l;
        el(unixT, &l);
        return l.azDeg;
    }
};

// The time in (lo, hi) where the elevation crosses `minEl`, to one second or better. `loAbove` says which side lo is on.
double bisectCrossing(Sampler& s, double lo, double hi, double minEl, bool loAbove) {
    for (int i = 0; i < 40 && hi - lo > 0.5; i++) {
        const double mid = 0.5 * (lo + hi);
        const bool above = s.el(mid) >= minEl;
        if (above == loAbove) lo = mid;
        else hi = mid;
    }
    return 0.5 * (lo + hi);
}

// Time of the highest point in [lo, hi], by golden-section search (the elevation of a pass has one peak).
double goldenPeak(Sampler& s, double lo, double hi) {
    constexpr double phi = 0.6180339887498949;
    double a = lo, b = hi;
    double c = b - phi * (b - a), d = a + phi * (b - a);
    double fc = s.el(c), fd = s.el(d);
    for (int i = 0; i < 60 && b - a > 0.05; i++) {
        if (fc > fd) {
            b = d;
            d = c;
            fd = fc;
            c = b - phi * (b - a);
            fc = s.el(c);
        }
        else {
            a = c;
            c = d;
            fc = fd;
            d = a + phi * (b - a);
            fd = s.el(d);
        }
    }
    return 0.5 * (a + b);
}

}  // namespace

PassResult findPasses(const Satellite& sat, const Observer& obs, const PassQuery& q) {
    PassResult res;
    if (!sat.valid || !std::isfinite(q.fromUnix) || !std::isfinite(q.hours) || !std::isfinite(q.minElevationDeg)) {
        res.propagationFailed = !sat.valid;
        return res;
    }
    Sampler s{sat, obs};
    s.stopFn = &q.shouldStop;
    const double hours = std::clamp(q.hours, 0.0, kMaxPassWindowHours);
    const double t0 = q.fromUnix;
    const double tEnd = t0 + hours * 3600.0;
    const double tHard = tEnd + 45.0 * 60.0;  // a pass that began inside the window is followed to its end
    const double minEl = q.minElevationDeg;
    const size_t cap = std::min(q.maxPasses, kMaxPassesPerCall);
    const double step = kPassScanStepSeconds;

    double t = t0;
    double e = s.el(t);
    if (s.tooOld) {  // the orbit data is too old even for the first moment: nothing to scan
        res.propagationFailed = true;
        res.tooOld = true;
        return res;
    }
    bool above = e >= minEl;
    bool inProgress = above;
    double aos = t0;
    double bestT = t0, bestEl = e;  // the highest sample of the current pass
    auto finish = [&](double los) {
        Pass p;
        p.aosUnix = aos;
        p.losUnix = los;
        p.inProgress = inProgress;
        const double lo = std::max(aos, bestT - step), hi = std::min(los, bestT + step);
        double tca = hi > lo ? goldenPeak(s, lo, hi) : bestT;
        // the highest of the refined point and the best sample (a peak right at an end of the pass)
        const double eT = s.el(tca);
        if (bestEl > eT) {
            tca = bestT;
        }
        LookAngles l;
        p.maxElDeg = s.el(tca, &l);
        p.tcaUnix = tca;
        p.tcaAzDeg = l.azDeg;
        p.aosAzDeg = s.az(aos);
        p.losAzDeg = s.az(los);
        p.daylight = sunElevationDeg(obs, julianFromUnix(tca)) > 0.0;
        res.passes.push_back(p);
    };
    while (true) {
        const double tn = t + step;
        if (tn > tHard) break;
        if (!above && t >= tEnd) break;  // nothing new may start after the window
        const double en = s.el(tn);
        if (s.stopped) break;
        if (!above && en >= minEl) {
            // a rise between t and tn (only a rise before the window's end starts a pass)
            if (t < tEnd) {
                aos = bisectCrossing(s, t, tn, minEl, false);
                above = true;
                inProgress = false;
                bestT = tn;
                bestEl = en;
            }
        }
        else if (above && en < minEl) {
            const double los = bisectCrossing(s, t, tn, minEl, true);
            finish(los);
            above = false;
            if (res.passes.size() >= cap) {
                res.truncated = true;
                break;
            }
        }
        else if (above && en > bestEl) {
            bestEl = en;
            bestT = tn;
        }
        t = tn;
        e = en;
    }
    res.stopped = s.stopped;
    res.tooOld = s.tooOld;
    if (above && !res.truncated && !s.stopped) {
        // still above when the scan ended (only the hard stop 45 minutes past the window can do this): close it there
        finish(t);
        res.passes.back().endsAtScanEnd = true;
    }
    res.propagationFailed = s.failed;
    return res;
}

std::vector<TrackPoint> sampleTrack(const Satellite& sat, const Observer& obs, double fromUnix, double toUnix, double stepS, size_t maxPoints) {
    std::vector<TrackPoint> pts;
    if (!sat.valid || !std::isfinite(fromUnix) || !std::isfinite(toUnix) || !(stepS > 0) || toUnix < fromUnix) return pts;
    for (size_t i = 0; i < maxPoints; i++) {
        const double off = static_cast<double>(i) * stepS;
        if (fromUnix + off > toUnix + 1e-9) break;
        LookAngles l;
        if (lookAt(sat, obs, julianFromUnix(fromUnix + off), l) == SgpStatus::Ok) pts.push_back({off, l.azDeg, l.elDeg});
    }
    return pts;
}

}  // namespace zeesdr::orbit
