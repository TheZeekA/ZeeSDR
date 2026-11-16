// SPDX-License-Identifier: GPL-3.0-or-later
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>

#include "core/clock.h"
#include "core/motion.h"
#include "core/view.h"

using namespace zsr;

namespace {
constexpr double kBand = 2.048e6;
}

TEST(Spring, SettlesWithin180ms) {
    Spring s;
    s.reset(0.0);
    s.setTarget(1.0);
    double x = 0.0;
    for (int i = 0; i < 180; ++i) { x = s.step(0.001); }
    EXPECT_LT(std::abs(x - 1.0), 0.02);
    EXPECT_GT(std::abs(x - 1.0), 0.005);  // not instantaneous either
}

TEST(Spring, NoOvershoot) {
    Spring s;
    s.reset(0.0);
    s.setTarget(1.0);
    double mx = 0.0;
    for (int i = 0; i < 2000; ++i) { mx = std::max(mx, s.step(0.001)); }
    EXPECT_LE(mx, 1.0 + 1e-9);
    EXPECT_TRUE(s.settled());
    EXPECT_EQ(s.value(), 1.0);
}

TEST(Spring, StepIsExactForAnyDt) {
    Spring a, b;
    a.reset(0.0);
    a.setTarget(1.0);
    b.reset(0.0);
    b.setTarget(1.0);
    for (int i = 0; i < 50; ++i) { a.step(0.001); }
    b.step(0.05);
    EXPECT_NEAR(a.value(), b.value(), 1e-9);
}

TEST(Spring, RetargetIsContinuous) {
    Spring s;
    s.reset(0.0);
    s.setTarget(1.0);
    double before = 0.0;
    for (int i = 0; i < 60; ++i) { before = s.step(0.001); }
    s.setTarget(-1.0);
    EXPECT_EQ(s.value(), before);
    const double after = s.step(1e-6);
    EXPECT_NEAR(after, before, 1e-3);  // value and velocity carry over: no jump
}

TEST(ViewAnimator, SpanAnimatesInLogSpace) {
    ViewAnimator a;
    a.reset({0.0, 2e6});
    a.setTarget({0.0, 0.5e6});
    const double half = std::log(2e6) - 0.5 * (std::log(2e6) - std::log(0.5e6));
    double span = 2e6, prev = 2e6;
    for (int i = 0; i < 1000; ++i) {
        prev = span;
        span = a.step(0.001).spanHz;
        if (std::log(span) <= half) { break; }
    }
    // The first step at or past the halfway point of the log distance.
    EXPECT_NEAR(prev, 1e6, 0.1e6);
    EXPECT_NEAR(span, 1e6, 0.01 * 1e6 + 0.05e6);
    EXPECT_LT(std::abs(span - 1e6), std::abs(1.25e6 - 1e6));
    for (int i = 0; i < 1000; ++i) { a.step(0.001); }
    EXPECT_TRUE(a.settled());
    EXPECT_EQ(a.current().spanHz, 0.5e6);
}

TEST(ViewAnimator, OffsetAndSpanSpringIndependentlyWithoutAnchor) {
    ViewAnimator a;
    a.reset({0.0, 1e6});
    a.setTarget({3e5, 1e6});
    for (int i = 0; i < 1000; ++i) { a.step(0.001); }
    EXPECT_TRUE(a.settled());
    EXPECT_EQ(a.current().offsetHz, 3e5);
    EXPECT_NEAR(a.current().spanHz, 1e6, 1e-6);
}

TEST(ViewAnimator, AnchorKeepsCursorFrequency) {
    const View start{0.0, kBand};
    const double fStart = pxToHz(750.0, start, 1000.0);
    ViewAnimator a;
    a.reset(start);
    const View target = zoomAround(start, 750.0, 1000.0, 0.8, kBand, 500.0);
    a.setTarget(target, 0.75);
    double prevSpan = kBand;
    for (int i = 0; i < 300; ++i) {
        const View v = a.step(0.001);
        EXPECT_NEAR(pxToHz(750.0, v, 1000.0), fStart, 1e-3) << "step " << i;
        EXPECT_LE(v.spanHz, prevSpan + 1e-9);
        prevSpan = v.spanHz;
    }
    for (int i = 0; i < 400; ++i) { a.step(0.001); }  // the spring has fully settled by 700 ms
    EXPECT_NEAR(a.current().spanHz, 1.6384e6, 1.0);
    EXPECT_TRUE(a.settled());
    EXPECT_NEAR(a.current().offsetHz, target.offsetHz, 1e-3);
}

