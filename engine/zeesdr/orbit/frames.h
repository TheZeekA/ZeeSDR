// SPDX-License-Identifier: GPL-3.0-or-later
// Phase 4c: from SGP4's TEME position to what a person on the ground sees. TEME to Earth-fixed through the sidereal
// angle (polar motion, nutation and the TEME/true-equator difference are ignored: tens of metres, far below the accuracy
// of a TLE), the observer on the WGS-84 ellipsoid, azimuth, elevation, range, range rate, Doppler, and a low-precision Sun.
#pragma once
#include "sgp4.h"
#include "time.h"

namespace zeesdr::orbit {

constexpr double kWgs84A = 6378.137;                 // km
constexpr double kWgs84F = 1.0 / 298.257223563;
constexpr double kEarthRotation = 7.2921158553e-5;   // rad/s (the value SGP4's sidereal time goes with)
constexpr double kSpeedOfLight = 299792.458;         // km/s

// A place on the Earth. Built once, then used for every look; holds nothing but numbers.
struct Observer {
    double latRad = 0, lonRad = 0, altKm = 0;
    double ecef[3] = {0, 0, 0};                      // km
    double sinLat = 0, cosLat = 1, sinLon = 0, cosLon = 1;
};
// Geodetic latitude and longitude in degrees, altitude in metres above the ellipsoid. Values are not range-checked here
// (the module does that); non-finite input gives a zero observer.
Observer makeObserver(double latDeg, double lonDeg, double altM);

// TEME to Earth-fixed at a sidereal angle (radians). The velocity is the one seen from the rotating Earth.
void temeToEcef(const double rTeme[3], const double vTeme[3], double gmst, double rEcef[3], double vEcef[3]);

struct LookAngles {
    double azDeg = 0;          // 0 = north, 90 = east, [0, 360)
    double elDeg = 0;          // above the horizon (negative = below)
    double rangeKm = 0;
    double rangeRateKmS = 0;   // positive = moving away
};
// From Earth-fixed satellite position and velocity.
LookAngles lookAngles(const Observer& o, const double rEcef[3], const double vEcef[3]);

// The shift to add to a downlink frequency: f * (-rangeRate / c). Zero when downlinkHz is 0.
double dopplerShiftHz(double downlinkHz, double rangeRateKmS);

// The satellite as seen by the observer at a time. Status is SGP4's.
SgpStatus lookAt(const Satellite& sat, const Observer& o, const JulianDate& when, LookAngles& out);

// Height of the Sun above the observer's horizon, degrees (low-precision Sun, about 0.01 degree: enough to say daylight
// or night; not for twilight timing).
double sunElevationDeg(const Observer& o, const JulianDate& when);

}  // namespace zeesdr::orbit
