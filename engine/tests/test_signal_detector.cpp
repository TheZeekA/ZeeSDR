// SPDX-License-Identifier: GPL-3.0-or-later
// Signal detector library (engine/zeesdr/detect, Phase 5a Task 1): the noise helpers shared with the scanner, the local
// floor, peak regions, the dB average and the tracker. Spectra are synthetic (tests/support/spectrum_synth.h). Raw
// frames are far too noisy for the 8 dB threshold, so the peak tests look at the averaged spectrum the module sees.
#include <gtest/gtest.h>
#include "scan_logic.h"
#include "support/spectrum_synth.h"
#include <zeesdr/detect/signal_detector.h>
#include <chrono>
#include <cmath>
#include <vector>

using namespace zeesdr::detect;
using zeesdr::test::Tone;
using zeesdr::test::synthAveraged;
using zeesdr::test::synthSpectrum;

namespace {
constexpr double kRate = 2.4e6;
constexpr double kCentre = 100e6;
constexpr size_t kBins = 8192;
constexpr double kBin = kRate / kBins;

std::vector<Peak> peaksOf(const std::vector<float>& db, double rate = kRate, const DetectorParams& p = {}) {
    return findPeaks(db, kCentre, rate, p);
}
}  // namespace

TEST(SignalDetector, NoiseFloorMovedUnchanged) {
    // The scanner's own test vectors (test_scan_logic.cpp), through both names
    std::vector<float> bins(100);
    for (int i = 0; i < 100; i++) bins[static_cast<size_t>(i)] = static_cast<float>(i);
    EXPECT_NEAR(noiseFloor(bins), 20.0f, 1e-6);
    EXPECT_NEAR(zeesdr::scan::noiseFloor(bins), 20.0f, 1e-6);
    std::vector<float> mostlyNoise(1000, -90.0f);
    for (int i = 0; i < 100; i++) mostlyNoise[static_cast<size_t>(i * 10)] = -20.0f;
    EXPECT_NEAR(noiseFloor(mostlyNoise), -90.0f, 1e-6);
    EXPECT_TRUE(std::isnan(noiseFloor(std::vector<float>{})));
    EXPECT_TRUE(std::isnan(zeesdr::scan::noiseFloor(std::vector<float>{})));
    // 10 * log10(ln(1000) / 0.2231435513) = 14.9075 dB above the floor; the same function under both names
    EXPECT_NEAR(expectedNoisePeak(-90.0f, 1000), -90.0f + 14.9075f, 1e-3);
    EXPECT_NEAR(zeesdr::scan::expectedNoisePeak(-90.0f, 1000), expectedNoisePeak(-90.0f, 1000), 1e-6);
    EXPECT_NEAR(expectedNoisePeak(-50.0f, 0), -50.0f + 10.0f * std::log10(std::log(2.0f) / 0.2231435513f), 1e-5);  // bins clamped to 2
}

TEST(SignalDetector, LocalFloorBasics) {
    EXPECT_TRUE(localFloor({}, 32).empty());
    EXPECT_TRUE(std::isnan(medianFloor({}, 32)));
    std::vector<float> flat(1000, -80.0f);
    const auto f = localFloor(flat, 32);
    ASSERT_EQ(f.size(), flat.size());
    for (float v : f) EXPECT_FLOAT_EQ(v, -80.0f);
    EXPECT_FLOAT_EQ(medianFloor(flat, 32), -80.0f);
    // more segments than bins are clamped, and one segment is the plain 20th percentile
    EXPECT_EQ(localFloor(std::vector<float>(5, -1.0f), 32).size(), 5u);
    std::vector<float> ramp(100);
    for (int i = 0; i < 100; i++) ramp[static_cast<size_t>(i)] = static_cast<float>(i);
    EXPECT_FLOAT_EQ(localFloor(ramp, 1)[50], 20.0f);
}

