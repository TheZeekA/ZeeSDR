// SPDX-License-Identifier: GPL-3.0-or-later
#include "time.h"
#include <cmath>
#include <cstdio>

namespace zeesdr::orbit {

namespace {

bool leap(int y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; }
int daysInMonth(int y, int m) {
    static const int d[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    return m == 2 && leap(y) ? 29 : d[m - 1];
}

// Days from 1970-01-01 to y-m-d (proleptic Gregorian; Hinnant's civil-from-days inverse).
int64_t daysFromCivil(int y, int m, int d) {
    y -= m <= 2;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const int64_t yoe = y - era * 400;
    const int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

}  // namespace

JulianDate julianDate(int year, int month, int day, int hour, int minute, double second) {
    // Day count from the Unix epoch; JD of 1970-01-01 00:00 UTC is 2440587.5
    const int64_t days = daysFromCivil(year, month, day);
    JulianDate j;
    j.whole = 2440587.5 + static_cast<double>(days);
    j.frac = (hour * 3600.0 + minute * 60.0 + second) / 86400.0;
    return j;
}

JulianDate julianFromUnix(double unixSeconds) {
    const double days = std::floor(unixSeconds / 86400.0);
    JulianDate j;
    j.whole = 2440587.5 + days;
    j.frac = (unixSeconds - days * 86400.0) / 86400.0;
    return j;
}

double unixFromJulian(const JulianDate& jd) { return ((jd.whole - 2440587.5) + jd.frac) * 86400.0; }

JulianDate julianFromYearDay(int year, double day) {
    JulianDate j = julianDate(year, 1, 1, 0, 0, 0.0);
    const double d = day - 1.0;
    const double whole = std::floor(d);
    j.whole += whole;
    j.frac = d - whole;
    return j;
}

double gmstRad(double jdUt1) {
    const double t = (jdUt1 - 2451545.0) / 36525.0;
    double g = -6.2e-6 * t * t * t + 0.093104 * t * t + (876600.0 * 3600.0 + 8640184.812866) * t + 67310.54841;  // seconds
    g = std::fmod(g * kDeg2Rad / 240.0, kTwoPi);
    if (g < 0) g += kTwoPi;
    return g;
}

bool parseIsoUtc(std::string_view s, int64_t& out) {
    if (s.size() != 20) return false;
    if (s[4] != '-' || s[7] != '-' || s[10] != 'T' || s[13] != ':' || s[16] != ':' || s[19] != 'Z') return false;
    auto num = [&](size_t pos, size_t len, int& v) {
        v = 0;
        for (size_t i = 0; i < len; i++) {
            const char c = s[pos + i];
            if (c < '0' || c > '9') return false;
            v = v * 10 + (c - '0');
        }
        return true;
    };
    int y, mo, d, h, mi, sec;
    if (!num(0, 4, y) || !num(5, 2, mo) || !num(8, 2, d) || !num(11, 2, h) || !num(14, 2, mi) || !num(17, 2, sec)) return false;
    if (y < 1970 || y > 2200 || mo < 1 || mo > 12 || d < 1 || d > daysInMonth(y, mo) || h > 23 || mi > 59 || sec > 59) return false;
    out = daysFromCivil(y, mo, d) * 86400 + h * 3600 + mi * 60 + sec;
    return true;
}

std::string formatIsoUtc(int64_t t) {
    int64_t days = t >= 0 ? t / 86400 : -((-t + 86399) / 86400);
    int64_t rem = t - days * 86400;
    // civil-from-days (Hinnant)
    const int64_t z = days + 719468;
    const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const int64_t doe = z - era * 146097;
    const int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const int64_t mp = (5 * doy + 2) / 153;
    const int d = static_cast<int>(doy - (153 * mp + 2) / 5 + 1);
    const int m = static_cast<int>(mp < 10 ? mp + 3 : mp - 9);
    const int y = static_cast<int>(yoe + era * 400 + (m <= 2));
    char buf[40];
    std::snprintf(buf, sizeof buf, "%04d-%02d-%02dT%02d:%02d:%02dZ", y, m, d, static_cast<int>(rem / 3600),
                  static_cast<int>(rem % 3600 / 60), static_cast<int>(rem % 60));
    return buf;
}

}  // namespace zeesdr::orbit
