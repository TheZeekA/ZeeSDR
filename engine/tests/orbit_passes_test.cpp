// SPDX-License-Identifier: GPL-3.0-or-later
// Phase 4c Task 2: frames, look angles, Doppler, the Sun and the pass finder (engine/zeesdr/orbit), tested on synthetic
// satellites on analytic orbits. The satellite is an equatorial, circular orbit built from a hand-made TLE; its
// closed-form geometry is worked out here from first principles (vectors written out in the test, not by the library's
// own helpers) and compared with what the library computes. No clock, no network, no files.
#include <gtest/gtest.h>
#include <zeesdr/orbit/frames.h>
#include <zeesdr/orbit/passes.h>
#include <algorithm>
#include <cmath>
#include <chrono>
#include <cstdio>
#include <limits>
#include <string>

using namespace zeesdr::orbit;

namespace {

std::string checksummed(std::string body68) {
    int sum = 0;
    for (char c : body68) {
        if (c >= '0' && c <= '9') sum += c - '0';
        else if (c == '-') sum += 1;
    }
    return body68 + static_cast<char>('0' + sum % 10);
}

// A strictly formatted TLE for a hand-made orbit (no drag). Angles in degrees, motion in revolutions per day.
void makeTle(int cat, int yy, double day, double incl, double raan, const char* ecc7, double argp, double ma, double revPerDay, std::string& l1, std::string& l2) {
    char b1[100], b2[100];
    std::snprintf(b1, sizeof b1, "1 %05dU 26001A   %02d%012.8f  .00000000  00000-0  00000-0 0 %4d", cat, yy, day, 1);
    std::snprintf(b2, sizeof b2, "2 %05d %8.4f %8.4f %s %8.4f %8.4f %11.8f%5d", cat, incl, raan, ecc7, argp, ma, revPerDay, 1);
    l1 = checksummed(b1);
    l2 = checksummed(b2);
}

constexpr int kYear = 2026;
constexpr double kEpochDay = 100.0;  // 10 April 2026 00:00 UTC

double epochUnix() { return unixFromJulian(julianFromYearDay(kYear, kEpochDay)); }

// An equatorial circular orbit at about 900 km (14 revolutions a day)
Satellite equatorialSat(double revPerDay = 14.0, double incl = 0.0) {
    std::string l1, l2;
    makeTle(90001, 26, kEpochDay, incl, 0.0, "0000000", 0.0, 0.0, revPerDay, l1, l2);
    Tle t;
    EXPECT_EQ(parseTle(l1, l2, "", t), TleError::Ok) << l1 << "\n" << l2;
    Satellite s;
    EXPECT_TRUE(sgp4Init(t, s));
    return s;
}

struct Geo {
    double r;       // orbit radius (km)
    double omegaO;  // inertial angular rate (rad/s)
};
// Radius and angular rate of the circular orbit as the propagator reports them at a time
Geo geoAt(const Satellite& s, double unixT) {
    double r[3], v[3];
    EXPECT_EQ(sgp4PropagateAt(s, julianFromUnix(unixT), r, v), SgpStatus::Ok);
    const double rr = std::sqrt(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]);
    const double hx = r[1] * v[2] - r[2] * v[1], hy = r[2] * v[0] - r[0] * v[2], hz = r[0] * v[1] - r[1] * v[0];
    return {rr, std::sqrt(hx * hx + hy * hy + hz * hz) / (rr * rr)};
}

PassResult passesFor(const Satellite& s, const Observer& o, double from, double hours, double minEl) {
    PassQuery q;
    q.fromUnix = from;
    q.hours = hours;
    q.minElevationDeg = minEl;
    return findPasses(s, o, q);
}

}  // namespace

// ---------------------------------------------------------------------------------------------------------------------
// Frames and look angles on hand-built vectors

