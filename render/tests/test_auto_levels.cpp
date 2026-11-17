// SPDX-License-Identifier: GPL-3.0-or-later
#include <gtest/gtest.h>

#include <chrono>
#include <cmath>
#include <limits>
#include <numeric>
#include <random>
#include <vector>

#include "core/auto_levels.h"

using namespace zsr;

namespace {
std::vector<float> uniformWithPeaks(size_t n = 10000, unsigned seed = 7) {
    std::mt19937 rng(seed);
    std::uniform_real_distribution<float> d(-105.0f, -95.0f);
    std::vector<float> v(n);
    for (auto& x : v) x = d(rng);
    for (size_t i = 0; i < n / 100; ++i) v[i * 100] = -40.0f;
    return v;
}
std::vector<float> flat(float noise, float peak) {
    std::vector<float> v(1000, noise);
    for (size_t i = 0; i < 20; ++i) v[i * 50] = peak;  // 2 % peaks, above p99.5
    return v;
}
}  // namespace

TEST(AutoLevels, Percentile) {
    std::vector<float> v(1000);
    std::iota(v.begin(), v.end(), 0.0f);
    std::vector<float> scratch;
    EXPECT_NEAR(percentile(v, 0.20, scratch), 199.8, 1e-3);
    EXPECT_NEAR(percentile(v, 0.0, scratch), 0.0, 1e-6);
    EXPECT_NEAR(percentile(v, 1.0, scratch), 999.0, 1e-6);
    EXPECT_TRUE(std::isnan(percentile(std::vector<float>{}, 0.5, scratch)));
    std::vector<float> nf{std::nanf(""), 1.0f, std::numeric_limits<float>::infinity(), 3.0f};
    EXPECT_NEAR(percentile(nf, 0.5, scratch), 2.0, 1e-6);
}

TEST(AutoLevels, FirstUpdateInitialises) {
    AutoLevels a;
    EXPECT_FALSE(a.valid());
    auto v = uniformWithPeaks();
    a.update(v, 0.02);
    ASSERT_TRUE(a.valid());
    auto l = a.levels();
    EXPECT_NEAR(l.minDb, -103.0, 0.5);  // p50 (-100) - 3 dB
    EXPECT_GE(l.maxDb, l.minDb + 25.0f);
    a.reset();
    EXPECT_FALSE(a.valid());
}

TEST(AutoLevels, FloorTimeConstant) {
    AutoLevels a;
    a.update(flat(-100.0f, -100.0f), 0.02);
    float start = a.levels().minDb;
    auto v = flat(-80.0f, -80.0f);
    for (int i = 0; i < 50; ++i) a.update(v, 0.02);
    float moved = (a.levels().minDb - start) / 20.0f;
    EXPECT_NEAR(moved, 0.63, 0.03);
}

TEST(AutoLevels, PeakFastUpSlowDown) {
    // Peak seen through maxDb = peak + 3 (the noise-to-peak gap keeps it above the min + 25 floor).
    AutoLevels a;
    a.update(flat(-120.0f, -60.0f), 0.02);
    auto peakOf = [](const AutoLevels& x) { return x.levels().maxDb - 3.0f; };
    float p0 = peakOf(a);
    EXPECT_NEAR(p0, -60.0f, 0.5);
    auto up = flat(-120.0f, -40.0f);
    for (int i = 0; i < 12; ++i) a.update(up, 0.02);  // 0.24 s
    a.update(up, 0.01);                                // 0.25 s
    EXPECT_NEAR((peakOf(a) - p0) / 20.0f, 0.63, 0.03);

    AutoLevels b;
    b.update(flat(-120.0f, -40.0f), 0.02);
    float q0 = peakOf(b);
    auto down = flat(-120.0f, -60.0f);
    for (int i = 0; i < 12; ++i) b.update(down, 0.02);
    b.update(down, 0.01);  // 0.25 s
    EXPECT_LT((q0 - peakOf(b)) / 20.0f, 0.15);
    for (int i = 0; i < 87; ++i) b.update(down, 0.02);  // 0.25 + 1.74
    b.update(down, 0.01);                                // 2.0 s
    EXPECT_NEAR((q0 - peakOf(b)) / 20.0f, 0.63, 0.03);
}

