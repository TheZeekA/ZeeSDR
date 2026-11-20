// SPDX-License-Identifier: GPL-3.0-or-later
// Scanner pure logic (engine/sdrpp/misc_modules/scanner/src/scan_logic.h): noise floor, signal search on an FFT frame,
// the frame gate of ruling I5, the level modes, range stepping and the hit ring of ruling B2.
#include <gtest/gtest.h>
#include "scan_logic.h"
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cmath>
#include <vector>

using namespace zeesdr::scan;

namespace {

// A 1000-bin frame over 100 MHz +- 500 kHz (1 kHz per bin) at -100 dBFS, with peaks at the given offsets (Hz).
std::vector<float> frameWithPeaks(std::initializer_list<std::pair<double, float>> peaks) {
    std::vector<float> bins(1000, -100.0f);
    for (auto [offsetHz, db] : peaks) {
        const int i = static_cast<int>((offsetHz + 500000.0) / 1000.0);
        bins[static_cast<size_t>(i)] = db;
    }
    return bins;
}
Frame frameOf(const std::vector<float>& bins) { return Frame{bins.data(), bins.size(), 100e6, 1e6}; }

}  // namespace

TEST(ScanLogic, NoiseFloorPercentile) {
    std::vector<float> bins(100);
    for (int i = 0; i < 100; i++) bins[static_cast<size_t>(i)] = static_cast<float>(i);  // 0 .. 99
    EXPECT_FLOAT_EQ(noiseFloor(bins), 20.0f);  // the 20th percentile
    std::vector<float> mostlyNoise(1000, -90.0f);
    for (int i = 0; i < 100; i++) mostlyNoise[static_cast<size_t>(i * 10)] = -20.0f;  // 10 % strong signals
    EXPECT_FLOAT_EQ(noiseFloor(mostlyNoise), -90.0f) << "strong signals do not raise the floor";
    EXPECT_TRUE(std::isnan(noiseFloor(std::vector<float>{})));
}

TEST(ScanLogic, PeakInPassband) {
    const auto bins = frameWithPeaks({{100000, -30.0f}});
    const Frame f = frameOf(bins);
    EXPECT_FLOAT_EQ(peakIn(f, 100.1e6 - 2000, 100.1e6 + 2000), -30.0f);
    EXPECT_FLOAT_EQ(peakIn(f, 100.2e6 - 2000, 100.2e6 + 2000), -100.0f);
    EXPECT_TRUE(std::isinf(peakIn(f, 101e6, 101.1e6))) << "entirely outside the frame";
}

TEST(ScanLogic, FindSignalUpFromPositionWithinBandAndRange) {
    const auto bins = frameWithPeaks({{100000, -30.0f}, {300000, -40.0f}});
    const Frame f = frameOf(bins);
    // From 99.55 MHz in 10 kHz steps, 4 kHz wide, level -60: the first carrier at +100 kHz.
    Search s = findSignalUp(f, 99.55e6, 100.45e6, 10000, 4000, -60.0f, {});
    ASSERT_TRUE(s.found.has_value());
    EXPECT_DOUBLE_EQ(*s.found, 100.1e6);
    EXPECT_EQ(s.quiet, 55) << "99.55 .. 100.09 MHz checked quiet";
    // From just past it: the second.
    s = findSignalUp(f, 100.11e6, 100.45e6, 10000, 4000, -60.0f, {});
    ASSERT_TRUE(s.found.has_value());
    EXPECT_DOUBLE_EQ(*s.found, 100.3e6);
    // A locked-out frequency is passed over.
    s = findSignalUp(f, 99.55e6, 100.45e6, 10000, 4000, -60.0f, {100.1e6});
    ASSERT_TRUE(s.found.has_value());
    EXPECT_DOUBLE_EQ(*s.found, 100.3e6);
    // Nothing above: not found, and lastChecked is the last position inside both the band and the range.
    s = findSignalUp(f, 100.31e6, 100.45e6, 10000, 4000, -60.0f, {});
    EXPECT_FALSE(s.found.has_value());
    EXPECT_DOUBLE_EQ(s.lastChecked, 100.45e6);
    EXPECT_TRUE(s.reachedStop);
    // The band edge ends the search before the range does (the passband must fit inside the frame).
    s = findSignalUp(f, 100.31e6, 101e6, 10000, 4000, -60.0f, {});
    EXPECT_FALSE(s.found.has_value());
    EXPECT_FALSE(s.reachedStop);
    EXPECT_LE(s.lastChecked + 2000, 100.5e6);
    EXPECT_GT(s.lastChecked + 10000 + 2000, 100.5e6);
    // A start below the band: nothing checked there, nothing found, the search begins at the band.
    s = findSignalUp(f, 99e6, 100.45e6, 10000, 4000, -60.0f, {});
    ASSERT_TRUE(s.found.has_value());
    EXPECT_DOUBLE_EQ(*s.found, 100.1e6);
}

