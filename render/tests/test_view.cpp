// SPDX-License-Identifier: GPL-3.0-or-later
#include <gtest/gtest.h>

#include <cmath>
#include <limits>

#include "core/view.h"

using namespace zsr;

namespace {
constexpr double kBand = 2.048e6;
constexpr double kW = 1000.0;
const double kMin = 500.0;  // minSpanHz(band, 65536)
}  // namespace

TEST(View, HzPxRoundTrip) {
    const View v{12345.0, 700000.0};
    for (double f : {-1e6, 0.0, 123456.7}) { EXPECT_NEAR(pxToHz(hzToPx(f, v, kW), v, kW), f, 1e-6); }
    EXPECT_NEAR(hzToPx(v.offsetHz, v, kW), kW / 2.0, 1e-9);
}

TEST(View, ClampMatchesEngineRule) {
    View a = clampView({0.0, 3e6}, kBand, kMin);
    EXPECT_EQ(a.offsetHz, 0.0);
    EXPECT_EQ(a.spanHz, kBand);
    View b = clampView({1e6, 0.5e6}, kBand, kMin);
    EXPECT_NEAR(b.offsetHz, 0.774e6, 1e-6);
    EXPECT_EQ(b.spanHz, 0.5e6);
    View c = clampView({1e5, std::numeric_limits<double>::quiet_NaN()}, kBand, kMin);
    EXPECT_EQ(c.offsetHz, 0.0);
    EXPECT_EQ(c.spanHz, kBand);
    View d = clampView({0.0, 10.0}, kBand, minSpanHz(kBand, 65536));
    EXPECT_EQ(minSpanHz(kBand, 65536), 500.0);
    EXPECT_EQ(d.spanHz, 500.0);
    EXPECT_EQ(minSpanHz(kBand, 0), 100.0);
    EXPECT_EQ(minSpanHz(1000.0, 1024), 100.0);
    View e = clampView({0.0, -5.0}, kBand, kMin);
    EXPECT_EQ(e.spanHz, kBand);
}

TEST(View, ZoomAroundKeepsCursorFrequency) {
    const View full{0.0, kBand};
    const double f = pxToHz(750.0, full, kW);
    View z = zoomAround(full, 750.0, kW, wheelZoomFactor(120.0), kBand, kMin);
    EXPECT_NEAR(z.spanHz, 1.6384e6, 1e-3);
    EXPECT_NEAR(pxToHz(750.0, z, kW), f, 1e-3);

    View edge = zoomAround(full, 990.0, kW, 0.1, kBand, kMin);
    EXPECT_LE(edge.offsetHz + edge.spanHz / 2.0, kBand / 2.0 + 1e-6);
    EXPECT_GE(edge.offsetHz - edge.spanHz / 2.0, -kBand / 2.0 - 1e-6);
    EXPECT_NEAR(edge.spanHz, 0.1 * kBand, 1e-6);
    // Zooming out past the band returns the full band.
    View out = zoomAround(z, 300.0, kW, 5.0, kBand, kMin);
    EXPECT_EQ(out.spanHz, kBand);
    EXPECT_EQ(out.offsetHz, 0.0);
}

TEST(View, PanClampsAtBandEdge) {
    const View v{0.9e6, 0.2e6};
    View p = panByPx(v, -500.0, kW, kBand, kMin);
    EXPECT_NEAR(p.offsetHz, 0.924e6, 1e-6);
    View q = panByPx({0.0, 0.2e6}, 100.0, kW, kBand, kMin);  // drag right: offset decreases
    EXPECT_NEAR(q.offsetHz, -0.02e6, 1e-6);
    View full = panByPx({0.0, kBand}, 321.0, kW, kBand, kMin);
    EXPECT_EQ(full.offsetHz, 0.0);
}

TEST(View, WheelFactor) {
    EXPECT_NEAR(wheelZoomFactor(-240.0), 1.5625, 1e-12);
    EXPECT_NEAR(wheelZoomFactor(120.0), 0.8, 1e-12);
}

TEST(View, ZoomOutClampsOffsetAtBandEdge) {
    // Cursor at the left edge, zoom out x3: unclamped offset would be 1.1e6; the band allows (2.048e6 - 0.6e6) / 2.
    const View z = zoomAround({0.9e6, 0.2e6}, 0.0, kW, 3.0, kBand, kMin);
    EXPECT_NEAR(z.spanHz, 0.6e6, 1e-6);
    EXPECT_NEAR(z.offsetHz, 0.724e6, 1e-6);
}

TEST(View, NonFiniteOffsetGivesFullBand) {
    for (double bad : {std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity()}) {
        const View v = clampView({bad, 1e6}, kBand, kMin);
        EXPECT_EQ(v.offsetHz, 0.0);
        EXPECT_EQ(v.spanHz, kBand);
    }
}