TEST(SignalDetector, SingleCarrierFound) {
    const auto db = synthAveraged(kBins, kRate, -95.0f, {Tone{200e3, 12e3, 30.0f}}, 1);
    const auto peaks = peaksOf(db);
    ASSERT_EQ(peaks.size(), 1u);
    EXPECT_LE(std::fabs(peaks[0].hz - (kCentre + 200e3)), kBin);
    EXPECT_NEAR(peaks[0].bandwidthHz, 12e3, 2 * kBin);
    EXPECT_NEAR(peaks[0].snrDb, 30.0f, 3.0f);
}

TEST(SignalDetector, BelowThresholdIgnored) {
    const auto db = synthAveraged(kBins, kRate, -95.0f, {Tone{200e3, 12e3, 6.0f}}, 2, 200, false, false, 0, 0.03f);  // heavier averaging: 4 dB is near the noise
    EXPECT_EQ(peaksOf(db).size(), 0u);
    DetectorParams low;
    low.thresholdDb = 4;
    EXPECT_EQ(peaksOf(db, kRate, low).size(), 1u);
}

TEST(SignalDetector, CentreSpikeIgnored) {
    const auto db = synthAveraged(kBins, kRate, -95.0f, {}, 3, 60, /*dcSpike*/ true);
    EXPECT_EQ(peaksOf(db).size(), 0u);
    DetectorParams noGuard;
    noGuard.ignoreCentreSpike = false;
    noGuard.minBins = 1;  // the spike is a single bin
    const auto peaks = peaksOf(db, kRate, noGuard);
    ASSERT_EQ(peaks.size(), 1u);
    EXPECT_LE(std::fabs(peaks[0].hz - kCentre), kBin);
}

TEST(SignalDetector, EdgesIgnored) {
    // Tones inside the outer 2 % (24 kHz of 1.2 MHz either side: 2.4 MHz * 2 % = 48 kHz), on a rolled-off edge
    const auto db = synthAveraged(kBins, kRate, -95.0f, {Tone{-1.19e6, 6e3, 30.0f}, Tone{1.19e6, 6e3, 30.0f}}, 4, 60, false, /*rollOff*/ true);
    EXPECT_EQ(peaksOf(db).size(), 0u);
}

TEST(SignalDetector, LocalFloorFollowsSlope) {
    // A floor sloping 15 dB across the band, two equal tones near each end
    const auto db = synthAveraged(kBins, kRate, -95.0f, {Tone{-1.0e6, 12e3, 30.0f}, Tone{1.0e6, 12e3, 30.0f}}, 5, 60, false, false, 15.0f);
    const auto peaks = peaksOf(db);
    ASSERT_EQ(peaks.size(), 2u);
    EXPECT_NEAR(peaks[0].snrDb, peaks[1].snrDb, 2.0f);
    EXPECT_LE(std::fabs(peaks[0].hz - (kCentre - 1.0e6)), kBin);
    EXPECT_LE(std::fabs(peaks[1].hz - (kCentre + 1.0e6)), kBin);
}

TEST(SignalDetector, ClosePairMergedOrSplit) {
    // Two narrow tones (2 bins wide) whose centres are 3 bins apart merge; 6 bins apart they stay two
    const double w = 2 * kBin, o = 300e3 + 0.5 * kBin;  // two bins each, between bin centres
    auto at = [&](double gapBins) {
        return synthAveraged(kBins, kRate, -95.0f, {Tone{o, w, 30.0f}, Tone{o + gapBins * kBin, w, 30.0f}}, 6);
    };
    EXPECT_EQ(peaksOf(at(3)).size(), 1u);
    EXPECT_EQ(peaksOf(at(6)).size(), 2u);
}

