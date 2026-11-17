// SPDX-License-Identifier: GPL-3.0-or-later
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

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

namespace {
// Independent closed form of the critically damped spring: x(t) = T + (d + (v + w d) t) e^{-w t}.
struct Analytic {
    double x, v;
};
Analytic analyticStep(double x0, double v0, double target, double dt, double w = 34.0) {
    const double d = x0 - target;
    const double c2 = v0 + w * d;
    const double e = std::exp(-w * dt);
    return {target + (d + c2 * dt) * e, (c2 - w * (d + c2 * dt)) * e};
}
}  // namespace

TEST(Spring, OmegaIs34) {
    Spring s;
    s.reset(0.0);
    s.setTarget(1.0);
    EXPECT_NEAR(s.step(0.1), 1.0 - (1.0 + 3.4) * std::exp(-3.4), 1e-9);
    EXPECT_NEAR(s.value(), 0.853, 0.002);
}

TEST(Spring, RetargetCarriesVelocity) {
    Spring s;
    s.reset(0.0);
    s.setTarget(1.0);
    for (int i = 0; i < 50; ++i) { s.step(0.001); }
    const Analytic mid = analyticStep(0.0, 0.0, 1.0, 0.05);
    ASSERT_NEAR(s.value(), mid.x, 1e-9);
    s.setTarget(-1.0);
    EXPECT_EQ(s.value(), s.value());
    const double after = s.step(0.01);
    EXPECT_NEAR(after, analyticStep(mid.x, mid.v, -1.0, 0.01).x, 1e-9);
    // A zeroed velocity would give a visibly different value.
    EXPECT_GT(std::abs(after - analyticStep(mid.x, 0.0, -1.0, 0.01).x), 1e-3);
}

TEST(Spring, NonPositiveOrNonFiniteDtIsNoOp) {
    Spring s;
    s.reset(0.0);
    s.setTarget(1.0);
    s.step(0.02);
    const double x = s.value();
    for (double dt : {0.0, -0.01, std::numeric_limits<double>::quiet_NaN(),
                      std::numeric_limits<double>::infinity()}) {
        EXPECT_EQ(s.step(dt), x);
        EXPECT_EQ(s.value(), x);
    }
}

TEST(ViewAnimator, RetargetMidFlightCarriesVelocity) {
    ViewAnimator a;
    a.reset({0.0, 1e6});
    a.setTarget({2e5, 1e6});
    for (int i = 0; i < 50; ++i) { a.step(0.001); }
    const Analytic mid = analyticStep(0.0, 0.0, 2e5, 0.05);
    ASSERT_NEAR(a.current().offsetHz, mid.x, 1e-3);
    a.setTarget({-1e5, 1e6});
    const View v = a.step(0.01);
    EXPECT_NEAR(v.offsetHz, analyticStep(mid.x, mid.v, -1e5, 0.01).x, 1e-3);
}

