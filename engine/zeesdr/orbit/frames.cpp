// SPDX-License-Identifier: GPL-3.0-or-later
#include "frames.h"
#include <cmath>

namespace zeesdr::orbit {

Observer makeObserver(double latDeg, double lonDeg, double altM) {
    Observer o;
    if (!std::isfinite(latDeg) || !std::isfinite(lonDeg) || !std::isfinite(altM)) return o;
    o.latRad = latDeg * kDeg2Rad;
    o.lonRad = lonDeg * kDeg2Rad;
    o.altKm = altM / 1000.0;
    o.sinLat = std::sin(o.latRad);
    o.cosLat = std::cos(o.latRad);
    o.sinLon = std::sin(o.lonRad);
    o.cosLon = std::cos(o.lonRad);
    const double e2 = kWgs84F * (2.0 - kWgs84F);
    const double n = kWgs84A / std::sqrt(1.0 - e2 * o.sinLat * o.sinLat);
    o.ecef[0] = (n + o.altKm) * o.cosLat * o.cosLon;
    o.ecef[1] = (n + o.altKm) * o.cosLat * o.sinLon;
    o.ecef[2] = (n * (1.0 - e2) + o.altKm) * o.sinLat;
    return o;
}

void temeToEcef(const double r[3], const double v[3], double gmst, double re[3], double ve[3]) {
    const double c = std::cos(gmst), s = std::sin(gmst);
    re[0] = c * r[0] + s * r[1];
    re[1] = -s * r[0] + c * r[1];
    re[2] = r[2];
    // velocity seen from the rotating Earth: rotate, then subtract omega x r (omega along +z)
    ve[0] = c * v[0] + s * v[1] + kEarthRotation * re[1];
    ve[1] = -s * v[0] + c * v[1] - kEarthRotation * re[0];
    ve[2] = v[2];
}

LookAngles lookAngles(const Observer& o, const double r[3], const double v[3]) {
    const double dx = r[0] - o.ecef[0], dy = r[1] - o.ecef[1], dz = r[2] - o.ecef[2];
    // south, east, zenith components of the range vector
    const double south = o.sinLat * o.cosLon * dx + o.sinLat * o.sinLon * dy - o.cosLat * dz;
    const double east = -o.sinLon * dx + o.cosLon * dy;
    const double zenith = o.cosLat * o.cosLon * dx + o.cosLat * o.sinLon * dy + o.sinLat * dz;
    LookAngles l;
    l.rangeKm = std::sqrt(dx * dx + dy * dy + dz * dz);
    double sinEl = l.rangeKm > 0 ? zenith / l.rangeKm : 0.0;
    sinEl = sinEl > 1.0 ? 1.0 : (sinEl < -1.0 ? -1.0 : sinEl);
    l.elDeg = std::asin(sinEl) * kRad2Deg;
    double az = std::atan2(east, -south) * kRad2Deg;
    if (az < 0) az += 360.0;
    if (az >= 360.0) az -= 360.0;
    l.azDeg = az;
    // The observer is fixed in the Earth-fixed frame, so the relative velocity is the satellite's Earth-fixed velocity
    l.rangeRateKmS = l.rangeKm > 0 ? (dx * v[0] + dy * v[1] + dz * v[2]) / l.rangeKm : 0.0;
    return l;
}

double dopplerShiftHz(double downlinkHz, double rangeRateKmS) {
    if (downlinkHz == 0.0 || !std::isfinite(downlinkHz) || !std::isfinite(rangeRateKmS)) return 0.0;
    return downlinkHz * (-rangeRateKmS / kSpeedOfLight);
}

SgpStatus lookAt(const Satellite& sat, const Observer& o, const JulianDate& when, LookAngles& out) {
    double r[3], v[3];
    const SgpStatus st = sgp4PropagateAt(sat, when, r, v);
    if (st != SgpStatus::Ok) return st;
    double re[3], ve[3];
    temeToEcef(r, v, gmstRad(when.total()), re, ve);
    out = lookAngles(o, re, ve);
    return SgpStatus::Ok;
}

double sunElevationDeg(const Observer& o, const JulianDate& when) {
    // Low-precision solar coordinates (the Astronomical Almanac's short series, about 0.01 degree)
    const double n = (when.whole - 2451545.0) + when.frac;
    double L = std::fmod(280.460 + 0.9856474 * n, 360.0);
    double g = std::fmod(357.528 + 0.9856003 * n, 360.0);
    if (L < 0) L += 360.0;
    if (g < 0) g += 360.0;
    const double gr = g * kDeg2Rad;
    const double lam = (L + 1.915 * std::sin(gr) + 0.020 * std::sin(2.0 * gr)) * kDeg2Rad;
    const double eps = (23.439 - 0.0000004 * n) * kDeg2Rad;
    // unit vector toward the Sun in the equatorial frame of date
    const double sx = std::cos(lam), sy = std::cos(eps) * std::sin(lam), sz = std::sin(eps) * std::sin(lam);
    const double th = gmstRad(when.total());
    const double ex = std::cos(th) * sx + std::sin(th) * sy;
    const double ey = -std::sin(th) * sx + std::cos(th) * sy;
    const double up = o.cosLat * o.cosLon * ex + o.cosLat * o.sinLon * ey + o.sinLat * sz;
    return std::asin(up > 1.0 ? 1.0 : (up < -1.0 ? -1.0 : up)) * kRad2Deg;
}

}  // namespace zeesdr::orbit
