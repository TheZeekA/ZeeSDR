// SPDX-License-Identifier: GPL-3.0-or-later
// zeesdr::tuning: the headless port of SDR++'s GUI tuner (core/src/gui/tuner.cpp) as pure functions.
// Geometry unless stated: band 2.4 MHz around 100 MHz, full view, centre-referenced VFO 200 kHz wide at offset 0.
#include <gtest/gtest.h>
#include <zeesdr/tuning/tuner.h>
#include <cmath>

using namespace zeesdr;
using namespace zeesdr::tuning;

namespace {
Geometry geometry(double viewSpan = 2.4e6, double viewOffset = 0) {
    Geometry g{};
    g.centerHz = 100e6;
    g.spanHz = 2.4e6;
    g.viewOffsetHz = viewOffset;
    g.viewSpanHz = viewSpan;
    g.vfoGeneralOffsetHz = 0;
    g.vfoCenterOffsetHz = 0;
    g.vfoBandwidthHz = 200e3;
    return g;
}
}  // namespace

TEST(Tuner, InViewMovesVfoOnly) {
    Plan p = planNormal(geometry(), 100.5e6);
    EXPECT_FALSE(p.retune);
    EXPECT_DOUBLE_EQ(p.centerHz, 100e6);
    EXPECT_DOUBLE_EQ(p.vfoGeneralOffsetHz, 0.5e6);
    EXPECT_DOUBLE_EQ(p.viewOffsetHz, 0);
}

// Upstream: the VFO would leave the top of the band, so the centre moves up and the VFO lands a tenth of the view
// above the bottom edge: offset bw/2 - span/2 + view/10 = -860 kHz, centre = target + 860 kHz.
TEST(Tuner, AboveBandRetunes) {
    Plan p = planNormal(geometry(), 101.5e6);
    EXPECT_TRUE(p.retune);
    EXPECT_DOUBLE_EQ(p.centerHz, 102.36e6);
    EXPECT_DOUBLE_EQ(p.vfoGeneralOffsetHz, -860e3);
    EXPECT_DOUBLE_EQ(p.centerHz + p.vfoGeneralOffsetHz, 101.5e6);
    EXPECT_DOUBLE_EQ(p.viewOffsetHz, 0);
}

TEST(Tuner, BelowBandRetunes) {
    Plan p = planNormal(geometry(), 98.5e6);
    EXPECT_TRUE(p.retune);
    EXPECT_DOUBLE_EQ(p.centerHz, 97.64e6);
    EXPECT_DOUBLE_EQ(p.vfoGeneralOffsetHz, 860e3);
    EXPECT_DOUBLE_EQ(p.viewOffsetHz, 0);
}

// Zoomed to 600 kHz around the centre: the VFO (300..500 kHz) leaves the view upwards, so the view follows it
// (view offset = vfoBottom + view/2 - view/10 = 540 kHz) without a retune.
TEST(Tuner, ZoomedViewFollowsVfo) {
    Plan p = planNormal(geometry(600e3), 100.4e6);
    EXPECT_FALSE(p.retune);
    EXPECT_DOUBLE_EQ(p.viewOffsetHz, 540e3);
    EXPECT_DOUBLE_EQ(p.vfoGeneralOffsetHz, 400e3);
    EXPECT_DOUBLE_EQ(p.centerHz, 100e6);
}

// Zoomed, retuning upwards: the view is put against the bottom of the band (where the VFO lands).
TEST(Tuner, ZoomedRetunePutsViewAtVfoSide) {
    Plan p = planNormal(geometry(600e3), 101.5e6);
    EXPECT_TRUE(p.retune);
    EXPECT_DOUBLE_EQ(p.viewOffsetHz, 300e3 - 1.2e6);
    EXPECT_DOUBLE_EQ(p.vfoGeneralOffsetHz, 100e3 - 1.2e6 + 60e3);
    EXPECT_DOUBLE_EQ(p.centerHz + p.vfoGeneralOffsetHz, 101.5e6);
}

TEST(Tuner, CenterModeRecentres) {
    Plan p = planCenter(geometry(600e3, 300e3), 100.7e6);
    EXPECT_TRUE(p.retune);
    EXPECT_DOUBLE_EQ(p.centerHz, 100.7e6);
    EXPECT_DOUBLE_EQ(p.vfoGeneralOffsetHz, 0);
    EXPECT_DOUBLE_EQ(p.viewOffsetHz, 0);
}

// A lower-referenced VFO (USB): its general offset is its lower edge, 100 kHz below its centre. After any plan the
// reference point (not the passband centre) is on the target.
TEST(Tuner, LowerReferenceKeepsTargetOnReference) {
    VfoState v;
    v.reference = VfoRef::Lower;
    v.offsetHz = 0;
    v.bandwidthHz = 200e3;
    Geometry g = geometry();
    g.vfoGeneralOffsetHz = v.offsetHz;
    g.vfoCenterOffsetHz = centerOffsetOf(v);
    EXPECT_DOUBLE_EQ(g.vfoCenterOffsetHz, 100e3);

    Plan far = planNormal(g, 101.5e6);
    EXPECT_TRUE(far.retune);
    EXPECT_DOUBLE_EQ(far.centerHz + far.vfoGeneralOffsetHz, 101.5e6);
    // The passband (general offset + bw/2 .. + bw) stays inside the band
    EXPECT_GE(far.vfoGeneralOffsetHz, -1.2e6);
    EXPECT_LE(far.vfoGeneralOffsetHz + 200e3, 1.2e6);

    Plan nearby = planNormal(g, 100.3e6);
    EXPECT_FALSE(nearby.retune);
    EXPECT_DOUBLE_EQ(nearby.centerHz + nearby.vfoGeneralOffsetHz, 100.3e6);

    Plan below = planNormal(g, 98.5e6);
    EXPECT_TRUE(below.retune);
    EXPECT_DOUBLE_EQ(below.centerHz + below.vfoGeneralOffsetHz, 98.5e6);

    Plan centre = planCenter(g, 100.7e6);
    EXPECT_DOUBLE_EQ(centre.centerHz + centre.vfoGeneralOffsetHz, 100.7e6);
}

