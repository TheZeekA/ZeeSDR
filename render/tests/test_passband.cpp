// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/passband.h"

#include <gtest/gtest.h>

using namespace zsr;

namespace {
VfoGeom geom(double o, double bw, int ref, double minBw = 0, double maxBw = 0, bool locked = false) {
    return VfoGeom{o, bw, ref, minBw, maxBw, locked};
}
}  // namespace

TEST(Passband, ReferencePoints) {
    Passband p0 = passbandOf(geom(10e3, 3e3, 0));
    EXPECT_DOUBLE_EQ(p0.lowHz, 10e3);
    EXPECT_DOUBLE_EQ(p0.highHz, 13e3);
    Passband p1 = passbandOf(geom(10e3, 3e3, 1));
    EXPECT_DOUBLE_EQ(p1.lowHz, 8.5e3);
    EXPECT_DOUBLE_EQ(p1.highHz, 11.5e3);
    Passband p2 = passbandOf(geom(10e3, 3e3, 2));
    EXPECT_DOUBLE_EQ(p2.lowHz, 7e3);
    EXPECT_DOUBLE_EQ(p2.highHz, 10e3);
    EXPECT_DOUBLE_EQ(centerOffsetOf(geom(10e3, 3e3, 0)), 11.5e3);
    EXPECT_DOUBLE_EQ(centerOffsetOf(geom(10e3, 3e3, 1)), 10e3);
    EXPECT_DOUBLE_EQ(centerOffsetOf(geom(10e3, 3e3, 2)), 8.5e3);
}

TEST(Passband, DragCentreEdgeSymmetric) {
    EdgeDrag d = dragEdge(geom(0, 200e3, 1), Edge::High, 150e3);
    EXPECT_DOUBLE_EQ(d.bandwidthHz, 300e3);
    EXPECT_DOUBLE_EQ(d.offsetHz, 0);
}

TEST(Passband, DragLowerRefLowEdgeKeepsHighEdge) {
    EdgeDrag d = dragEdge(geom(0, 3e3, 0), Edge::Low, -1e3);
    EXPECT_DOUBLE_EQ(d.bandwidthHz, 4e3);
    EXPECT_DOUBLE_EQ(d.offsetHz, -1e3);
}

TEST(Passband, DragLowerRefHighEdge) {
    EdgeDrag d = dragEdge(geom(1e3, 3e3, 0), Edge::High, 6e3);
    EXPECT_DOUBLE_EQ(d.bandwidthHz, 5e3);
    EXPECT_DOUBLE_EQ(d.offsetHz, 1e3);
}

TEST(Passband, DragUpperRef) {
    // passband [7k, 10k], o = 10k
    EdgeDrag lo = dragEdge(geom(10e3, 3e3, 2), Edge::Low, 5e3);
    EXPECT_DOUBLE_EQ(lo.bandwidthHz, 5e3);
    EXPECT_DOUBLE_EQ(lo.offsetHz, 10e3);
    EdgeDrag hi = dragEdge(geom(10e3, 3e3, 2), Edge::High, 12e3);
    EXPECT_DOUBLE_EQ(hi.bandwidthHz, 5e3);
    EXPECT_DOUBLE_EQ(hi.offsetHz, 12e3);
}

TEST(Passband, DragClampsToMinMax) {
    EXPECT_DOUBLE_EQ(dragEdge(geom(0, 200e3, 1, 1000, 400000), Edge::High, 300e3).bandwidthHz, 400000);
    EXPECT_DOUBLE_EQ(dragEdge(geom(0, 200e3, 1, 1000, 400000), Edge::High, 100).bandwidthHz, 1000);
    EXPECT_DOUBLE_EQ(dragEdge(geom(0, 2000, 1, 5000, 3000), Edge::High, 100).bandwidthHz, 3000);
    EXPECT_DOUBLE_EQ(dragEdge(geom(0, 2000, 1, 5000, 3000), Edge::High, 90e3).bandwidthHz, 3000);
}

TEST(Passband, DragUnboundedWhenMaxBwZero) {
    EXPECT_DOUBLE_EQ(dragEdge(geom(0, 0, 1), Edge::High, 250e3).bandwidthHz, 500e3);
    EXPECT_DOUBLE_EQ(dragEdge(geom(0, 0, 1), Edge::High, -250e3).bandwidthHz, 500e3);
    EdgeDrag d = dragEdge(geom(0, 3e3, 0), Edge::Low, 5e3);  // past the high edge at 3k
    EXPECT_DOUBLE_EQ(d.bandwidthHz, 0);
    EXPECT_DOUBLE_EQ(d.offsetHz, 3e3);
}