TEST(SignalDetector, CrowdedFmBand) {
    // 30 WFM-like tones, 150 kHz wide, 200 kHz apart, across 20 MHz at 65 536 bins; 20-50 dB up (10-20 dB tones hide in
    // the floor, which a band this full pulls up: only about a quarter of the bins are free of signal)
    constexpr size_t bins = 65536;
    constexpr double rate = 20e6;
    std::vector<Tone> tones;
    for (int k = 0; k < 30; k++) tones.push_back(Tone{(k - 14.5) * 200e3, 150e3, 20.0f + static_cast<float>((k * 7) % 31)});
    const auto db = synthAveraged(bins, rate, -95.0f, tones, 7);
    const auto peaks = peaksOf(db, rate);
    ASSERT_EQ(peaks.size(), tones.size()) << "every tone once, none between";
    for (size_t k = 0; k < tones.size(); k++)
        EXPECT_LE(std::fabs(peaks[k].hz - (kCentre + tones[k].offsetHz)), 4 * rate / bins) << "tone " << k;
}

TEST(SignalDetector, Bench65536Bins) {
#ifndef NDEBUG
    GTEST_SKIP() << "timing is only meaningful in a Release build";
#else
    constexpr size_t bins = 65536;
    std::vector<Tone> tones;
    for (int k = 0; k < 30; k++) tones.push_back(Tone{(k - 14.5) * 200e3, 150e3, 30.0f});
    const auto db = synthAveraged(bins, 20e6, -95.0f, tones, 8, 10);
    size_t total = 0;
    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < 200; i++) total += peaksOf(db, 20e6).size();
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / 200;
    EXPECT_GT(total, 0u);
    EXPECT_LT(ms, 2.0) << "findPeaks took " << ms << " ms on average";
#endif
}

TEST(SignalDetector, DegenerateInputs) {
    EXPECT_TRUE(findPeaks({}, kCentre, kRate, {}).empty());
    EXPECT_TRUE(findPeaks(std::vector<float>(3, 0.0f), kCentre, kRate, {}).empty());
    EXPECT_TRUE(findPeaks(std::vector<float>(1000, 0.0f), kCentre, 0.0, {}).empty());
    EXPECT_TRUE(findPeaks(std::vector<float>(1000, 0.0f), std::nan(""), kRate, {}).empty());
    std::vector<float> nans(1000, std::nanf(""));
    EXPECT_TRUE(findPeaks(nans, kCentre, kRate, {}).empty());
}

TEST(Averager, ResetsOnShapeChange) {
    Averager a;
    EXPECT_TRUE(a.empty());
    const std::vector<float> lo(100, -100.0f), hi(100, -80.0f);
    a.add(lo, kCentre, kRate, 0.3f);
    ASSERT_EQ(a.value().size(), 100u);
    EXPECT_FLOAT_EQ(a.value()[0], -100.0f);
    a.add(hi, kCentre, kRate, 0.3f);
    EXPECT_NEAR(a.value()[0], -94.0f, 1e-4);  // -100 + 0.3 * 20
    // each change of shape starts again from the new frame
    a.add(hi, kCentre + 1, kRate, 0.3f);
    EXPECT_FLOAT_EQ(a.value()[0], -80.0f);
    a.add(lo, kCentre + 1, kRate, 0.3f);
    a.add(lo, kCentre + 1, kRate + 1, 0.3f);
    EXPECT_FLOAT_EQ(a.value()[0], -100.0f);
    a.add(hi, kCentre + 1, kRate + 1, 0.3f);
    a.add(std::vector<float>(50, -70.0f), kCentre + 1, kRate + 1, 0.3f);
    ASSERT_EQ(a.value().size(), 50u);
    EXPECT_FLOAT_EQ(a.value()[0], -70.0f);
    // alpha 0.3 converges: after 10 frames the gap is 0.7^10 = 2.8 % of the 20 dB step
    a.reset();
    EXPECT_TRUE(a.empty());
    a.add(lo, kCentre, kRate, 0.3f);
    for (int i = 0; i < 10; i++) a.add(hi, kCentre, kRate, 0.3f);
    EXPECT_NEAR(a.value()[0], -80.0f - 20.0f * std::pow(0.7f, 10), 1e-3);
    a.add({}, kCentre, kRate, 0.3f);  // empty input changes nothing
    EXPECT_EQ(a.value().size(), 100u);
}