TEST(Tuner, Snap) {
    EXPECT_DOUBLE_EQ(snap(100.5004e6, 100e3), 100.5e6);
    EXPECT_DOUBLE_EQ(snap(100.56e6, 100e3), 100.6e6);
    EXPECT_DOUBLE_EQ(snap(100.5004e6, 0), 100.5004e6);
    EXPECT_DOUBLE_EQ(snap(100.5004e6, -5), 100.5004e6);
}

TEST(Tuner, CenterOffsetOfEachReference) {
    VfoState v;
    v.offsetHz = 1000;
    v.bandwidthHz = 200;
    v.reference = VfoRef::Lower;
    EXPECT_DOUBLE_EQ(centerOffsetOf(v), 1100);
    v.reference = VfoRef::Upper;
    EXPECT_DOUBLE_EQ(centerOffsetOf(v), 900);
    v.reference = VfoRef::Center;
    EXPECT_DOUBLE_EQ(centerOffsetOf(v), 1000);
}

// The one clamp (restore, tune, re-clamp): the passband stays inside the band; it works on the centre offset, so a
// sideband VFO is clamped by its passband, not by its reference point.
TEST(Tuner, ClampOffsetIntoBand) {
    VfoState v;
    v.bandwidthHz = 200e3;
    v.reference = VfoRef::Center;
    EXPECT_DOUBLE_EQ(clampOffsetIntoBand(v, 500e3, 2.4e6), 500e3);
    EXPECT_DOUBLE_EQ(clampOffsetIntoBand(v, 1.19e6, 2.4e6), 1.1e6);
    EXPECT_DOUBLE_EQ(clampOffsetIntoBand(v, -5e6, 2.4e6), -1.1e6);
    v.reference = VfoRef::Lower;  // reference = lower edge: passband [off, off + 200 kHz]
    EXPECT_DOUBLE_EQ(clampOffsetIntoBand(v, 1.1e6, 2.4e6), 1.0e6);
    EXPECT_DOUBLE_EQ(clampOffsetIntoBand(v, -1.2e6, 2.4e6), -1.2e6);
    v.reference = VfoRef::Upper;  // passband [off - 200 kHz, off]
    EXPECT_DOUBLE_EQ(clampOffsetIntoBand(v, -1.1e6, 2.4e6), -1.0e6);
    v.reference = VfoRef::Center;
    v.bandwidthHz = 3e6;  // wider than the band: centred
    EXPECT_DOUBLE_EQ(clampOffsetIntoBand(v, 400e3, 2.4e6), 0);
    EXPECT_DOUBLE_EQ(clampCenterOffsetIntoBand(1.3e6, 200e3, 2.4e6), 1.1e6);
}

// Fixed-centre source: the VFO moves inside the band (the view follows); a target outside the band is refused.
TEST(Tuner, LockedMovesVfoInsideBandOrRefuses) {
    auto in = planLocked(geometry(), 100.5e6);
    ASSERT_TRUE(in.has_value());
    EXPECT_FALSE(in->retune);
    EXPECT_DOUBLE_EQ(in->centerHz, 100e6);
    EXPECT_DOUBLE_EQ(in->vfoGeneralOffsetHz, 500e3);
    EXPECT_FALSE(planLocked(geometry(), 101.5e6).has_value());
    EXPECT_FALSE(planLocked(geometry(), 98.7e6).has_value());

    // Near the edge: the reference point is in the band, the passband is pulled back inside it
    auto edge = planLocked(geometry(), 101.15e6);
    ASSERT_TRUE(edge.has_value());
    EXPECT_DOUBLE_EQ(edge->vfoGeneralOffsetHz, 1.1e6);

    // Zoomed: the view follows the VFO, and is kept inside the band
    auto zoomed = planLocked(geometry(600e3), 100.4e6);
    ASSERT_TRUE(zoomed.has_value());
    EXPECT_DOUBLE_EQ(zoomed->viewOffsetHz, 540e3);
    auto zoomedEdge = planLocked(geometry(600e3), 101.1e6);
    ASSERT_TRUE(zoomedEdge.has_value());
    EXPECT_DOUBLE_EQ(zoomedEdge->viewOffsetHz, 900e3);
}

TEST(Tuner, ClampViewOffset) {
    EXPECT_DOUBLE_EQ(clampViewOffset(2e6, 600e3, 2.4e6), 900e3);
    EXPECT_DOUBLE_EQ(clampViewOffset(-2e6, 600e3, 2.4e6), -900e3);
    EXPECT_DOUBLE_EQ(clampViewOffset(100e3, 600e3, 2.4e6), 100e3);
    EXPECT_DOUBLE_EQ(clampViewOffset(100e3, 2.4e6, 2.4e6), 0);
}