TEST(AutoLevels, IgnoresNonFinite) {
    auto clean = uniformWithPeaks();
    AutoLevels a;
    a.update(clean, 0.02);
    auto dirty = clean;
    std::mt19937 rng(3);
    for (auto& x : dirty) {
        unsigned r = rng() % 100;
        if (r < 8) x = std::numeric_limits<float>::quiet_NaN();
        else if (r < 14) x = std::numeric_limits<float>::infinity();
        else if (r < 20) x = -std::numeric_limits<float>::infinity();
    }
    AutoLevels b;
    b.update(dirty, 0.02);
    ASSERT_TRUE(b.valid());
    EXPECT_NEAR(b.levels().minDb, a.levels().minDb, 0.5);
    EXPECT_NEAR(b.levels().maxDb, a.levels().maxDb, 0.5);

    AutoLevels c;
    std::vector<float> nan(1000, std::numeric_limits<float>::quiet_NaN());
    c.update(nan, 0.02);
    EXPECT_FALSE(c.valid());
}

TEST(AutoLevels, StridedSamplingOver16384) {
#ifndef NDEBUG
    GTEST_SKIP() << "timing is asserted in Release only";
#else
    std::vector<float> v(524288);
    std::mt19937 rng(1);
    std::uniform_real_distribution<float> d(-110.0f, -60.0f);
    for (auto& x : v) x = d(rng);
    AutoLevels a;
    auto t0 = std::chrono::steady_clock::now();
    a.update(v, 0.02);
    auto ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    EXPECT_LT(ms, 20.0);
    EXPECT_TRUE(a.valid());
#endif
}

TEST(AutoLevels, NanDtDoesNotPoison) {
    AutoLevels a;
    auto v = flat(-100.0f, -60.0f);
    a.update(v, 0.02);
    constexpr float nan = std::numeric_limits<float>::quiet_NaN();
    a.update(v, nan);
    a.update(v, -1.0);
    a.update(v, std::numeric_limits<double>::infinity() * 0.0);
    auto l = a.levels();
    EXPECT_TRUE(std::isfinite(l.minDb));
    EXPECT_TRUE(std::isfinite(l.maxDb));
    a.update(flat(-80.0f, -80.0f), 0.02);
    EXPECT_TRUE(std::isfinite(a.levels().minDb));
    EXPECT_GT(a.levels().minDb, l.minDb);  // still tracking
}

TEST(AutoLevels, PercentileNanPIsSafe) {
    std::vector<float> v{1.0f, 2.0f, 3.0f};
    std::vector<float> scratch;
    float r = percentile(v, std::nan(""), scratch);
    EXPECT_TRUE(std::isnan(r));
    EXPECT_NEAR(percentile(v, -3.0, scratch), 1.0, 1e-6);
    EXPECT_NEAR(percentile(v, 7.0, scratch), 3.0, 1e-6);
}

TEST(AutoLevels, FirstUpdatePinsInitialPeak) {
    AutoLevels a;
    a.update(uniformWithPeaks(), 0.02);
    // 1 % of bins at -40 dB: p99.5 is -40, so max = -40 + 3.
    EXPECT_NEAR(a.levels().maxDb, -37.0f, 0.01);
}

TEST(AutoLevels, SampleCountCapped) {
    AutoLevels a;
    std::vector<float> v(524288, -90.0f);
    a.update(v, 0.02);
    EXPECT_LE(a.lastSampleCount(), 16384u);
    EXPECT_GE(a.lastSampleCount(), 8192u);
    std::vector<float> small(1000, -90.0f);
    a.update(small, 0.02);
    EXPECT_EQ(a.lastSampleCount(), 1000u);
    std::vector<float> edge(16385, -90.0f);
    a.update(edge, 0.02);
    EXPECT_LE(a.lastSampleCount(), 16384u);
}

// Final review item 6: the floor is the median minus 3 dB, so the noise itself sits at the dark end of the palette; the
// 25 dB minimum range is applied upward (max moves, min stays).
TEST(AutoLevels, FloorIsMedianMinus3) {
    std::vector<float> v(1000);
    for (size_t i = 0; i < v.size(); ++i) v[i] = -110.0f + 20.0f * static_cast<float>(i) / 999.0f;  // median -100
    AutoLevels a;
    a.update(v, 0.02);
    const Levels l = a.levels();
    EXPECT_NEAR(l.minDb, -103.0f, 0.05f);
    EXPECT_NEAR(l.maxDb, l.minDb + 25.0f, 0.05f) << "p99.5 + 3 is below min + 25: the range grows upward";
    // Noise at the median maps to t = 3 / 25 = 0.12 of the palette.
    EXPECT_NEAR((-100.0f - l.minDb) / (l.maxDb - l.minDb), 0.12f, 0.01f);
}