TEST(ScanLogic, AllActiveDetectsABusyBand) {
    std::vector<float> loud(1000, -20.0f);
    EXPECT_TRUE(allActive(frameOf(loud), 99.55e6, 100.45e6, 10000, 4000, -60.0f));
    const auto quiet = frameWithPeaks({{100000, -30.0f}});
    EXPECT_FALSE(allActive(frameOf(quiet), 99.55e6, 100.45e6, 10000, 4000, -60.0f));
}

// Ruling I5: a frame counts only when its centre is the expected one and it was taken at least dwellMs after the
// retune.
TEST(ScanLogic, FrameGateRejectsStaleCentreAndEarlyFrames) {
    const int64_t retune = 5'000'000'000;  // ns
    EXPECT_TRUE(acceptFrame(100e6, retune + 250'000'000, 100e6, retune, 250));
    EXPECT_TRUE(acceptFrame(100e6 + 0.5, retune + 300'000'000, 100e6, retune, 250)) << "within 1 Hz";
    EXPECT_FALSE(acceptFrame(99e6, retune + 300'000'000, 100e6, retune, 250)) << "the old centre";
    EXPECT_FALSE(acceptFrame(100e6, retune + 249'999'999, 100e6, retune, 250)) << "before the dwell ended";
    EXPECT_FALSE(acceptFrame(100e6, retune - 1, 100e6, retune, 0)) << "older than the retune";
    EXPECT_FALSE(acceptFrame(NAN, retune + 300'000'000, 100e6, retune, 250));
}

TEST(ScanLogic, EffectiveLevelModes) {
    EXPECT_FLOAT_EQ(effectiveLevel(LevelMode::Auto, -90.0f, 10.0f, -40.0f, -50.0f), -80.0f);
    EXPECT_FLOAT_EQ(effectiveLevel(LevelMode::Squelch, -90.0f, 10.0f, -40.0f, -50.0f), -40.0f);
    EXPECT_FLOAT_EQ(effectiveLevel(LevelMode::Squelch, -90.0f, 10.0f, std::nullopt, -50.0f), -80.0f)
        << "the squelch is off: auto";
    EXPECT_FLOAT_EQ(effectiveLevel(LevelMode::Manual, -90.0f, 10.0f, -40.0f, -50.0f), -50.0f);
}

TEST(ScanLogic, NextPositionWrapsAtStop) {
    bool wrapped = false;
    EXPECT_DOUBLE_EQ(nextPosition(100e6, 99e6, 101e6, 100000, wrapped), 100.1e6);
    EXPECT_FALSE(wrapped);
    EXPECT_DOUBLE_EQ(nextPosition(100.95e6, 99e6, 101e6, 100000, wrapped), 99e6);
    EXPECT_TRUE(wrapped);
    EXPECT_DOUBLE_EQ(nextPosition(101e6, 99e6, 101e6, 100000, wrapped), 99e6);
    EXPECT_TRUE(wrapped);
}

TEST(ScanLogic, LockoutMatchesWithinHalfAStep) {
    EXPECT_TRUE(lockedOut({100e6}, 100.004e6, 10000));
    EXPECT_FALSE(lockedOut({100e6}, 100.006e6, 10000));
    EXPECT_FALSE(lockedOut({}, 100e6, 10000));
}

// Ruling B2: hits live in a ring of 256; since(n) returns those with seq > n, oldest first, and lastSeq.
TEST(ScanLogic, HitRingKeeps256AndReturnsNewerThanSeq) {
    HitRing ring;
    EXPECT_EQ(ring.lastSeq(), 0);
    for (int i = 1; i <= 300; i++) ring.push(100e6 + i, -40.0f, i, 1000 + i);
    EXPECT_EQ(ring.lastSeq(), 300);
    auto all = ring.since(0);
    ASSERT_EQ(all.size(), 256u);
    EXPECT_EQ(all.front().seq, 45);
    EXPECT_EQ(all.back().seq, 300);
    auto newer = ring.since(298);
    ASSERT_EQ(newer.size(), 2u);
    EXPECT_EQ(newer[0].seq, 299);
    EXPECT_DOUBLE_EQ(newer[0].hz, 100e6 + 299);
    EXPECT_EQ(newer[0].index, 299);
    EXPECT_EQ(newer[0].whenMs, 1299);
    EXPECT_TRUE(ring.since(300).empty());
    EXPECT_TRUE(ring.since(1000).empty());
}