TEST(Look, EquatorialOverheadIsNinetyDegrees) {
    const Observer o = makeObserver(0.0, 0.0, 0.0);
    // the observer's own position is (a, 0, 0); a satellite 500 km straight above it
    const double r[3] = {kWgs84A + 500.0, 0.0, 0.0}, v[3] = {0.0, 0.0, 0.0};
    LookAngles l = lookAngles(o, r, v);
    EXPECT_NEAR(l.elDeg, 90.0, 1e-9);
    EXPECT_NEAR(l.rangeKm, 500.0, 1e-9);
    EXPECT_NEAR(l.rangeRateKmS, 0.0, 1e-12);
    // 1000 km to the north, east, south, west at the same height: azimuths 0, 90, 180, 270 and the same elevation
    const double north[3] = {kWgs84A, 0.0, 1000.0}, east[3] = {kWgs84A, 1000.0, 0.0}, south[3] = {kWgs84A, 0.0, -1000.0}, west[3] = {kWgs84A, -1000.0, 0.0};
    EXPECT_NEAR(lookAngles(o, north, v).azDeg, 0.0, 1e-9);
    EXPECT_NEAR(lookAngles(o, east, v).azDeg, 90.0, 1e-9);
    EXPECT_NEAR(lookAngles(o, south, v).azDeg, 180.0, 1e-9);
    EXPECT_NEAR(lookAngles(o, west, v).azDeg, 270.0, 1e-9);
    EXPECT_NEAR(lookAngles(o, east, v).elDeg, 0.0, 1e-9) << "a point level with the observer along the surface normal is on the horizon";
    // below the horizon: the far side of the Earth
    const double far[3] = {-kWgs84A - 500.0, 0.0, 0.0};
    EXPECT_LT(lookAngles(o, far, v).elDeg, -80.0);
    // the same overhead satellite moving straight up at 3 km/s is receding at 3 km/s, and a hand-picked Doppler follows
    const double up[3] = {3.0, 0.0, 0.0};
    EXPECT_NEAR(lookAngles(o, r, up).rangeRateKmS, 3.0, 1e-12);
    // the observer at 45 degrees north sees a satellite straight above it (along the ellipsoid normal) at 90 degrees
    const Observer o45 = makeObserver(45.0, 30.0, 100.0);
    const double nrm[3] = {std::cos(45.0 * kDeg2Rad) * std::cos(30.0 * kDeg2Rad), std::cos(45.0 * kDeg2Rad) * std::sin(30.0 * kDeg2Rad), std::sin(45.0 * kDeg2Rad)};
    const double above[3] = {o45.ecef[0] + 700.0 * nrm[0], o45.ecef[1] + 700.0 * nrm[1], o45.ecef[2] + 700.0 * nrm[2]};
    l = lookAngles(o45, above, v);
    EXPECT_NEAR(l.elDeg, 90.0, 1e-9);
    EXPECT_NEAR(l.rangeKm, 700.0, 1e-9);
    // WGS-84 observer position: the equator at sea level is a, the pole is a(1 - f)
    EXPECT_NEAR(makeObserver(0, 123, 0).ecef[0] * std::cos(123 * kDeg2Rad) + makeObserver(0, 123, 0).ecef[1] * std::sin(123 * kDeg2Rad), kWgs84A, 1e-9);
    EXPECT_NEAR(makeObserver(90, 0, 0).ecef[2], kWgs84A * (1.0 - kWgs84F), 1e-9);
    // a bad observer is a zero observer, not a NaN one
    const Observer bad = makeObserver(std::nan(""), 0, 0);
    EXPECT_EQ(bad.ecef[0], 0.0);
}

TEST(Look, TemeToEcefRotatesAndSubtractsEarthRotation) {
    const double r[3] = {7000.0, 0.0, 100.0}, v[3] = {0.0, 0.0, 0.0};
    double re[3], ve[3];
    temeToEcef(r, v, 0.0, re, ve);
    EXPECT_DOUBLE_EQ(re[0], 7000.0);
    EXPECT_DOUBLE_EQ(re[2], 100.0);
    // a point at rest in space moves westward (negative y) as the Earth turns beneath it
    EXPECT_NEAR(ve[1], -kEarthRotation * 7000.0, 1e-12);
    // a quarter turn of sidereal time: the inertial +x axis points to the Earth-fixed -y axis
    temeToEcef(r, v, kPi / 2.0, re, ve);
    EXPECT_NEAR(re[0], 0.0, 1e-9);
    EXPECT_NEAR(re[1], -7000.0, 1e-9);
}