TEST(ViewAnimator, CompoundingAnchoredZoomHasNoJumpAndKeepsVelocity) {
    const double w = 1000.0;
    ViewAnimator a;
    a.reset({0.0, kBand});
    View t1 = zoomAround({0.0, kBand}, 750.0, w, 0.8, kBand, 500.0);
    a.setTarget(t1, 0.75);
    const double fA = pxToHz(750.0, {0.0, kBand}, w);
    View cur{};
    for (int i = 0; i < 40; ++i) { cur = a.step(0.001); }
    const double logMid = std::log(cur.spanHz);
    EXPECT_NEAR(pxToHz(750.0, cur, w), fA, 1e-3);
    // Compounding zoom started from target() (not current()), as a rapid wheel does, at ANOTHER cursor position: the
    // frequency now under x = 300 must stay there. (At the same cursor, target() and current() agree on the anchor
    // frequency, so reading the anchor from target() would go unnoticed.)
    const double fB = pxToHz(300.0, cur, w);
    ASSERT_GT(std::abs(fB - pxToHz(300.0, a.target(), w)), 1e3);  // target() disagrees at x = 300
    const View t2 = zoomAround(a.target(), 300.0, w, 0.8, kBand, 500.0);
    a.setTarget(t2, 0.3);
    const View after = a.current();
    EXPECT_NEAR(after.spanHz, cur.spanHz, 1e-6);
    EXPECT_NEAR(pxToHz(300.0, after, w), fB, 1e-3);
    const View next = a.step(0.01);
    EXPECT_NEAR(pxToHz(300.0, next, w), fB, 1e-3);
    // Span velocity carried: log span follows the analytic spring with the first zoom's velocity.
    const Analytic m = analyticStep(std::log(kBand), 0.0, std::log(t1.spanHz), 0.04);
    ASSERT_NEAR(logMid, m.x, 1e-9);
    EXPECT_NEAR(std::log(next.spanHz), analyticStep(m.x, m.v, std::log(t2.spanHz), 0.01).x, 1e-9);
}