TEST(Passband, ZeroWidthVfoHasNoEdges) {
    View v{0, 1000};  // 1 Hz per px at width 1000 -> centre at px 500
    VfoGeom g = geom(0, 0, 1);
    EXPECT_EQ(hitTestVfo(g, 500, v, 1000, 1.0), VfoHit::Body);
    EXPECT_EQ(hitTestVfo(g, 494, v, 1000, 1.0), VfoHit::Body);
    EXPECT_EQ(hitTestVfo(g, 506, v, 1000, 1.0), VfoHit::Body);
    EXPECT_EQ(hitTestVfo(g, 493, v, 1000, 1.0), VfoHit::None);
    EXPECT_EQ(hitTestVfo(g, 507, v, 1000, 1.0), VfoHit::None);
}

TEST(Passband, HitTestZones) {
    View v{0, 1000};  // 1 Hz per px; passband [-100, 100] -> px [400, 600]
    VfoGeom g = geom(0, 200, 1);
    EXPECT_EQ(hitTestVfo(g, 400, v, 1000, 1.0), VfoHit::LowEdge);
    EXPECT_EQ(hitTestVfo(g, 394, v, 1000, 1.0), VfoHit::LowEdge);
    EXPECT_EQ(hitTestVfo(g, 406, v, 1000, 1.0), VfoHit::LowEdge);
    EXPECT_EQ(hitTestVfo(g, 500, v, 1000, 1.0), VfoHit::Body);
    EXPECT_EQ(hitTestVfo(g, 594, v, 1000, 1.0), VfoHit::HighEdge);
    EXPECT_EQ(hitTestVfo(g, 606, v, 1000, 1.0), VfoHit::HighEdge);
    EXPECT_EQ(hitTestVfo(g, 607, v, 1000, 1.0), VfoHit::None);
    EXPECT_EQ(hitTestVfo(g, 393, v, 1000, 1.0), VfoHit::None);
    // DPI scales the zones: 6 DIP at 2x is 12 px.
    EXPECT_EQ(hitTestVfo(g, 388, v, 1000, 2.0), VfoHit::LowEdge);
    EXPECT_EQ(hitTestVfo(g, 387, v, 1000, 2.0), VfoHit::None);
    // Narrow (< 18 DIP): Body only.
    VfoGeom narrow = geom(0, 17, 1);
    EXPECT_EQ(hitTestVfo(narrow, 500, v, 1000, 1.0), VfoHit::Body);
    EXPECT_EQ(hitTestVfo(narrow, 492, v, 1000, 1.0), VfoHit::Body);
    EXPECT_NE(hitTestVfo(narrow, 495, v, 1000, 1.0), VfoHit::LowEdge);
    EXPECT_NE(hitTestVfo(narrow, 505, v, 1000, 1.0), VfoHit::HighEdge);
    // Locked: no edge hits.
    VfoGeom locked = geom(0, 200, 1, 0, 0, true);
    EXPECT_EQ(hitTestVfo(locked, 400, v, 1000, 1.0), VfoHit::Body);
    EXPECT_EQ(hitTestVfo(locked, 600, v, 1000, 1.0), VfoHit::Body);
    EXPECT_EQ(hitTestVfo(locked, 700, v, 1000, 1.0), VfoHit::None);
}

TEST(Passband, DragLowerRefLowEdgeClampedByMaxBw) {
    EdgeDrag d = dragEdge(geom(0, 3e3, 0, 0, 4e3), Edge::Low, -10e3);  // high edge fixed at 3k
    EXPECT_DOUBLE_EQ(d.bandwidthHz, 4e3);
    EXPECT_DOUBLE_EQ(d.offsetHz, -1e3);  // o = high - bw
}

TEST(Passband, DragUpperRefAcrossFixedEdgeGivesZero) {
    // passband [7k, 10k], o = 10k, bw 3k
    EdgeDrag hi = dragEdge(geom(10e3, 3e3, 2), Edge::High, 5e3);  // past the fixed low edge
    EXPECT_DOUBLE_EQ(hi.bandwidthHz, 0);
    EXPECT_DOUBLE_EQ(hi.offsetHz, 7e3);
    EdgeDrag lo = dragEdge(geom(10e3, 3e3, 2), Edge::Low, 12e3);  // past the fixed high edge
    EXPECT_DOUBLE_EQ(lo.bandwidthHz, 0);
    EXPECT_DOUBLE_EQ(lo.offsetHz, 10e3);
}

TEST(Passband, MinBwIgnoredWhenMaxBwZero) {
    EXPECT_DOUBLE_EQ(dragEdge(geom(0, 2e3, 1, 5000, 0), Edge::High, 100).bandwidthHz, 200);
}