namespace {
Peak peakAt(double hz, double bw = 12e3, float snr = 30) { return Peak{hz, bw, snr - 90, snr}; }
}  // namespace

TEST(SignalTracker, ConfirmAfterThree) {
    Tracker t;
    const std::vector<Peak> f{peakAt(100.2e6)};
    EXPECT_FALSE(t.update(f, 0, 3000, 32, kBin));
    EXPECT_FALSE(t.update(f, 250, 3000, 32, kBin));
    EXPECT_TRUE(t.published().empty());
    EXPECT_TRUE(t.update(f, 500, 3000, 32, kBin));
    const auto p = t.published();
    ASSERT_EQ(p.size(), 1u);
    EXPECT_EQ(p[0].id, 1u);
    EXPECT_TRUE(p[0].active);
    EXPECT_EQ(p[0].firstMs, 0);
    EXPECT_FALSE(t.update(f, 750, 3000, 32, kBin)) << "nothing changed";
    // a candidate that skips an analysis starts again
    Tracker u;
    const std::vector<Peak> none;
    u.update(f, 0, 3000, 32, kBin);
    u.update(f, 250, 3000, 32, kBin);
    u.update(none, 500, 3000, 32, kBin);
    u.update(f, 750, 3000, 32, kBin);
    EXPECT_FALSE(u.update(f, 1000, 3000, 32, kBin));
    EXPECT_TRUE(u.published().empty());
}

TEST(SignalTracker, NoFlickerUnderNoise) {
    Tracker t;
    uint32_t seed = 99;
    auto rnd = [&] { seed = seed * 1664525u + 1013904223u; return static_cast<double>(seed >> 8) / 16777216.0; };
    int changes = 0;
    uint32_t id = 0;
    for (int n = 0; n < 200; n++) {
        std::vector<Peak> f;
        // the steady tone jitters by up to one bin; plain-noise regions appear at random places, at most a 3 % chance
        // per analysis each
        f.push_back(peakAt(kCentre + 300e3 + (rnd() < 0.5 ? -kBin : kBin) * (rnd() < 0.7 ? 1.0 : 0.0), 12e3, 30));
        for (int k = 0; k < 40; k++)
            if (rnd() < 0.03) f.push_back(peakAt(kCentre - 1.1e6 + rnd() * 2.0e6, 2 * kBin, 9));
        std::sort(f.begin(), f.end(), [](const Peak& a, const Peak& b) { return a.hz < b.hz; });
        if (t.update(f, n * 250, 3000, 32, kBin)) changes++;
        const auto p = t.published();
        if (n >= 3) {
            ASSERT_GE(p.size(), 1u);
            for (const Tracked& s : p)
                if (std::fabs(s.peak.hz - (kCentre + 300e3)) < 5e3) {
                    if (id == 0) id = s.id;
                    EXPECT_EQ(s.id, id) << "one id the whole time";
                }
        }
    }
    EXPECT_LE(changes, 3);
    int tones = 0;
    for (const Tracked& s : t.published()) tones += std::fabs(s.peak.hz - (kCentre + 300e3)) < 5e3;
    EXPECT_EQ(tones, 1);
}