TEST(ViewAnimator, InvalidSpanIsIgnored) {
    ViewAnimator a;
    a.reset({0.0, 1e6});
    for (double bad : {0.0, -5.0, std::numeric_limits<double>::quiet_NaN(),
                       std::numeric_limits<double>::infinity()}) {
        a.setTarget({1e5, bad});
        EXPECT_EQ(a.target().spanHz, 1e6);
        a.reset({0.0, bad});
        EXPECT_EQ(a.current().spanHz, 1e6);
    }
    a.setTarget({std::numeric_limits<double>::quiet_NaN(), 1e6});
    EXPECT_EQ(a.target().offsetHz, 0.0);
    a.step(0.01);
    EXPECT_TRUE(std::isfinite(a.current().spanHz));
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

TEST(Inertia, WindowIsExactly100msWithVariableVelocity) {
    Inertia in;
    in.addSample(0.00, 0.0);
    in.addSample(0.04, 400.0);  // 10000 px/s, older than the window: must be ignored
    double x = 400.0;
    for (int i = 0; i <= 10; ++i) {
        in.addSample(0.05 + 0.01 * i, x);
        x += 10.0;  // 1000 px/s inside the window
    }
    in.release(0.15);
    ASSERT_TRUE(in.active());
    double total = 0.0;
    for (int i = 0; i < 10000 && in.active(); ++i) { total += in.step(0.001); }
    EXPECT_NEAR(total, (1000.0 - 20.0) * 0.325, 4.0);  // a wider window would give ~3300 px/s
}

// ---- Task 2 review carry-overs (fixed in Task 12) ------------------------------------------------------------------

// (a) An anchored zoom-out near the band edge: the derived offset would leave the band and then snap to the clamped
// target. With bounds set, every tick is clamped, so the view stays inside the band and the end has no jump.
TEST(ViewAnimator, AnchoredZoomOutClampsEveryTick) {
    const double w = 1000.0, minSpan = 500.0;
    const View start{0.85e6, 0.2e6};  // right edge at 0.95e6 of 1.024e6
    ViewAnimator a;
    a.setBounds(kBand, minSpan);
    a.reset(start);
    const View target = zoomAround(start, 100.0, w, 4.0, kBand, minSpan);  // out x4 around x = 100: clamped
    ASSERT_LT(target.offsetHz, start.offsetHz + 0.3 * 0.6e6);               // the clamp moved it
    a.setTarget(target, 0.1);
    View prev = a.current();
    double maxStep = 0.0;
    for (int i = 0; i < 1000; ++i) {
        const View v = a.step(0.001);
        EXPECT_LE(v.offsetHz + v.spanHz / 2, kBand / 2 + 1e-6) << "step " << i;
        EXPECT_GE(v.offsetHz - v.spanHz / 2, -kBand / 2 - 1e-6) << "step " << i;
        maxStep = std::max(maxStep, std::abs(v.offsetHz - prev.offsetHz));
        prev = v;
    }
    EXPECT_TRUE(a.settled());
    EXPECT_NEAR(a.current().offsetHz, target.offsetHz, 1e-6);
    EXPECT_NEAR(a.current().spanHz, target.spanHz, 1e-6);
    EXPECT_LT(maxStep, 0.02 * target.spanHz);  // no snap at the end (a 1 ms step moves far less than 2 %)
}

// (b) Retargeting from an anchored zoom to an unanchored view seeds the offset spring with the derived offset's
// analytic velocity d/dt[fA - (a - 0.5) exp(L)] = -(a - 0.5) exp(L) L'.
TEST(ViewAnimator, AnchoredToUnanchoredKeepsOffsetVelocity) {
    const double w = 1000.0;
    ViewAnimator a;
    a.reset({0.0, kBand});
    const View t1 = zoomAround({0.0, kBand}, 750.0, w, 0.8, kBand, 500.0);
    a.setTarget(t1, 0.75);
    for (int i = 0; i < 40; ++i) { a.step(0.001); }
    const View cur = a.current();
    const Analytic ls = analyticStep(std::log(kBand), 0.0, std::log(t1.spanHz), 0.04);
    ASSERT_NEAR(std::log(cur.spanHz), ls.x, 1e-9);
    const double vOff = -(0.75 - 0.5) * cur.spanHz * ls.v;
    const View pan{cur.offsetHz - 1e5, t1.spanHz};
    a.setTarget(pan);
    const View next = a.step(0.01);
    EXPECT_NEAR(next.offsetHz, analyticStep(cur.offsetHz, vOff, pan.offsetHz, 0.01).x, 1e-3);
    EXPECT_GT(std::abs(next.offsetHz - analyticStep(cur.offsetHz, 0.0, pan.offsetHz, 0.01).x), 100.0);
}

// (c) The 100 ms window's lower bound: a sample exactly 100 ms before the release is in, one 102 ms before is out.
TEST(Inertia, WindowLowerBoundIsPinned) {
    Inertia in;
    in.addSample(0.048, 0.0);    // 102 ms before the release: out (would give ~1470 px/s)
    in.addSample(0.050, 50.0);   // exactly 100 ms: in (a narrower window would leave one sample and no fling)
    in.addSample(0.150, 150.0);  // 1000 px/s over the window
    in.release(0.150);
    ASSERT_TRUE(in.active());
    double total = 0.0;
    for (int i = 0; i < 10000 && in.active(); ++i) { total += in.step(0.001); }
    EXPECT_NEAR(total, (1000.0 - 20.0) * 0.325, 4.0);
}

// (d) reset with a non-finite offset keeps the current offset (as setTarget does) and never stores NaN.
TEST(ViewAnimator, ResetWithNonFiniteOffsetKeepsOffset) {
    ViewAnimator a;
    a.reset({1e5, 1e6});
    for (double bad : {std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity()}) {
        a.reset({bad, 2e6});
        EXPECT_EQ(a.current().offsetHz, 1e5);
        EXPECT_EQ(a.current().spanHz, 2e6);
        a.setTarget({2e5, 1e6});
        a.step(0.01);
        EXPECT_TRUE(std::isfinite(a.current().offsetHz));
        a.reset({1e5, 1e6});
    }
}

// Fix round 1: a constant or backwards time_us cannot grow the sample list (the age trim never fires then).
TEST(Inertia, SamplesAreBounded) {
    Inertia in;
    for (int i = 0; i < 10000; ++i) in.addSample(1.0, static_cast<double>(i));  // constant time
    EXPECT_LE(in.sampleCount(), 256u);
    for (int i = 0; i < 10000; ++i) in.addSample(1.0 - 1e-4 * i, 0.0);  // backwards time
    EXPECT_LE(in.sampleCount(), 256u);
}
