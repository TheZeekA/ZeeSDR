// SPDX-License-Identifier: GPL-3.0-or-later
// Phase 4c: SGP4 (near-earth) and SDP4 (deep-space) orbit propagation from a TLE.
//
// Source note. Written for ZeeSDR from the published equations and constants of
//   - F. R. Hoots and R. L. Roehrich, "Spacetrack Report No. 3: Models for Propagation of NORAD Element Sets", 1980; and
//   - D. A. Vallado, P. Crawford, R. Hujsak and T. S. Kelso, "Revisiting Spacetrack Report #3", AIAA 2006-6753
//     (the improved corrections: GMST, the Lyddane choice, the low-inclination fixes, the error codes).
// No third-party source code was copied or consulted while writing it. The result is checked against the published
// verification vectors of that paper (test-data/orbit/, see its README and engine/tests/orbit_sgp4_test.cpp).
//
// WGS-72 constants are used, as the model requires. Position and velocity come out in the TEME frame (true equator, mean
// equinox of date), kilometres and kilometres per second. Pure functions on plain structs: no globals, no dynamic
// allocation, no exceptions, no clock. Every failure is a status, never a NaN.
#pragma once
#include "tle.h"
#include "time.h"

namespace zeesdr::orbit {


// Status codes: 1 to 6 are the published SGP4 error codes.
enum class SgpStatus : int {
    Ok = 0,
    EccentricityRange = 1,       // mean eccentricity >= 1 or < -0.001
    MeanMotionNotPositive = 2,   // mean motion less than zero
    PerturbedEccentricity = 3,   // perturbed eccentricity < 0 or > 1
    SemiLatusRectumNegative = 4,
    SubOrbital = 5,              // the epoch elements are sub-orbital
    Decayed = 6,                 // the satellite has decayed (radius below one Earth radius)
    TimeOutOfRange = 7,          // |t since epoch| beyond what the model is meaningful for (ZeeSDR limit)
    NotFinite = 8,               // a result was not finite (ZeeSDR guard: never returned as numbers)
    NotInitialised = 9,
};

const char* sgpStatusText(SgpStatus s);

// Everything SGP4 needs after initialisation (all radians and minutes unless noted).
struct Satellite {
    bool valid = false;            // sgp4Init succeeded
    SgpStatus initStatus = SgpStatus::NotInitialised;
    char method = 'n';             // 'n' near-earth, 'd' deep-space (period >= 225 minutes)
    int32_t catalogNumber = 0;
    // epoch
    double jdEpochWhole = 0, jdEpochFrac = 0;  // Julian date of the TLE epoch (UTC)
    double epochDays = 0;                      // days since 1950 Jan 1.0 (the model's own epoch variable)
    // mean elements at epoch
    double bstar = 0, ecco = 0, argpo = 0, inclo = 0, mo = 0, nodeo = 0;
    double no = 0;                 // Brouwer mean motion, rad/min
    double periodMin = 0;
    double gsto = 0;               // sidereal time at epoch
    // near-earth
    bool isimp = false;
    double aycof = 0, con41 = 0, cc1 = 0, cc4 = 0, cc5 = 0, d2 = 0, d3 = 0, d4 = 0, delmo = 0, eta = 0, argpdot = 0;
    double omgcof = 0, sinmao = 0, t2cof = 0, t3cof = 0, t4cof = 0, t5cof = 0, x1mth2 = 0, x7thm1 = 0, mdot = 0;
    double nodedot = 0, xlcof = 0, xmcof = 0, nodecf = 0;
    // deep-space
    int irez = 0;
    double d2201 = 0, d2211 = 0, d3210 = 0, d3222 = 0, d4410 = 0, d4422 = 0, d5220 = 0, d5232 = 0, d5421 = 0, d5433 = 0;
    double dedt = 0, del1 = 0, del2 = 0, del3 = 0, didt = 0, dmdt = 0, dnodt = 0, domdt = 0;
    double e3 = 0, ee2 = 0;
    double se2 = 0, se3 = 0, sgh2 = 0, sgh3 = 0, sgh4 = 0, sh2 = 0, sh3 = 0, si2 = 0, si3 = 0, sl2 = 0, sl3 = 0, sl4 = 0;
    double xfact = 0, xgh2 = 0, xgh3 = 0, xgh4 = 0, xh2 = 0, xh3 = 0, xi2 = 0, xi3 = 0, xl2 = 0, xl3 = 0, xl4 = 0;
    double xlamo = 0, zmol = 0, zmos = 0;
};

// The largest |time since epoch| (minutes) the propagator accepts (about 19 years: the published set goes to 1.8 million).
constexpr double kMaxTsinceMin = 1.0e7;
// Resonant deep-space orbits (irez != 0, such as geostationary and Molniya) integrate their resonance terms in 720-minute
// steps from the epoch on every call, so the cost grows with |t|. They are only meaningful for a short time anyway: beyond
// 60 days from the epoch the propagator returns TimeOutOfRange for them.
constexpr double kMaxResonantTsinceMin = 60.0 * 1440.0;

// Fills `sat` from a parsed TLE. False when the elements cannot start an orbit (sat.initStatus says why).
bool sgp4Init(const Tle& tle, Satellite& sat);
// Same, from raw elements (radians; no_kozai in rad/min), for tests that build orbits by hand.
bool sgp4InitElements(Satellite& sat, int32_t catalogNumber, const JulianDate& epoch, double bstar, double ecco, double argpo,
                      double inclo, double mo, double noKozai, double nodeo);

// Position (km) and velocity (km/s) in TEME at `tsinceMin` minutes after the epoch (negative = before).
SgpStatus sgp4Propagate(const Satellite& sat, double tsinceMin, double r[3], double v[3]);
// At an absolute time.
SgpStatus sgp4PropagateAt(const Satellite& sat, const JulianDate& when, double r[3], double v[3]);

}  // namespace zeesdr::orbit
