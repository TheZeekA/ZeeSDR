// SPDX-License-Identifier: GPL-3.0-or-later
// Phase 4c: time helpers for the orbit library. UTC only (no leap-second table: at the accuracy of a TLE the 1 s that
// UT1 and UTC differ by is far below the error of the orbit itself). Pure functions; no clock is ever read here.
#pragma once
#include <cstdint>
#include <string>
#include <string_view>

namespace zeesdr::orbit {

constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 2.0 * kPi;
constexpr double kDeg2Rad = kPi / 180.0;
constexpr double kRad2Deg = 180.0 / kPi;

// A Julian date kept as a whole part plus a fraction (the whole part always ends in .5, the fraction is in [0,1)), so a
// date in 2026 keeps sub-microsecond precision.
struct JulianDate {
    double whole = 0;
    double frac = 0;
    double total() const { return whole + frac; }
};

// Gregorian calendar to Julian date (valid 1900..2100 and well beyond). Seconds may carry a fraction.
JulianDate julianDate(int year, int month, int day, int hour, int minute, double second);
// Julian date of a Unix time in seconds (UTC).
JulianDate julianFromUnix(double unixSeconds);
// Unix seconds of a Julian date.
double unixFromJulian(const JulianDate& jd);
// Julian date of day-of-year `day` (1.0 = 1 January 00:00 UTC) in `year`.
JulianDate julianFromYearDay(int year, double day);

// Greenwich mean sidereal time in radians [0, 2 pi) for a UT1 (taken as UTC) Julian date (IAU 1982 expression).
double gmstRad(double jdUt1);

// Strict "YYYY-MM-DDTHH:MM:SSZ" (exactly 20 characters, calendar-valid, year 1970..2200). Anything else is refused.
bool parseIsoUtc(std::string_view s, int64_t& unixSeconds);
std::string formatIsoUtc(int64_t unixSeconds);

}  // namespace zeesdr::orbit