// Automatic level: plain noise peaks well above the 20th-percentile floor when many bins are searched.
TEST(ScanLogic, ExpectedNoisePeakGrowsWithBins) {
    EXPECT_NEAR(expectedNoisePeak(-100.0f, 1000) - -100.0f, 14.9f, 0.1f);
    EXPECT_GT(expectedNoisePeak(-100.0f, 10000), expectedNoisePeak(-100.0f, 100));
    EXPECT_GT(expectedNoisePeak(-100.0f, 1), -100.0f) << "never below the floor";
    std::vector<float> bins(1000, -100.0f);
    const Frame f = frameOf(bins);  // 1 kHz per bin
    EXPECT_EQ(binsIn(f, 15000), 16u);
    EXPECT_EQ(binsIn(f, 0), 1u);
}

// Review of Task 10, I3: a 1 Hz step over the whole spectrum finishes at once (positions below the frame are skipped
// arithmetically, at most kMaxPositionsPerFrame are examined).
TEST(ScanLogic, HugeRangeTinyStepIsBounded) {
    std::vector<float> bins(1000, -100.0f);
    const Frame f = frameOf(bins);
    const auto t0 = std::chrono::steady_clock::now();
    Search s = findSignalUp(f, 0, 1e12, 1, 4000, -60.0f, {});
    EXPECT_FALSE(s.found.has_value());
    EXPECT_LE(s.quiet, kMaxPositionsPerFrame);
    EXPECT_GE(s.lastChecked, 99.5e6) << "the search starts at the frame, not at 0 Hz";
    EXPECT_FALSE(allActive(f, 0, 1e12, 1, 4000, -60.0f));
    EXPECT_LT(std::chrono::steady_clock::now() - t0, std::chrono::seconds(2));
}

// Review of Task 10, M2: an upper-sideband receiver tuned to hz listens above it; the search measures there.
TEST(ScanLogic, CentreShiftMovesTheMeasuredSpan) {
    const auto bins = frameWithPeaks({{101500, -30.0f}});  // 1.5 kHz above 100.1 MHz
    const Frame f = frameOf(bins);
    Search plain = findSignalUp(f, 100.09e6, 100.2e6, 10000, 1000, -60.0f, {});
    EXPECT_FALSE(plain.found.has_value()) << "1 kHz wide at 100.1 MHz misses the tone 1.5 kHz above";
    Search usb = findSignalUp(f, 100.09e6, 100.2e6, 10000, 1000, -60.0f, {}, 1500);
    ASSERT_TRUE(usb.found.has_value());
    EXPECT_DOUBLE_EQ(*usb.found, 100.1e6);
}

TEST(ScanLogic, HitRingFirstSeq) {
    HitRing ring;
    EXPECT_EQ(ring.firstSeq(), 0);
    for (int i = 1; i <= 300; i++) ring.push(1, -1, i, i);
    EXPECT_EQ(ring.firstSeq(), 45);
    EXPECT_EQ(ring.lastSeq(), 300);
}

// ---- List mode (Phase 3b Task 3) ----

TEST(ScanLogic, ListCursorWrapsSkipsLockoutsAndCountsUnreachable) {
    // 4 channels: the 2nd locked out, the 4th outside the band -> 2 visited per pass; the summary counts 1 unreachable
    auto c = ChannelCursor::fromList({{100e6}, {100.1e6}, {100.2e6}, {105e6}});
    auto reachable = [](const Channel& ch) { return ch.hz < 101e6; };
    auto locked = [](double hz) { return std::fabs(hz - 100.1e6) < 1; };
    std::vector<size_t> visits;
    ChannelCursor::Summary s;
    for (int k = 0; k < 4; k++) {
        auto i = c.next(reachable, locked);
        ASSERT_TRUE(i.has_value());
        visits.push_back(*i);
    }
    EXPECT_EQ(visits, (std::vector<size_t>{0, 2, 0, 2}));
    ASSERT_TRUE(c.passCompleted(s)) << "the cursor wrapped";
    EXPECT_EQ(s.visited, 2);
    EXPECT_EQ(s.lockedOut, 1);
    EXPECT_EQ(s.unreachable, 1);
    EXPECT_FALSE(c.passCompleted(s)) << "reported once";
    // A channel that next() returned but could not be tuned
    c.markUnreachable();
    auto none = ChannelCursor::fromList({{105e6}, {100.1e6}});
    EXPECT_FALSE(none.next(reachable, locked).has_value()) << "nothing reachable and unlocked";
}

TEST(ScanLogic, ListCursorEmptyNeverAdvances) {
    auto c = ChannelCursor::fromList({});
    EXPECT_TRUE(c.empty());
    EXPECT_FALSE(c.next([](const Channel&) { return true; }, [](double) { return false; }).has_value());
    ChannelCursor::Summary s;
    EXPECT_FALSE(c.passCompleted(s));
}