TEST(ViewAnimator, RetargetWithoutAnchorSpringsFromCurrent) {
    ViewAnimator a;
    a.reset({0.0, kBand});
    a.setTarget({0.1e6, 1.6384e6}, 0.75);
    View mid{};
    for (int i = 0; i < 40; ++i) { mid = a.step(0.001); }
    a.setTarget({0.0, kBand});
    const View now = a.current();
    EXPECT_EQ(now.offsetHz, mid.offsetHz);
    EXPECT_EQ(now.spanHz, mid.spanHz);
    for (int i = 0; i < 1000; ++i) { a.step(0.001); }
    EXPECT_EQ(a.current().offsetHz, 0.0);
    EXPECT_NEAR(a.current().spanHz, kBand, 1e-6);
}

TEST(Inertia, VelocityFromLast100ms) {
    Inertia in;
    double x = 0.0;
    double t = 0.0;
    for (int i = 0; i <= 20; ++i) {
        in.addSample(t, x);
        t += 0.010;
        x += 10.0;  // 1000 px/s
    }
    in.release(t - 0.010);
    ASSERT_TRUE(in.active());
    double total = 0.0;
    for (int i = 0; i < 10000 && in.active(); ++i) { total += in.step(0.001); }
    EXPECT_NEAR(total, (1000.0 - 20.0) * 0.325, 4.0);
}

TEST(Inertia, DecaysAndStops) {
    Inertia in;
    in.addSample(0.0, 0.0);
    in.addSample(0.05, 100.0);  // 2000 px/s
    in.release(0.05);
    ASSERT_TRUE(in.active());
    for (int i = 0; i < 3000; ++i) { in.step(0.001); }
    EXPECT_FALSE(in.active());
    EXPECT_EQ(in.step(0.016), 0.0);
}

TEST(Inertia, NoFlingWhenHeldStill) {
    Inertia in;
    in.addSample(0.0, 0.0);
    in.addSample(0.01, 50.0);
    in.release(0.01 + 0.150);
    EXPECT_FALSE(in.active());
    EXPECT_EQ(in.step(0.016), 0.0);
}

TEST(Inertia, StopCancelsAndNewDragCancelsFling) {
    Inertia in;
    in.addSample(0.0, 0.0);
    in.addSample(0.05, 100.0);
    in.release(0.05);
    ASSERT_TRUE(in.active());
    in.stop();
    EXPECT_FALSE(in.active());
    in.addSample(1.0, 0.0);
    in.addSample(1.05, 100.0);
    in.release(1.05);
    ASSERT_TRUE(in.active());
    in.addSample(1.2, 0.0);
    EXPECT_FALSE(in.active());
}

TEST(Clock, MatchesEngineFormula) {
    const int64_t counters[] = {0, 1, 9999999, 10000000, (int64_t{1} << 62) / 3, INT64_MAX / 2};
    const int64_t freqs[] = {10'000'000, 3'579'545};
    for (int64_t f : freqs) {
        for (int64_t c : counters) {
            // The engine's nowNs() expression; large counters overflow int64, so evaluate it in uint64
            // (two's-complement wrap, bit-identical to what the engine's signed expression produces).
            const uint64_t uc = static_cast<uint64_t>(c), uf = static_cast<uint64_t>(f);
            const int64_t expected =
                static_cast<int64_t>((uc / uf) * 1000000000ULL + (uc % uf) * 1000000000ULL / uf);
            EXPECT_EQ(qpcToNs(c, f), expected) << c << " / " << f;
        }
    }
    EXPECT_EQ(qpcToNs(10'000'000, 10'000'000), 1'000'000'000);
    EXPECT_EQ(qpcToNs(9'999'999, 10'000'000), 999'999'900);
}

TEST(Clock, NowIsMonotonic) {
    int64_t prev = qpcNowNs();
    EXPECT_GT(prev, 0);
    for (int i = 0; i < 1000; ++i) {
        const int64_t n = qpcNowNs();
        EXPECT_GE(n, prev);
        prev = n;
    }
}