TEST(SignalTracker, BurstHeldThenDropped) {
    Tracker t;
    const std::vector<Peak> f{peakAt(100.2e6)}, none;
    int64_t now = 0;
    for (int i = 0; i < 4; i++, now += 250) t.update(f, now, 3000, 32, kBin);  // a 1 s burst
    ASSERT_EQ(t.published().size(), 1u);
    const uint32_t id = t.published()[0].id;
    const int64_t lastSeen = 750;
    // absent: listed inactive (the flip rings the doorbell once) until holdMs has passed
    EXPECT_TRUE(t.update(none, now, 3000, 32, kBin));
    now += 250;
    for (; now - lastSeen <= 3000; now += 250) {
        EXPECT_FALSE(t.update(none, now, 3000, 32, kBin)) << now;
        ASSERT_EQ(t.published().size(), 1u) << now;
        EXPECT_FALSE(t.published()[0].active);
        EXPECT_EQ(t.published()[0].id, id);
    }
    EXPECT_TRUE(t.update(none, now, 3000, 32, kBin)) << "dropped after holdMs";
    EXPECT_TRUE(t.published().empty());
    // back again: a new signal, a new id
    for (int i = 0; i < 3; i++, now += 250) t.update(f, now, 3000, 32, kBin);
    ASSERT_EQ(t.published().size(), 1u);
    EXPECT_GT(t.published()[0].id, id);
}

TEST(SignalTracker, ReturnWithinHoldKeepsId) {
    Tracker t;
    const std::vector<Peak> f{peakAt(100.2e6)}, none;
    int64_t now = 0;
    for (int i = 0; i < 3; i++, now += 250) t.update(f, now, 3000, 32, kBin);
    const uint32_t id = t.published()[0].id;
    t.update(none, now, 3000, 32, kBin);
    now += 250;
    EXPECT_TRUE(t.update(f, now, 3000, 32, kBin)) << "active again";
    ASSERT_EQ(t.published().size(), 1u);
    EXPECT_EQ(t.published()[0].id, id);
    EXPECT_TRUE(t.published()[0].active);
}

TEST(SignalTracker, MaxSignalsKeepsStrongest) {
    Tracker t;
    std::vector<Peak> f;
    for (int k = 0; k < 40; k++) f.push_back(peakAt(100e6 + k * 50e3, 12e3, 10.0f + static_cast<float>(k)));  // SNR grows with hz
    bool rang = false;
    for (int i = 0; i < 3; i++) rang = t.update(f, i * 250, 3000, 32, kBin);
    EXPECT_TRUE(rang);
    const auto p = t.published();
    ASSERT_EQ(p.size(), 32u);
    for (size_t i = 1; i < p.size(); i++) EXPECT_LT(p[i - 1].peak.hz, p[i].peak.hz) << "sorted by hz";
    float weakest = 1e9f;
    for (const Tracked& s : p) weakest = std::min(weakest, s.peak.snrDb);
    EXPECT_FLOAT_EQ(weakest, 10.0f + 8.0f) << "the 8 weakest (SNR 10..17) are left out";
    // a smaller limit shrinks the list at the next analysis
    EXPECT_TRUE(t.update(f, 750, 3000, 5, kBin));
    EXPECT_EQ(t.published().size(), 5u);
}

TEST(SignalTracker, ResetForgetsButNeverReusesIds) {
    Tracker t;
    const std::vector<Peak> f{peakAt(100.2e6)};
    for (int i = 0; i < 3; i++) t.update(f, i * 250, 3000, 32, kBin);
    const uint32_t id = t.published()[0].id;
    t.reset();
    EXPECT_TRUE(t.published().empty());
    for (int i = 0; i < 3; i++) t.update(f, 1000 + i * 250, 3000, 32, kBin);
    ASSERT_EQ(t.published().size(), 1u);
    EXPECT_GT(t.published()[0].id, id);
}

TEST(SignalTracker, MovesAndWidthChangesRingTheDoorbell) {
    Tracker t;
    std::vector<Peak> f{peakAt(100.2e6)};
    for (int i = 0; i < 3; i++) t.update(f, i * 250, 3000, 32, kBin);
    // a 3-bin hop, once smoothed, is still more than a bin away from the last rung value
    f[0].hz += 3 * kBin;
    EXPECT_TRUE(t.update(f, 750, 3000, 32, kBin));
    // a widening beyond 25 %
    f[0].bandwidthHz *= 2;
    bool rang = false;
    for (int i = 0; i < 3 && !rang; i++) rang = t.update(f, 1000 + i * 250, 3000, 32, kBin);
    EXPECT_TRUE(rang);
}
