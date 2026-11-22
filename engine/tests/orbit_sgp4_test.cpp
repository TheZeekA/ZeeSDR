// SPDX-License-Identifier: GPL-3.0-or-later
// Phase 4c Task 1: the TLE parser and SGP4/SDP4 (engine/zeesdr/orbit). SGP4 is checked against the published
// verification vectors of Vallado, Crawford, Hujsak and Kelso, "Revisiting Spacetrack Report #3" (test-data/orbit).
#include <gtest/gtest.h>
#include <zeesdr/orbit/sgp4.h>
#include <zeesdr/orbit/time.h>
#include <zeesdr/orbit/tle.h>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <random>
#include <sstream>
#include <string>
#include <vector>

using namespace zeesdr::orbit;

namespace {

// The tolerance of the plan, as literals: 1e-5 km (1 cm) on position and 1e-8 km/s on velocity.
constexpr double kPosTolKm = 1e-5;
constexpr double kVelTolKmS = 1e-8;

std::string dataPath(const char* name) { return std::string(ZEESDR_TEST_DATA_DIR) + "/orbit/" + name; }

struct Row {
    double t;
    double r[3];
    double v[3];
};
struct Case {
    std::string line1, line2;  // exactly 69 characters
    double startMin = 0, stopMin = 0, stepMin = 0;
    std::vector<Row> rows;     // the published results
};

// The verification set: sgp4-ver.tle (element lines plus start, stop and step minutes after column 69) and its published
// results (sgp4-ver-expected.txt: "<catalogue> xx" then one row per time: minutes, position, velocity, ...).
const std::vector<Case>& cases() {
    static const std::vector<Case> all = [] {
        std::vector<Case> out;
        std::ifstream tf(dataPath("sgp4-ver.tle")), ef(dataPath("sgp4-ver-expected.txt"));
        std::string line, l1;
        while (std::getline(tf, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (line.empty() || line[0] == '#') continue;
            if (line[0] == '1') {
                l1 = line.substr(0, 69);
                continue;
            }
            Case c;
            c.line1 = l1;
            c.line2 = line.substr(0, 69);
            std::istringstream ss(line.substr(69));
            ss >> c.startMin >> c.stopMin >> c.stepMin;
            out.push_back(std::move(c));
        }
        size_t k = SIZE_MAX;
        while (std::getline(ef, line)) {
            if (line.find(" xx") != std::string::npos) {
                k = (k == SIZE_MAX) ? 0 : k + 1;
                continue;
            }
            std::istringstream ss(line);
            Row r{};
            if (k < out.size() && (ss >> r.t >> r.r[0] >> r.r[1] >> r.r[2] >> r.v[0] >> r.v[1] >> r.v[2])) out[k].rows.push_back(r);
        }
        return out;
    }();
    return all;
}

// Three of the published records carry a checksum the model's authors did not fix (they are error-code probes)
TleParseOptions optionsFor(int catalog) {
    TleParseOptions o;
    o.verifyChecksum = !(catalog == 33333 || catalog == 33334 || catalog == 33335);
    return o;
}

bool initCase(const Case& c, Satellite& sat, Tle& tle) {
    int cat = std::atoi(c.line1.substr(2, 5).c_str());
    EXPECT_EQ(parseTle(c.line1, c.line2, "", tle, optionsFor(cat)), TleError::Ok) << c.line1;
    return sgp4Init(tle, sat);
}

// Recomputes a line's checksum digit after the test edited it
std::string withChecksum(std::string line) {
    line[68] = static_cast<char>('0' + tleChecksum(line));
    return line;
}

const char* kL1 = "1 88888U          80275.98708465  .00073094  13844-3  66816-4 0    87";
const char* kL2 = "2 88888  72.8435 115.9689 0086731  52.6988 110.5714 16.05824518  1058";
const char* kIssName = "ZEESDR TEST SAT";

void checkVectors(char method) {
    int compared = 0;
    for (const Case& c : cases()) {
        Satellite sat;
        Tle tle;
        const bool ok = initCase(c, sat, tle);
        if (!ok) continue;  // the error-code probes are checked in DecayedSatelliteReportsError
        if (sat.method != method) continue;
        ASSERT_FALSE(c.rows.empty()) << tle.catalogNumber;
        for (const Row& row : c.rows) {
            double r[3], v[3];
            ASSERT_EQ(sgp4Propagate(sat, row.t, r, v), SgpStatus::Ok) << tle.catalogNumber << " t=" << row.t;
            for (int i = 0; i < 3; i++) {
                EXPECT_NEAR(r[i], row.r[i], kPosTolKm) << tle.catalogNumber << " t=" << row.t << " axis " << i;
                EXPECT_NEAR(v[i], row.v[i], kVelTolKmS) << tle.catalogNumber << " t=" << row.t << " axis " << i;
            }
            compared++;
        }
    }
    EXPECT_GT(compared, method == 'n' ? 100 : 400) << "the published vectors must actually have been read";
}

}  // namespace

// ---------------------------------------------------------------------------------------------------------------------
// Time helpers

TEST(OrbitTime, JulianDateAndSiderealTimeKnownValues) {
    // J2000: 2000-01-01 12:00 UTC is JD 2451545.0 and GMST is 280.46061837 degrees
    const JulianDate j = julianDate(2000, 1, 1, 12, 0, 0.0);
    EXPECT_DOUBLE_EQ(j.total(), 2451545.0);
    EXPECT_NEAR(gmstRad(j.total()) * kRad2Deg, 280.46061837, 1e-6);
    // the Unix epoch
    EXPECT_DOUBLE_EQ(julianFromUnix(0).total(), 2440587.5);
    EXPECT_DOUBLE_EQ(unixFromJulian(julianFromUnix(1700000000.25)), 1700000000.25);
    // day 1.0 of 2026 is 1 January 00:00
    EXPECT_DOUBLE_EQ(julianFromYearDay(2026, 1.0).total(), julianDate(2026, 1, 1, 0, 0, 0).total());
    EXPECT_NEAR(julianFromYearDay(2026, 366.5).total() - julianFromYearDay(2026, 1.0).total(), 365.5, 1e-9);
}

TEST(OrbitTime, IsoStrictness) {
    int64_t t = 0;
    ASSERT_TRUE(parseIsoUtc("2026-11-22T10:30:15Z", t));
    EXPECT_EQ(formatIsoUtc(t), "2026-11-22T10:30:15Z");
    EXPECT_EQ(t, 1795343415);
    ASSERT_TRUE(parseIsoUtc("2028-02-29T23:59:59Z", t));  // leap day
    EXPECT_EQ(formatIsoUtc(t), "2028-02-29T23:59:59Z");
    for (const char* bad : {"", "2026-11-22 10:30:15Z", "2026-11-22T10:30:15", "2026-11-22T10:30:15+00:00", "2026-11-22T10:30:15z", "2026-13-22T10:30:15Z",
                            "2026-02-29T10:30:15Z", "2026-11-22T24:00:00Z", "2026-11-22T10:60:00Z", "2026-11-22T10:30:60Z", "2026-11-22T10:30:1Z",
                            "1969-12-31T23:59:59Z", "2201-01-01T00:00:00Z", "2026-11-22T10:30:15Zx", " 2026-11-22T10:30:15Z", "2026/11/22T10:30:15Z",
                            "+026-11-22T10:30:15Z", "2026-11-22T1a:30:15Z"})
        EXPECT_FALSE(parseIsoUtc(bad, t)) << bad;
    ASSERT_TRUE(parseIsoUtc("1970-01-01T00:00:00Z", t));
    EXPECT_EQ(t, 0);
}

// ---------------------------------------------------------------------------------------------------------------------
// TLE parser

TEST(Tle, ParsesValidAndRejectsBadChecksum) {
    Tle t;
    ASSERT_EQ(parseTle(kL1, kL2, kIssName, t), TleError::Ok);
    EXPECT_EQ(t.name, kIssName);
    EXPECT_EQ(t.catalogNumber, 88888);
    EXPECT_EQ(t.epochYear, 1980);
    EXPECT_DOUBLE_EQ(t.epochDay, 275.98708465);
    EXPECT_NEAR(t.ndot, 0.00073094, 1e-12);
    EXPECT_NEAR(t.bstar, 0.66816e-4, 1e-12);
    EXPECT_NEAR(t.nddot, 0.13844e-3, 1e-12);
    EXPECT_DOUBLE_EQ(t.inclinationDeg, 72.8435);
    EXPECT_DOUBLE_EQ(t.raanDeg, 115.9689);
    EXPECT_DOUBLE_EQ(t.eccentricity, 0.0086731);
    EXPECT_DOUBLE_EQ(t.argPerigeeDeg, 52.6988);
    EXPECT_DOUBLE_EQ(t.meanAnomalyDeg, 110.5714);
    EXPECT_DOUBLE_EQ(t.meanMotionRevPerDay, 16.05824518);
    EXPECT_EQ(t.revNumber, 105);
    // wrong checksum on either line
    std::string bad1 = kL1;
    bad1[68] = bad1[68] == '9' ? '0' : static_cast<char>(bad1[68] + 1);
    EXPECT_EQ(parseTle(bad1, kL2, "", t), TleError::Checksum);
    std::string bad2 = kL2;
    bad2[68] = bad2[68] == '9' ? '0' : static_cast<char>(bad2[68] + 1);
    EXPECT_EQ(parseTle(kL1, bad2, "", t), TleError::Checksum);
    // the same record passes when the checksum is not being checked
    TleParseOptions lax;
    lax.verifyChecksum = false;
    EXPECT_EQ(parseTle(bad1, kL2, "", t, lax), TleError::Ok);
    // different catalogue numbers
    std::string other = withChecksum(std::string(kL2).replace(2, 5, "88889"));
    EXPECT_EQ(parseTle(kL1, other, "", t), TleError::CatalogMismatch);
    // swapped lines
    EXPECT_EQ(parseTle(kL2, kL1, "", t), TleError::LineNumber);
    // out-of-range values (checksum fixed so only the range is wrong)
    EXPECT_EQ(parseTle(kL1, withChecksum(std::string(kL2).replace(8, 8, "200.0000")), "", t), TleError::OutOfRange);       // inclination
    EXPECT_EQ(parseTle(kL1, withChecksum(std::string(kL2).replace(52, 11, " 0.00000000")), "", t), TleError::OutOfRange);  // no motion
    EXPECT_EQ(parseTle(kL1, withChecksum(std::string(kL2).replace(52, 11, "99.00000000")), "", t), TleError::OutOfRange);  // far too fast
    EXPECT_EQ(parseTle(withChecksum(std::string(kL1).replace(20, 12, "400.00000000")), kL2, "", t), TleError::OutOfRange); // day 400
    // letters or symbols in a number field
    EXPECT_EQ(parseTle(kL1, withChecksum(std::string(kL2).replace(8, 8, " 72.8x35")), "", t), TleError::BadField);
    EXPECT_EQ(parseTle(kL1, withChecksum(std::string(kL2).replace(8, 8, "     NaN")), "", t), TleError::BadField);
    EXPECT_EQ(parseTle(kL1, withChecksum(std::string(kL2).replace(8, 8, "    1e10")), "", t), TleError::BadField);
    EXPECT_EQ(parseTle(withChecksum(std::string(kL1).replace(33, 10, " .000x0094")), kL2, "", t), TleError::BadField);
}

TEST(Tle, YearRule) {
    EXPECT_EQ(tleFullYear(57), 1957);
    EXPECT_EQ(tleFullYear(99), 1999);
    EXPECT_EQ(tleFullYear(0), 2000);
    EXPECT_EQ(tleFullYear(56), 2056);
    Tle t;
    ASSERT_EQ(parseTle(withChecksum(std::string(kL1).replace(18, 2, "56")), kL2, "", t), TleError::Ok);
    EXPECT_EQ(t.epochYear, 2056);
    ASSERT_EQ(parseTle(withChecksum(std::string(kL1).replace(18, 2, "57")), kL2, "", t), TleError::Ok);
    EXPECT_EQ(t.epochYear, 1957);
    // day 366 of a leap year carries into December 31; day 1.0 is the first midnight
    const JulianDate dec31 = julianFromYearDay(2024, 366.5);
    EXPECT_NEAR(dec31.total(), julianDate(2024, 12, 31, 12, 0, 0).total(), 1e-9);
}

TEST(Tle, RejectsControlCharsAndLongLines) {
    Tle t;
    // control characters in the name, in a line, a name longer than 24 characters
    EXPECT_EQ(parseTle(kL1, kL2, std::string("BAD\x01NAME"), t), TleError::BadName);
    EXPECT_EQ(parseTle(kL1, kL2, std::string("NAME\nTWO"), t), TleError::BadName);
    EXPECT_EQ(parseTle(kL1, kL2, "THIS NAME IS FAR TOO LONG TO BE ONE", t), TleError::BadName);
    EXPECT_EQ(parseTle(kL1, kL2, std::string(24, 'A'), t), TleError::Ok);
    std::string ctl = kL1;
    ctl[30] = '\t';
    EXPECT_EQ(parseTle(ctl, kL2, "", t), TleError::BadCharacter);
    std::string high = kL2;
    high[12] = static_cast<char>(0xC3);
    EXPECT_EQ(parseTle(kL1, high, "", t), TleError::BadCharacter);
    // length
    EXPECT_EQ(parseTle(std::string(kL1) + " ", kL2, "", t), TleError::Ok) << "trailing blanks are trimmed";
    EXPECT_EQ(parseTle(std::string(kL1) + " \t  ", std::string(kL2) + "\t", "", t), TleError::Ok) << "so are trailing tabs";
    EXPECT_EQ(parseTle(std::string(kL1) + "x", kL2, "", t), TleError::LineLength) << "other extra characters are not";
    EXPECT_EQ(parseTle(std::string(kL1).substr(0, 68) + " ", kL2, "", t), TleError::LineLength) << "a short line padded with blanks stays short";
    EXPECT_EQ(parseTle(std::string(" ") + std::string(kL1).substr(0, 68), kL2, "", t), TleError::LineNumber) << "leading blanks are not trimmed";
    {
        TleTextResult padded = parseTleText(std::string(kL1) + "   \n" + kL2 + "\t\n", 64);
        EXPECT_EQ(padded.accepted, 1);
    }
    EXPECT_EQ(parseTle(std::string(kL1).substr(0, 68), kL2, "", t), TleError::LineLength);
    EXPECT_EQ(parseTle(kL1, std::string(5000, '2'), "", t), TleError::LineLength);
    // text-level: a 1 MiB blob, a line of 100 000 characters and an over-long name line never produce a record
    const std::string blob(1024 * 1024, 'x');
    TleTextResult r = parseTleText(blob, 64);
    EXPECT_EQ(r.accepted, 0);
    EXPECT_EQ(r.rejected, 1);
    r = parseTleText(std::string(100000, 'A') + "\n" + kL1 + "\n" + kL2 + "\n", 64);
    EXPECT_EQ(r.accepted, 1) << "the stray line is dropped, the record after it is kept";
    EXPECT_GE(r.rejected, 1);
}

TEST(Tle, TextParsingNamesCommentsAndDuplicates) {
    std::string text = "# a comment\r\nZEESDR TEST SAT\r\n" + std::string(kL1) + "\r\n" + kL2 + "\r\n\r\n" + kL1 + "\n" + kL2 + "\n";
    TleTextResult r = parseTleText(text, 64);
    EXPECT_EQ(r.accepted, 1) << "the same satellite twice is one record";
    EXPECT_EQ(r.rejected, 1);
    ASSERT_EQ(r.records.size(), 1u);
    EXPECT_EQ(r.records[0].name, "ZEESDR TEST SAT");
    // the newer epoch wins
    std::string newer = withChecksum(std::string(kL1).replace(20, 12, "280.00000000"));
    r = parseTleText(std::string(kL1) + "\n" + kL2 + "\n" + newer + "\n" + kL2 + "\n", 64);
    ASSERT_EQ(r.records.size(), 1u);
    EXPECT_DOUBLE_EQ(r.records[0].epochDay, 280.0);
    // maxSats caps the set: the rest are counted as rejected
    std::string many;
    for (int i = 0; i < 10; i++) {
        const std::string id = "9000" + std::to_string(i);
        many += withChecksum(std::string(kL1).replace(2, 5, id)) + "\n" + withChecksum(std::string(kL2).replace(2, 5, id)) + "\n";
    }
    r = parseTleText(many, 4);
    EXPECT_EQ(r.accepted, 4);
    EXPECT_EQ(r.rejected, 6);
    // a bad record among good ones is counted, not fatal
    std::string mixed = many + "1 12345U broken line\n2 12345 broken\n";
    r = parseTleText(mixed, 64);
    EXPECT_EQ(r.accepted, 10);
    EXPECT_EQ(r.rejected, 1);
}

TEST(Tle, FuzzNeverCrashes) {
    const std::string seed = std::string("ZEESDR TEST SAT\n") + kL1 + "\n" + kL2 + "\n";
    std::mt19937 rng(0x4C);
    int accepted = 0;
    for (int i = 0; i < 100000; i++) {
        std::string s = seed;
        const int ops = 1 + static_cast<int>(rng() % 4);
        for (int k = 0; k < ops; k++) {
            switch (rng() % 6) {
                case 0: s[rng() % s.size()] = static_cast<char>(rng() & 0xFF); break;                        // random byte
                case 1: s.resize(rng() % (s.size() + 1)); break;                                              // truncate
                case 2: s.insert(rng() % (s.size() + 1), 1, static_cast<char>(rng() & 0xFF)); break;         // insert
                case 3: if (!s.empty()) s.erase(rng() % s.size(), 1 + rng() % 5); break;                      // delete
                case 4: s[rng() % s.size()] = "0123456789.-+ "[rng() % 14]; break;                            // plausible character
                default: s += s.substr(0, rng() % s.size()); break;                                           // duplicate a prefix
            }
            if (s.empty()) s = "x";
        }
        const TleTextResult r = parseTleText(s, 8);
        ASSERT_EQ(static_cast<size_t>(r.accepted), r.records.size());
        ASSERT_LE(r.records.size(), 8u);
        for (const Tle& t : r.records) {
            ASSERT_TRUE(std::isfinite(t.meanMotionRevPerDay) && t.meanMotionRevPerDay > 0 && t.meanMotionRevPerDay <= 30);
            ASSERT_TRUE(std::isfinite(t.eccentricity) && t.eccentricity >= 0 && t.eccentricity < 1);
            ASSERT_TRUE(t.inclinationDeg >= 0 && t.inclinationDeg <= 180);
            ASSERT_TRUE(t.name.size() <= 24);
            // whatever the parser accepted must also initialise or fail cleanly, never crash
            Satellite sat;
            if (sgp4Init(t, sat)) {
                double r3[3], v3[3];
                sgp4Propagate(sat, 100.0, r3, v3);
            }
            accepted++;
        }
        // single-record entry point on arbitrary slices
        Tle t;
        parseTle(std::string_view(s).substr(0, rng() % (s.size() + 1)), std::string_view(s).substr(rng() % s.size()), s, t);
    }
    EXPECT_GT(accepted, 100) << "the fuzzer must also reach the accepting path";
}

// ---------------------------------------------------------------------------------------------------------------------
// SGP4 / SDP4

TEST(Sgp4, PublishedVectors) {
    ASSERT_EQ(cases().size(), 33u) << "the verification set has 33 records";
    checkVectors('n');  // near-earth records (period under 225 minutes)
}

TEST(Sgp4, DeepSpacePublishedVectors) { checkVectors('d'); }

TEST(Sgp4, DecayedSatelliteReportsError) {
    int errorsSeen = 0;
    for (const Case& c : cases()) {
        Satellite sat;
        Tle tle;
        if (!initCase(c, sat, tle)) {
            // 33334 (mean motion 0.00001 rev/day) cannot start an orbit: a status, and no usable numbers
            EXPECT_EQ(tle.catalogNumber, 33334);
            EXPECT_NE(sat.initStatus, SgpStatus::Ok);
            double r[3], v[3];
            EXPECT_NE(sgp4Propagate(sat, 0.0, r, v), SgpStatus::Ok);
            errorsSeen++;
            continue;
        }
        if (c.rows.empty() || c.stepMin <= 0) continue;
        const double last = c.rows.back().t;
        if (last >= c.stopMin - 1e-6) continue;
        // the published driver stopped here because the model returned an error at the next step
        double r[3], v[3];
        const SgpStatus st = sgp4Propagate(sat, last + c.stepMin, r, v);
        EXPECT_NE(st, SgpStatus::Ok) << tle.catalogNumber << " after t=" << last;
        EXPECT_EQ(r[0], 0.0);
        EXPECT_EQ(v[2], 0.0);
        errorsSeen++;
    }
    EXPECT_GE(errorsSeen, 4) << "the set contains several decayed or invalid satellites";

    // the published case that decays within 50 minutes (record 28872, perigee below the surface)
    for (const Case& c : cases()) {
        if (c.line1.compare(2, 5, "28872") != 0) continue;
        Satellite sat;
        Tle tle;
        ASSERT_TRUE(initCase(c, sat, tle));
        double r[3], v[3];
        EXPECT_EQ(sgp4Propagate(sat, 55.0, r, v), SgpStatus::Decayed);
    }
}

TEST(Sgp4, NegativeAndHugeTsinceDoNotProduceNaN) {
    int ok = 0, err = 0;
    for (const Case& c : cases()) {
        Satellite sat;
        Tle tle;
        if (!initCase(c, sat, tle)) continue;
        for (double t : {-1e12, -1e8, -1e7, -5e6, -123456.789, -4320.0, -1.0, 0.0, 1.0, 4320.0, 123456.789, 5e6, 1e7, 1.0000001e7, 1e8, 1e12, 1e300,
                         std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity(), std::numeric_limits<double>::quiet_NaN()}) {
            double r[3] = {1, 2, 3}, v[3] = {4, 5, 6};
            const SgpStatus st = sgp4Propagate(sat, t, r, v);
            if (st == SgpStatus::Ok) {
                ok++;
                for (int i = 0; i < 3; i++) {
                    ASSERT_TRUE(std::isfinite(r[i])) << tle.catalogNumber << " t=" << t;
                    ASSERT_TRUE(std::isfinite(v[i])) << tle.catalogNumber << " t=" << t;
                }
            }
            else {
                err++;
                // an error never leaves numbers behind (and never NaN)
                for (int i = 0; i < 3; i++) {
                    ASSERT_EQ(r[i], 0.0);
                    ASSERT_EQ(v[i], 0.0);
                }
            }
            if (!(std::fabs(t) <= kMaxTsinceMin)) EXPECT_EQ(st, SgpStatus::TimeOutOfRange) << t;
        }
    }
    EXPECT_GT(ok, 50);
    EXPECT_GT(err, 50);
    // an uninitialised satellite refuses
    Satellite blank;
    double r[3], v[3];
    EXPECT_EQ(sgp4Propagate(blank, 0.0, r, v), SgpStatus::NotInitialised);
    // init refuses elements that cannot be an orbit, without throwing
    Satellite s;
    const JulianDate ep = julianDate(2026, 1, 1, 0, 0, 0);
    EXPECT_FALSE(sgp4InitElements(s, 1, ep, 0, 1.5, 0, 0.5, 0, 0.06, 0));
    EXPECT_EQ(s.initStatus, SgpStatus::EccentricityRange);
    EXPECT_FALSE(sgp4InitElements(s, 1, ep, 0, 0.001, 0, 0.5, 0, -0.06, 0));
    EXPECT_EQ(s.initStatus, SgpStatus::MeanMotionNotPositive);
    EXPECT_FALSE(sgp4InitElements(s, 1, ep, 0, 0.001, 0, 0.5, 0, std::numeric_limits<double>::quiet_NaN(), 0));
    EXPECT_EQ(s.initStatus, SgpStatus::NotFinite);
}

TEST(Sgp4, EpochSecondsAndAbsoluteTimeAgree) {
    // propagating by absolute time equals propagating by minutes since the epoch
    Tle t;
    ASSERT_EQ(parseTle(kL1, kL2, "", t), TleError::Ok);
    Satellite sat;
    ASSERT_TRUE(sgp4Init(t, sat));
    EXPECT_EQ(sat.method, 'n');
    EXPECT_GT(sat.periodMin, 80.0);
    EXPECT_LT(sat.periodMin, 100.0);
    JulianDate when = julianFromYearDay(1980, 275.98708465 + 0.25);
    double r1[3], v1[3], r2[3], v2[3];
    ASSERT_EQ(sgp4PropagateAt(sat, when, r1, v1), SgpStatus::Ok);
    ASSERT_EQ(sgp4Propagate(sat, 0.25 * 1440.0, r2, v2), SgpStatus::Ok);
    for (int i = 0; i < 3; i++) {
        EXPECT_NEAR(r1[i], r2[i], 1e-6);
        EXPECT_NEAR(v1[i], v2[i], 1e-9);
    }
}