TEST(ScanLogic, RadioModes) {
    for (const char* m : {"WFM", "NFM", "AM", "DSB", "USB", "LSB", "CW", "RAW"}) EXPECT_TRUE(validRadioMode(m)) << m;
    for (const char* m : {"XYZ", "FM", "wfm", ""}) EXPECT_FALSE(validRadioMode(m)) << m;
    // The radio's reference points (zeesdr::VfoRef) and default bandwidths per mode (review M2)
    EXPECT_EQ(modeReference("USB"), 0);
    EXPECT_EQ(modeReference("LSB"), 2);
    for (const char* m : {"WFM", "NFM", "AM", "DSB", "CW", "RAW"}) EXPECT_EQ(modeReference(m), 1) << m;
    EXPECT_EQ(modeDefaultBandwidth("WFM"), 150000);
    EXPECT_EQ(modeDefaultBandwidth("NFM"), 12500);
    EXPECT_EQ(modeDefaultBandwidth("USB"), 2800);
    EXPECT_EQ(modeDefaultBandwidth("CW"), 200);
}

// Owner bug (0.2.0-beta.3): a 74-76 MHz scan on a live RTL-SDR at 2.4 MS/s retuned twice per pass and only ever
// showed 74.0 and 74.3. The centre is placed so the band shows as much of the range as possible.
TEST(ScanLogic, PlaceCentreFitsARangeInOneBand) {
    const double band = 2.4e6, bw = 12500;
    EXPECT_FALSE(needsPlacement(74e6, 73.04625e6, band, bw, 0)) << "74.0 is inside the usable band at 73.046";
    EXPECT_TRUE(needsPlacement(74.3e6, 73.04625e6, band, bw, 0)) << "74.3 is past it";
    const double c = placeCentre(74e6, 74e6, 76e6, 1e5, band, bw, 0);
    // Every position 74.0 .. 76.0 is inside the usable part of the band
    for (int k = 0; k <= 20; k++) EXPECT_FALSE(needsPlacement(74e6 + k * 1e5, c, band, bw, 0)) << k;
    // The centre (the tuner's DC spike) sits half a step off the grid
    const double d = std::fmod(c - 74e6, 1e5);
    EXPECT_NEAR(d, 5e4, 1.0) << c;
}

TEST(ScanLogic, PlaceCentrePutsThePositionAtTheBottomOfALongRange) {
    const double band = 1.024e6, bw = 12500;
    const double c = placeCentre(88e6, 88e6, 108e6, 1e5, band, bw, 0);
    EXPECT_FALSE(needsPlacement(88e6, c, band, bw, 0));
    EXPECT_GT(c, 88e6 + usableHalfSpan(band, bw) - 1e5) << "the rest of the band lies above the position";
    // USB: the passband centre is above the tuned frequency
    const double cu = placeCentre(14e6, 14e6, 15e6, 1e3, band, 2800, 1400);
    EXPECT_FALSE(needsPlacement(14e6, cu, band, 2800, 1400));
}

// Owner bug (beta.5): the automatic level is the margin above the noise floor, never below the expected noise peak
// plus kNoiseGuardDb. With the owner's 18 dB a VOR beacon 28 dB up (measured live) is found; before, it needed 31 dB.
TEST(ScanLogic, AutoLevelIsMarginAboveTheFloorWithANoiseGuard) {
    const float floorDb = -96.0f;
    const size_t bins = 78;  // a 2.85 kHz measurement at 36.6 Hz per bin
    EXPECT_FLOAT_EQ(autoLevel(floorDb, bins, 18.0f), floorDb + 18.0f);
    EXPECT_FLOAT_EQ(autoLevel(floorDb, bins, 3.0f), expectedNoisePeak(floorDb, bins) + kNoiseGuardDb) << "never down in the noise";
    EXPECT_LT(autoLevel(floorDb, bins, 18.0f), floorDb + 27.9f) << "the live VOR beacon clears it";
    // Plain noise (exponential power per bin) reaches the guarded level in well under 1 % of windows
    uint32_t seed = 99;
    auto uni = [&] {
        seed = seed * 1664525u + 1013904223u;
        return (static_cast<double>(seed >> 8) + 0.5) / 16777216.0;
    };
    int hits = 0, windows = 0;
    std::vector<float> frame(8192);
    for (int t = 0; t < 100; t++) {
        for (auto& v : frame) v = static_cast<float>(10.0 * std::log10(-std::log(uni())));
        const float fl = noiseFloor(std::span<const float>(frame.data(), frame.size()));
        const float lvl = autoLevel(fl, bins, 3.0f);
        for (size_t w = 0; w + bins <= frame.size(); w += bins, windows++)
            if (*std::max_element(frame.begin() + w, frame.begin() + w + bins) >= lvl) hits++;
    }
    EXPECT_LT(hits, windows / 200) << hits << " of " << windows;
}