TEST(Look, EquatorialPassOverheadAtTca) {
    const Satellite s = equatorialSat();
    ASSERT_TRUE(s.valid);
    const Observer o = makeObserver(0.0, 0.0, 0.0);
    const PassResult res = passesFor(s, o, epochUnix(), 6.0, 5.0);
    ASSERT_GE(res.passes.size(), 3u);
    for (const Pass& p : res.passes) {
        LookAngles l;
        ASSERT_EQ(lookAt(s, o, julianFromUnix(p.tcaUnix), l), SgpStatus::Ok);
        EXPECT_GT(l.elDeg, 89.8) << "directly overhead at the highest point";
        const Geo g = geoAt(s, p.tcaUnix);
        EXPECT_NEAR(l.rangeKm, g.r - kWgs84A, 3.0);
        EXPECT_NEAR(p.maxElDeg, l.elDeg, 1e-6);
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Pass finder

TEST(Passes, CircularEquatorialDurationMatchesClosedForm) {
    const Satellite s = equatorialSat();
    const Observer o = makeObserver(0.0, 0.0, 0.0);
    const double minEl = 10.0;
    const PassResult res = passesFor(s, o, epochUnix(), 24.0, minEl);
    ASSERT_GE(res.passes.size(), 11u) << "13 revolutions a day relative to the ground, all of them overhead";
    ASSERT_LE(res.passes.size(), 14u);
    int checked = 0;
    for (const Pass& p : res.passes) {
        if (p.inProgress) continue;
        const Geo g = geoAt(s, p.tcaUnix);
        const double omegaRel = g.omegaO - kEarthRotation;
        // geometry: elevation e at central angle psi satisfies cos(psi + e) = (Re / r) cos(e)
        const double e0 = minEl * kDeg2Rad;
        const double psi = std::acos(kWgs84A / g.r * std::cos(e0)) - e0;
        const double expected = 2.0 * psi / omegaRel;
        EXPECT_NEAR(p.durationS(), expected, 6.0) << "closed form " << expected << " s";
        EXPECT_NEAR(p.durationS(), expected, 0.01 * expected);
        EXPECT_NEAR(0.5 * (p.aosUnix + p.losUnix), p.tcaUnix, 6.0) << "symmetric about the highest point";
        // in the equatorial plane the satellite rises in the west and sets in the east
        EXPECT_NEAR(p.aosAzDeg, 270.0, 1.0);
        EXPECT_NEAR(p.losAzDeg, 90.0, 1.0);
        EXPECT_NEAR(p.maxElDeg, 90.0, 0.2);
        EXPECT_FALSE(p.inProgress);
        checked++;
    }
    EXPECT_GE(checked, 10);
    // sorted by AOS, no overlaps
    for (size_t i = 1; i < res.passes.size(); i++) EXPECT_GT(res.passes[i].aosUnix, res.passes[i - 1].losUnix);
    EXPECT_FALSE(res.propagationFailed);
    EXPECT_FALSE(res.truncated);
}

TEST(Passes, MaxElevationMatchesGeometry) {
    const Satellite s = equatorialSat();
    for (double lat : {10.0, 20.0}) {
        const Observer o = makeObserver(lat, 0.0, 0.0);
        const PassResult res = passesFor(s, o, epochUnix(), 24.0, 5.0);
        ASSERT_GE(res.passes.size(), 8u) << "latitude " << lat;
        // independent geometry: the satellite crosses the observer's meridian in the equatorial plane at (r, 0, 0)
        const double phi = lat * kDeg2Rad;
        const double e2 = kWgs84F * (2.0 - kWgs84F);
        const double n = kWgs84A / std::sqrt(1.0 - e2 * std::sin(phi) * std::sin(phi));
        const double ox = n * std::cos(phi), oz = n * (1.0 - e2) * std::sin(phi);
        const double upx = std::cos(phi), upz = std::sin(phi);
        for (const Pass& p : res.passes) {
            const Geo g = geoAt(s, p.tcaUnix);
            const double dx = g.r - ox, dz = -oz;
            const double expectedEl = std::asin((dx * upx + dz * upz) / std::sqrt(dx * dx + dz * dz)) * kRad2Deg;
            EXPECT_NEAR(p.maxElDeg, expectedEl, 0.1) << "latitude " << lat;
            EXPECT_GE(p.maxElDeg, 5.0);
        }
    }
}

TEST(Passes, InProgressClippedAndFlagged) {
    const Satellite s = equatorialSat();
    const Observer o = makeObserver(0.0, 0.0, 0.0);
    const PassResult base = passesFor(s, o, epochUnix(), 12.0, 10.0);
    ASSERT_GE(base.passes.size(), 4u);
    const Pass& ref = base.passes[2];
    EXPECT_FALSE(ref.inProgress);
    // start the window three minutes before the highest point of that pass: it is already going
    const double from = ref.tcaUnix - 180.0;
    ASSERT_GT(from, ref.aosUnix + 60.0);
    const PassResult res = passesFor(s, o, from, 3.0, 10.0);
    ASSERT_GE(res.passes.size(), 1u);
    const Pass& p = res.passes[0];
    EXPECT_TRUE(p.inProgress);
    EXPECT_DOUBLE_EQ(p.aosUnix, from) << "clipped to the start of the window";
    EXPECT_NEAR(p.losUnix, ref.losUnix, 1.5);
    EXPECT_NEAR(p.tcaUnix, ref.tcaUnix, 1.0);
    EXPECT_NEAR(p.aosAzDeg, 270.0, 15.0) << "the satellite is somewhere west of zenith, not at its horizon rise";
    for (size_t i = 1; i < res.passes.size(); i++) EXPECT_FALSE(res.passes[i].inProgress);
    // a window that ends mid-pass still reports the whole pass (followed to its end)
    const PassResult cut = passesFor(s, o, ref.aosUnix - 600.0, (ref.tcaUnix - (ref.aosUnix - 600.0)) / 3600.0, 10.0);
    ASSERT_GE(cut.passes.size(), 1u);
    EXPECT_NEAR(cut.passes.back().losUnix, ref.losUnix, 1.5);
}

TEST(Passes, NoPassBelowMinElevation) {
    const Satellite s = equatorialSat();
    // at 60 degrees north an equatorial satellite 900 km up is never above the horizon
    EXPECT_TRUE(passesFor(s, makeObserver(60.0, 0.0, 0.0), epochUnix(), 24.0, 0.0).passes.empty());
    // at 20 degrees north the best it gets is about 10 degrees: a 15 degree minimum finds nothing, a 5 degree minimum finds passes
    const Observer o20 = makeObserver(20.0, 0.0, 0.0);
    const PassResult low = passesFor(s, o20, epochUnix(), 24.0, 5.0);
    ASSERT_FALSE(low.passes.empty());
    double best = 0;
    for (const Pass& p : low.passes) best = std::max(best, p.maxElDeg);
    EXPECT_TRUE(passesFor(s, o20, epochUnix(), 24.0, best + 1.0).passes.empty());
    // every pass reaches at least the minimum, and the higher the minimum the shorter the pass
    const Observer o10 = makeObserver(10.0, 0.0, 0.0);
    const PassResult a = passesFor(s, o10, epochUnix(), 24.0, 5.0), b = passesFor(s, o10, epochUnix(), 24.0, 20.0);
    ASSERT_FALSE(a.passes.empty());
    ASSERT_FALSE(b.passes.empty());
    for (const Pass& p : b.passes) EXPECT_GE(p.maxElDeg, 20.0);
    EXPECT_LT(b.passes[1].durationS(), a.passes[1].durationS());
}

TEST(Passes, WindowCappedAt72Hours) {
    const Satellite s = equatorialSat();
    const Observer o = makeObserver(0.0, 0.0, 0.0);
    const double from = epochUnix();
    const PassResult capped = passesFor(s, o, from, 1000.0, 10.0);  // asks for 1000 hours
    const PassResult exact = passesFor(s, o, from, 72.0, 10.0);
    ASSERT_GE(exact.passes.size(), 30u);
    EXPECT_EQ(capped.passes.size(), exact.passes.size()) << "a request beyond 72 hours is cut to 72 hours";
    for (const Pass& p : capped.passes) EXPECT_LE(p.aosUnix, from + 72.0 * 3600.0);
    EXPECT_GT(capped.passes.back().aosUnix, from + 60.0 * 3600.0) << "and the window really reaches 72 hours";
    // non-finite or negative input gives nothing, quietly
    EXPECT_TRUE(passesFor(s, o, from, std::nan(""), 10.0).passes.empty());
    EXPECT_TRUE(passesFor(s, o, std::nan(""), 24.0, 10.0).passes.empty());
    EXPECT_TRUE(passesFor(s, o, from, -5.0, 10.0).passes.size() <= 1u);
    EXPECT_TRUE(passesFor(Satellite(), o, from, 24.0, 10.0).passes.empty()) << "an uninitialised satellite has no passes";
}

TEST(Passes, CapAt200) {
    static_assert(kMaxPassesPerCall == 200);
    static_assert(kMaxPassWindowHours == 72.0);
    const Satellite s = equatorialSat(16.0);
    const Observer o = makeObserver(0.0, 0.0, 0.0);
    PassQuery q;
    q.fromUnix = epochUnix();
    q.hours = 72.0;
    q.minElevationDeg = 5.0;
    q.maxPasses = 5;
    PassResult r = findPasses(s, o, q);
    EXPECT_EQ(r.passes.size(), 5u);
    EXPECT_TRUE(r.truncated);
    q.maxPasses = 100000;  // a larger cap than the library's is brought down to it
    r = findPasses(s, o, q);
    EXPECT_LE(r.passes.size(), kMaxPassesPerCall);
    EXPECT_GE(r.passes.size(), 40u);
    EXPECT_FALSE(r.truncated);
    // the track sampler is bounded too
    const auto pts = sampleTrack(s, o, q.fromUnix, q.fromUnix + 86400.0, 1.0, 720);
    EXPECT_EQ(pts.size(), 720u);
}

TEST(Passes, DecayedSatelliteYieldsNoPassesAndANote) {
    // an orbit that is already below the surface: init refuses it, and no pass is found
    Tle t;
    ASSERT_EQ(parseTle("1 28872U 05037B   05333.02012661  .25992681  00000-0  24476-3 0  1534",
                       "2 28872  96.4736 157.9986 0303955 244.0492 110.6523 16.46015938 10708", "", t),
              TleError::Ok);
    Satellite s;
    ASSERT_TRUE(sgp4Init(t, s));  // the epoch itself is fine
    const Observer o = makeObserver(-41.3, 174.8, 0.0);
    const double epochT = unixFromJulian(julianFromYearDay(2005, 333.02012661));
    // three days later it has long since decayed: the propagator fails, the finder reports it and finds no pass
    const PassResult r = passesFor(s, o, epochT + 3 * 86400.0, 24.0, 0.0);
    EXPECT_TRUE(r.passes.empty());
    EXPECT_TRUE(r.propagationFailed);
}

// ---------------------------------------------------------------------------------------------------------------------
// Doppler

TEST(Doppler, SignFlipsAtClosestApproach) {
    const Satellite s = equatorialSat();
    const Observer o = makeObserver(0.0, 0.0, 0.0);
    const PassResult res = passesFor(s, o, epochUnix(), 6.0, 5.0);
    ASSERT_GE(res.passes.size(), 2u);
    for (const Pass& p : res.passes) {
        LookAngles before, at, after;
        ASSERT_EQ(lookAt(s, o, julianFromUnix(p.tcaUnix - 90.0), before), SgpStatus::Ok);
        ASSERT_EQ(lookAt(s, o, julianFromUnix(p.tcaUnix), at), SgpStatus::Ok);
        ASSERT_EQ(lookAt(s, o, julianFromUnix(p.tcaUnix + 90.0), after), SgpStatus::Ok);
        EXPECT_LT(before.rangeRateKmS, -1.0) << "approaching";
        EXPECT_GT(after.rangeRateKmS, 1.0) << "receding";
        EXPECT_NEAR(at.rangeRateKmS, 0.0, 0.01);
        const double f = 145.8e6;
        EXPECT_GT(dopplerShiftHz(f, before.rangeRateKmS), 1000.0) << "approaching: higher frequency";
        EXPECT_LT(dopplerShiftHz(f, after.rangeRateKmS), -1000.0) << "receding: lower frequency";
        EXPECT_NEAR(dopplerShiftHz(f, at.rangeRateKmS), 0.0, 100.0);
        // by symmetry the two shifts are close to opposite
        EXPECT_NEAR(dopplerShiftHz(f, before.rangeRateKmS), -dopplerShiftHz(f, after.rangeRateKmS), 150.0);
    }
}

TEST(Doppler, MatchesNumericalDerivativeOfRange) {
    const Satellite s = equatorialSat();
    for (double lat : {0.0, 10.0}) {
        const Observer o = makeObserver(lat, 0.0, 0.0);
        const PassResult res = passesFor(s, o, epochUnix(), 4.0, 5.0);
        ASSERT_GE(res.passes.size(), 1u);
        const Pass& p = res.passes[0];
        for (double frac : {0.05, 0.25, 0.5, 0.75, 0.95}) {
            const double t = p.aosUnix + frac * (p.losUnix - p.aosUnix);
            LookAngles l, a, b;
            ASSERT_EQ(lookAt(s, o, julianFromUnix(t), l), SgpStatus::Ok);
            ASSERT_EQ(lookAt(s, o, julianFromUnix(t - 0.5), a), SgpStatus::Ok);
            ASSERT_EQ(lookAt(s, o, julianFromUnix(t + 0.5), b), SgpStatus::Ok);
            const double numeric = (b.rangeKm - a.rangeKm) / 1.0;
            EXPECT_NEAR(l.rangeRateKmS, numeric, 2e-4) << "lat " << lat << " at " << frac;
            // and the shift is that rate times f over c
            EXPECT_NEAR(dopplerShiftHz(437.8e6, l.rangeRateKmS), -437.8e6 * numeric / kSpeedOfLight, 437.8e6 * 2e-4 / kSpeedOfLight + 1e-6);
        }
    }
}

TEST(Doppler, ZeroDownlinkGivesZero) {
    EXPECT_EQ(dopplerShiftHz(0.0, -7.5), 0.0);
    EXPECT_EQ(dopplerShiftHz(0.0, 0.0), 0.0);
    EXPECT_NEAR(dopplerShiftHz(145.8e6, -7.5), 145.8e6 * 7.5 / kSpeedOfLight, 1e-6);
    EXPECT_NEAR(dopplerShiftHz(145.8e6, -7.5), 3647.52, 0.01);
    EXPECT_EQ(dopplerShiftHz(145.8e6, std::nan("")), 0.0);
    EXPECT_EQ(dopplerShiftHz(std::numeric_limits<double>::infinity(), -7.5), 0.0);
}

// ---------------------------------------------------------------------------------------------------------------------
// Sun

TEST(Sun, DaylightFlagMatchesKnownNoonAndMidnight) {
    int64_t t;
    auto el = [&](const Observer& o, const char* iso) {
        EXPECT_TRUE(parseIsoUtc(iso, t));
        return sunElevationDeg(o, julianFromUnix(static_cast<double>(t)));
    };
    const Observer eq = makeObserver(0.0, 0.0, 0.0);
    // March equinox: the Sun is overhead on the equator at solar noon (about 12:07 UTC at longitude 0) and far below at midnight
    EXPECT_GT(el(eq, "2026-03-20T12:07:00Z"), 85.0);
    EXPECT_LT(el(eq, "2026-03-20T00:07:00Z"), -85.0);
    // June solstice at 60 degrees north: noon altitude 90 - 60 + 23.44 = 53.4, the midnight Sun is still below the horizon (about -6.6)
    const Observer n60 = makeObserver(60.0, 0.0, 0.0);
    EXPECT_NEAR(el(n60, "2026-06-21T12:02:00Z"), 53.4, 0.5);
    EXPECT_NEAR(el(n60, "2026-06-21T00:02:00Z"), -6.6, 0.7);
    // December solstice in Wellington (longitude 174.78 East): solar noon is about 00:20 UTC, solar midnight about 12:20 UTC
    const Observer wlg = makeObserver(-41.29, 174.78, 0.0);
    EXPECT_GT(el(wlg, "2026-12-21T00:20:00Z"), 70.0);   // about 90 - 41.29 + 23.44 = 72.1
    EXPECT_NEAR(el(wlg, "2026-12-21T12:20:00Z"), -25.3, 1.0);  // local midnight: 41.29 + 23.44 - 90
    // the daylight flag of a pass is simply the Sun above the horizon at its highest point
    const Satellite s = equatorialSat();
    const Observer o = makeObserver(0.0, 0.0, 0.0);
    const PassResult res = passesFor(s, o, epochUnix(), 24.0, 10.0);
    int day = 0, night = 0;
    for (const Pass& p : res.passes) {
        const bool up = sunElevationDeg(o, julianFromUnix(p.tcaUnix)) > 0.0;
        EXPECT_EQ(p.daylight, up);
        (up ? day : night)++;
    }
    EXPECT_GT(day, 3);
    EXPECT_GT(night, 3) << "a full day has both daylight and night passes";
}

// ---------------------------------------------------------------------------------------------------------------------
// Resonant (geostationary-like) orbits: the resonance integrator restarts from the epoch on every call, so stale data is refused

// An equatorial observer under the satellite at a time (the longitude with the highest elevation, 1 degree steps)
Observer underSat(const Satellite& s, double unixT) {
    double best = -91.0, bestLon = 0.0;
    for (int lon = -180; lon < 180; lon++) {
        LookAngles l;
        if (lookAt(s, makeObserver(0.0, lon, 0.0), julianFromUnix(unixT), l) == SgpStatus::Ok && l.elDeg > best) {
            best = l.elDeg;
            bestLon = lon;
        }
    }
    return makeObserver(0.0, bestLon, 0.0);
}

TEST(Passes, StaleResonantOrbitReturnsQuicklyWithTooOld) {
    const Satellite geo = equatorialSat(1.0027, 0.1);
    ASSERT_EQ(geo.method, 'd');
    ASSERT_NE(geo.irez, 0) << "a one-revolution-a-day orbit is resonant";
    const Observer o = makeObserver(0.0, 0.0, 0.0);
    double r[3], v[3];
    EXPECT_EQ(sgp4Propagate(geo, 59.0 * 1440.0, r, v), SgpStatus::Ok);
    EXPECT_EQ(sgp4Propagate(geo, 61.0 * 1440.0, r, v), SgpStatus::TimeOutOfRange);
    EXPECT_EQ(sgp4Propagate(geo, -61.0 * 1440.0, r, v), SgpStatus::TimeOutOfRange);
    // more than five years after the epoch
    const double stale = epochUnix() + 6.0 * 365.25 * 86400.0;
    const auto t0 = std::chrono::steady_clock::now();
    const PassResult res = passesFor(geo, o, stale, 72.0, 5.0);
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    EXPECT_LT(secs, 0.5);
    EXPECT_TRUE(res.passes.empty());
    EXPECT_TRUE(res.tooOld);
    EXPECT_TRUE(res.propagationFailed);
    // within the limit it still works (the observer sits under the satellite)
    const PassResult fresh = passesFor(geo, underSat(geo, epochUnix() + 86400.0), epochUnix() + 86400.0, 24.0, 5.0);
    EXPECT_FALSE(fresh.tooOld);
    EXPECT_EQ(fresh.passes.size(), 1u);
}

TEST(Passes, ShouldStopEndsTheScanEarly) {
    const Satellite s = equatorialSat();
    const Observer o = makeObserver(0.0, 0.0, 0.0);
    PassQuery q;
    q.fromUnix = epochUnix();
    q.hours = 72.0;
    q.minElevationDeg = 10.0;
    int asked = 0;
    q.shouldStop = [&asked] { return ++asked >= 3; };
    const PassResult res = findPasses(s, o, q);
    EXPECT_TRUE(res.stopped);
    const PassResult full = passesFor(s, o, epochUnix(), 72.0, 10.0);
    EXPECT_FALSE(full.stopped);
    EXPECT_LT(res.passes.size(), full.passes.size());
}

TEST(Passes, SatelliteThatNeverSetsIsFlaggedAsEndingAtTheScanEnd) {
    const Satellite geo = equatorialSat(1.0027, 0.1);
    const double from = epochUnix() + 86400.0;
    const PassResult r = passesFor(geo, underSat(geo, from), from, 2.0, 5.0);
    ASSERT_EQ(r.passes.size(), 1u);
    EXPECT_TRUE(r.passes[0].inProgress);
    EXPECT_TRUE(r.passes[0].endsAtScanEnd);
    EXPECT_NEAR(r.passes[0].losUnix, from + 2.0 * 3600.0 + 45.0 * 60.0, 25.0) << "los is the scan end, not a set";
    // an ordinary pass is a real set
    const PassResult leo = passesFor(equatorialSat(), makeObserver(0.0, 0.0, 0.0), epochUnix(), 24.0, 10.0);
    ASSERT_FALSE(leo.passes.empty());
    for (const Pass& p : leo.passes) EXPECT_FALSE(p.endsAtScanEnd);
}
