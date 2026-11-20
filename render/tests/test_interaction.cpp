// SPDX-License-Identifier: GPL-3.0-or-later
// Interaction (Task 12): pure, InputContext 1000 x 800, band 2.048 MHz, centre 100 MHz, 65536 bins. The wheel and
// pinch tests start from the full band; the pan, fling and key-pan tests start from {0, 0.5 MHz} (at the full band
// every pan clamps to 0).
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>
#include <vector>

#include "core/host_data.h"
#include "core/interaction.h"
#include "core/layout.h"
#include "core/view.h"
#include "zeesdr_render.h"

using namespace zsr;

namespace {

constexpr double kBand = 2.048e6;
constexpr double kCenter = 100e6;
constexpr double kW = 1000.0;
constexpr float kWfY = 500.0f;  // a row inside the waterfall
constexpr int kVkLeft = 0x25, kVkRight = 0x27, kVkAdd = 0x6B, kVkSubtract = 0x6D;

const char* kRadio =
    R"([{"name":"Radio","offsetHz":0,"bandwidthHz":200000,"minBw":1000,"maxBw":400000,"snapInterval":100000,)"
    R"("reference":1,"bandwidthLocked":false,"selected":true}])";

std::vector<VfoInfo> vfosFrom(const std::string& json) {
    std::vector<VfoInfo> v;
    std::string err;
    EXPECT_TRUE(parseVfoList(json, v, err)) << err;
    return v;
}

struct Fixture {
    std::vector<VfoInfo> vfos = vfosFrom(kRadio);
    std::vector<Bookmark> bookmarks;
    std::vector<BandSegment> bands;
    InputContext ctx(float split = 0.3f) const {
        InputContext c;
        c.centerHz = kCenter;
        c.bandSpanHz = kBand;
        c.bins = 65536;
        c.layout = computeLayout(1000, 800, 1.0f, split, true);
        c.dpiScale = 1.0f;
        c.vfos = &vfos;
        c.bookmarks = &bookmarks;
        c.bands = &bands;
        c.doubleClickSec = 0.5;
        c.doubleClickPx = 4;
        c.split = split;
        return c;
    }
};

zsr_pointer_event ev(int kind, float x, float y, double tSec, float delta = 0, uint32_t mods = 0,
                     int device = ZSR_DEV_MOUSE) {
    zsr_pointer_event e{};
    e.struct_size = sizeof e;
    e.kind = kind;
    e.device = device;
    e.x = x;
    e.y = y;
    e.modifiers = mods;
    e.wheel_delta = delta;
    e.time_us = static_cast<int64_t>(std::llround(tSec * 1e6));
    return e;
}

std::vector<Request> ofKind(const std::vector<Request>& rs, int kind) {
    std::vector<Request> out;
    for (const Request& r : rs)
        if (r.kind == kind) out.push_back(r);
    return out;
}
size_t countKind(const std::vector<Request>& rs, int kind) { return ofKind(rs, kind).size(); }

const View kFull{0.0, kBand};
double hzPx(double offsetHz, const View& v) { return hzToPx(offsetHz, v, kW); }

// Ticks every 10 ms from t0 until nothing animates (at most maxSec); returns the time of the last tick.
double settle(Interaction& it, const InputContext& c, std::vector<Request>& out, double t0, double maxSec = 5.0) {
    double t = t0;
    for (int i = 0; i < static_cast<int>(maxSec / 0.01); ++i) {
        t = t0 + 0.01 * (i + 1);
        it.tick(t, c, out);
        if (!it.animating()) break;
    }
    return t;
}

// A left-button drag from x0 to x1 at y in `steps` 10 ms steps starting at t0, ticking after every event.
void drag(Interaction& it, const InputContext& c, std::vector<Request>& out, float x0, float x1, float y, double t0,
          int steps, bool up = true) {
    it.pointer(ev(ZSR_PTR_DOWN, x0, y, t0), c, out);
    it.tick(t0, c, out);
    for (int k = 1; k <= steps; ++k) {
        const double t = t0 + 0.01 * k;
        it.pointer(ev(ZSR_PTR_MOVE, x0 + (x1 - x0) * k / steps, y, t), c, out);
        it.tick(t, c, out);
    }
    if (up) it.pointer(ev(ZSR_PTR_UP, x1, y, t0 + 0.01 * steps), c, out);
}

}  // namespace

TEST(Interaction, WheelZoomsAroundCursor) {
    Fixture f;
    const InputContext c = f.ctx();
    Interaction it;
    std::vector<Request> out;
    it.tick(0.0, c, out);
    EXPECT_EQ(it.view().spanHz, kBand);
    const double fA = pxToHz(750.0, kFull, kW);
    it.pointer(ev(ZSR_PTR_WHEEL, 750.0f, kWfY, 0.0, 120.0f, ZSR_MOD_CTRL), c, out);  // Ctrl: zoom (ABI v3)
    for (int i = 1; i <= 30; ++i) {  // 300 ms
        std::vector<Request> tickOut;
        const View v = it.tick(0.01 * i, c, tickOut);
        EXPECT_NEAR(pxToHz(750.0, v, kW), fA, 1.0) << "tick " << i;  // R33: at every tick
        EXPECT_LE(countKind(tickOut, ZSR_REQ_VIEW), 1u) << "tick " << i;
        out.insert(out.end(), tickOut.begin(), tickOut.end());
    }
    EXPECT_NEAR(it.view().spanHz, 1.6384e6, 1.0);
    const auto views = ofKind(out, ZSR_REQ_VIEW);
    ASSERT_FALSE(views.empty());
    EXPECT_EQ(views.back().a, it.view().offsetHz);
    EXPECT_EQ(views.back().b, it.view().spanHz);
    EXPECT_FALSE(it.animating());
}

TEST(Interaction, DragPansThenFlings) {
    Fixture f;
    f.vfos.clear();  // the fixture VFO covers x 300..700 at this view: pan in empty space
    const InputContext c = f.ctx();
    Interaction it;
    std::vector<Request> out;
    it.setHostView({0, 0.5e6}, false);
    it.tick(0.0, c, out);
    EXPECT_EQ(countKind(out, ZSR_REQ_VIEW), 0u);
    drag(it, c, out, 500.0f, 400.0f, kWfY, 0.0, 10);
    EXPECT_NEAR(it.view().offsetHz, 100 * 0.5e6 / 1000, 1.0);  // +50 kHz at release
    double t = 0.1;
    for (int i = 0; i < 10; ++i) {  // 100 ms of ticks
        std::vector<Request> tickOut;
        it.tick(t += 0.01, c, tickOut);
        EXPECT_LE(countKind(tickOut, ZSR_REQ_VIEW), 1u);
        out.insert(out.end(), tickOut.begin(), tickOut.end());
    }
    EXPECT_GT(it.view().offsetHz, 50e3 + 1000.0) << "the fling continues the motion";
    for (int i = 0; i < 500 && it.animating(); ++i) {
        std::vector<Request> tickOut;
        it.tick(t += 0.01, c, tickOut);
        EXPECT_LE(countKind(tickOut, ZSR_REQ_VIEW), 1u);
        out.insert(out.end(), tickOut.begin(), tickOut.end());
    }
    EXPECT_FALSE(it.animating()) << "the fling settles";
    const auto views = ofKind(out, ZSR_REQ_VIEW);
    ASSERT_FALSE(views.empty());
    EXPECT_EQ(views.back().a, it.view().offsetHz);
    EXPECT_EQ(views.back().b, 0.5e6);
    std::vector<Request> after;
    it.tick(t + 0.5, c, after);
    EXPECT_TRUE(after.empty());
}

TEST(Interaction, SmallMoveIsNotDrag) {
    Fixture f;
    f.vfos.clear();
    const InputContext c = f.ctx();
    Interaction it;
    std::vector<Request> out;
    it.setHostView({0, 0.5e6}, false);
    it.pointer(ev(ZSR_PTR_DOWN, 700.0f, kWfY, 0.0), c, out);
    it.pointer(ev(ZSR_PTR_MOVE, 703.0f, kWfY, 0.02), c, out);
    it.tick(0.02, c, out);
    it.pointer(ev(ZSR_PTR_UP, 703.0f, kWfY, 0.04), c, out);
    settle(it, c, out, 0.04);
    EXPECT_EQ(countKind(out, ZSR_REQ_VIEW), 0u);
    EXPECT_EQ(it.view().offsetHz, 0.0);
}

TEST(Interaction, DoubleClickTunesSelectedVfo) {
    Fixture f;
    const InputContext c = f.ctx();
    Interaction it;
    std::vector<Request> out;
    it.tick(0.0, c, out);
    for (double t0 : {0.0, 0.2}) {
        it.pointer(ev(ZSR_PTR_DOWN, 600.0f, kWfY, t0), c, out);
        it.pointer(ev(ZSR_PTR_UP, 600.0f, kWfY, t0 + 0.05), c, out);
    }
    const auto tunes = ofKind(out, ZSR_REQ_TUNE);
    ASSERT_EQ(tunes.size(), 1u);
    EXPECT_EQ(tunes[0].vfo, "Radio");
    // beta.6: 2.3 px from the VFO's 100 kHz grid, so it lands on 100.2 MHz, exactly (b = 1)
    EXPECT_DOUBLE_EQ(tunes[0].a, 100200000.0);
    EXPECT_DOUBLE_EQ(tunes[0].b, 1.0);
    // Two clicks too far apart in time are not a double-click.
    out.clear();
    it.pointer(ev(ZSR_PTR_DOWN, 600.0f, kWfY, 2.0), c, out);
    it.pointer(ev(ZSR_PTR_UP, 600.0f, kWfY, 2.05), c, out);
    it.pointer(ev(ZSR_PTR_DOWN, 600.0f, kWfY, 2.7), c, out);
    it.pointer(ev(ZSR_PTR_UP, 600.0f, kWfY, 2.75), c, out);
    EXPECT_EQ(countKind(out, ZSR_REQ_TUNE), 0u);
}

TEST(Interaction, DoubleClickNoVfoTunesCentre) {
    Fixture f;
    f.vfos.clear();
    const InputContext c = f.ctx();
    Interaction it;
    std::vector<Request> out;
    for (double t0 : {0.0, 0.2}) {
        it.pointer(ev(ZSR_PTR_DOWN, 600.0f, 100.0f, t0), c, out);  // in the spectrum this time
        it.pointer(ev(ZSR_PTR_UP, 600.0f, 100.0f, t0 + 0.05), c, out);
    }
    const auto tunes = ofKind(out, ZSR_REQ_TUNE);
    ASSERT_EQ(tunes.size(), 1u);
    EXPECT_EQ(tunes[0].vfo, "");
    // beta.6: no snap grid: the clicked frequency on a grid finer than a pixel (2048 Hz here)
    EXPECT_NEAR(tunes[0].a, kCenter + pxToHz(600.0, kFull, kW), 1024.0);
    EXPECT_DOUBLE_EQ(tunes[0].b, 1.0);
}

TEST(Interaction, EdgeDragChangesBandwidth) {
    Fixture f;
    const InputContext c = f.ctx();
    {
        Interaction it;
        std::vector<Request> out;
        it.setHostVfos(f.vfos);
        const float x0 = static_cast<float>(hzPx(100e3, kFull));
        drag(it, c, out, x0, x0 + static_cast<float>(50000.0 * 1000.0 / kBand), kWfY, 0.0, 5);
        const auto bws = ofKind(out, ZSR_REQ_VFO_BANDWIDTH);
        ASSERT_FALSE(bws.empty());
        EXPECT_NEAR(bws.back().a, 300000.0, 4100.0);
        EXPECT_EQ(bws.back().b, 0.0);
        EXPECT_EQ(bws.back().vfo, "Radio");
        EXPECT_EQ(countKind(out, ZSR_REQ_VFO_OFFSET), 0u);
        EXPECT_EQ(countKind(out, ZSR_REQ_VIEW), 0u) << "an edge drag does not pan";
        EXPECT_NEAR(it.displayedVfos(f.vfos)[0].geom.bandwidthHz, bws.back().a, 1e-6) << "previewed locally";
    }
    {
        Interaction it;
        std::vector<Request> out;
        const float x0 = static_cast<float>(hzPx(100e3, kFull));
        drag(it, c, out, x0, x0 + static_cast<float>(300000.0 * 1000.0 / kBand), kWfY, 0.0, 5);
        const auto bws = ofKind(out, ZSR_REQ_VFO_BANDWIDTH);
        ASSERT_FALSE(bws.empty());
        EXPECT_EQ(bws.back().a, 400000.0);  // maxBw
    }
}

TEST(Interaction, BodyDragMovesVfo) {
    Fixture f;
    const InputContext c = f.ctx();
    Interaction it;
    std::vector<Request> out;
    it.setHostVfos(f.vfos);
    it.pointer(ev(ZSR_PTR_DOWN, 500.0f, kWfY, 0.0), c, out);
    for (int k = 1; k <= 10; ++k) {
        it.pointer(ev(ZSR_PTR_MOVE, 500.0f + 10.0f * k, kWfY, 0.01 * k), c, out);
        std::vector<Request> tickOut;
        it.tick(0.01 * k, c, tickOut);
        EXPECT_LE(countKind(tickOut, ZSR_REQ_VFO_OFFSET), 1u);
        out.insert(out.end(), tickOut.begin(), tickOut.end());
    }
    EXPECT_NEAR(it.displayedVfoOffset("Radio"), 100 * kBand / kW, 1e-6) << "previewed during the drag";
    it.pointer(ev(ZSR_PTR_UP, 600.0f, kWfY, 0.1), c, out);
    const auto offs = ofKind(out, ZSR_REQ_VFO_OFFSET);
    ASSERT_FALSE(offs.empty());
    EXPECT_NEAR(offs.back().a, 100 * kBand / kW, 1e-6);
    EXPECT_EQ(offs.back().vfo, "Radio");
    EXPECT_EQ(countKind(out, ZSR_REQ_VIEW), 0u);
    EXPECT_EQ(countKind(out, ZSR_REQ_TUNE), 0u);
}

TEST(Interaction, LockedBandwidthHasNoHandles) {
    Fixture f;
    f.vfos[0].geom.bandwidthLocked = true;
    const InputContext c = f.ctx();
    Interaction it;
    std::vector<Request> out;
    const float x0 = static_cast<float>(hzPx(100e3, kFull));
    drag(it, c, out, x0, x0 + 30.0f, kWfY, 0.0, 5);
    EXPECT_GT(countKind(out, ZSR_REQ_VFO_OFFSET), 0u);
    EXPECT_EQ(countKind(out, ZSR_REQ_VFO_BANDWIDTH), 0u);
}

TEST(Interaction, TruncatedNameSendsNoRequests) {
    Fixture f;
    f.vfos = vfosFrom(R"([{"name":")" + std::string(200, 'n') +
                      R"(","offsetHz":0,"bandwidthHz":200000,"reference":1,"selected":true}])");
    ASSERT_TRUE(f.vfos[0].nameTruncated);
    const InputContext c = f.ctx();
    Interaction it;
    std::vector<Request> out;
    drag(it, c, out, 500.0f, 600.0f, kWfY, 0.0, 10);  // body drag
    settle(it, c, out, 0.1);
    for (double t0 : {1.0, 1.2}) {  // double-click on the body
        it.pointer(ev(ZSR_PTR_DOWN, 500.0f, kWfY, t0), c, out);
        it.pointer(ev(ZSR_PTR_UP, 500.0f, kWfY, t0 + 0.05), c, out);
    }
    for (double t0 : {2.0, 2.2}) {  // and elsewhere: the selected VFO is the truncated one
        it.pointer(ev(ZSR_PTR_DOWN, 700.0f, kWfY, t0), c, out);
        it.pointer(ev(ZSR_PTR_UP, 700.0f, kWfY, t0 + 0.05), c, out);
    }
    settle(it, c, out, 2.3);
    EXPECT_EQ(out.size(), countKind(out, ZSR_REQ_CURSOR)) << "only cursor shapes";
    // It is still hit-tested for the hover cursor.
    std::vector<Request> cur;
    Interaction it2;
    it2.pointer(ev(ZSR_PTR_MOVE, static_cast<float>(hzPx(100e3, kFull)), kWfY, 0.0), c, cur);
    ASSERT_EQ(cur.size(), 1u);
    EXPECT_EQ(cur[0].a, ZSR_CURSOR_SIZE_WE);
}

TEST(Interaction, PinchZoomsAroundCentroid) {
    Fixture f;
    const InputContext c = f.ctx();
    Interaction it;
    std::vector<Request> out;
    it.tick(0.0, c, out);
    const double fA = pxToHz(250.0, kFull, kW);
    it.manipulation(2.0f, 0.0f, 250.0f, kWfY, c, out);
    for (int i = 1; i <= 100 && (i == 1 || it.animating()); ++i) {
        const View v = it.tick(0.01 * i, c, out);
        EXPECT_NEAR(pxToHz(250.0, v, kW), fA, 1.0) << "tick " << i;
    }
    EXPECT_FALSE(it.animating());
    EXPECT_NEAR(it.view().spanHz, kBand / 2, 1.0);
    EXPECT_NEAR(pxToHz(250.0, it.view(), kW), fA, 1.0);
    EXPECT_GT(countKind(out, ZSR_REQ_VIEW), 0u);
    // A two-finger pan: +100 px moves the content right (the offset decreases by 100 px worth).
    const double off = it.view().offsetHz;
    it.manipulation(1.0f, 100.0f, 500.0f, kWfY, c, out);
    settle(it, c, out, 1.0);
    EXPECT_NEAR(it.view().offsetHz, off - 100 * (kBand / 2) / kW, 1.0);
}

TEST(Interaction, HostViewAnimatesWithoutEcho) {
    Fixture f;
    const InputContext c = f.ctx();
    Interaction it;
    std::vector<Request> out;
    it.setHostView({0, 0.5e6}, false);
    it.tick(0.0, c, out);
    it.setHostView({3e5, 0.5e6}, true);
    for (int i = 1; i <= 18; ++i) {
        const View v = it.tick(0.01 * i, c, out);
        if (i == 5) {
            EXPECT_GT(v.offsetHz, 0.0);
            EXPECT_LT(v.offsetHz, 3e5);
        }
    }
    EXPECT_NEAR(it.view().offsetHz, 3e5, 0.02 * 3e5);  // within 2 % at 180 ms
    settle(it, c, out, 0.18);
    EXPECT_EQ(it.view().offsetHz, 3e5);
    EXPECT_EQ(countKind(out, ZSR_REQ_VIEW), 0u);
    // Not animated: immediate.
    it.setHostView({-2e5, 0.4e6}, false);
    EXPECT_EQ(it.view().offsetHz, -2e5);
    EXPECT_EQ(it.view().spanHz, 0.4e6);
    it.tick(2.0, c, out);
    EXPECT_EQ(countKind(out, ZSR_REQ_VIEW), 0u);
}

TEST(Interaction, VfoTuneTransitionSprings) {
    Fixture f;
    const InputContext c = f.ctx();
    Interaction it;
    std::vector<Request> out;
    it.setHostVfos(f.vfos);
    it.tick(0.0, c, out);
    EXPECT_EQ(it.displayedVfoOffset("Radio"), 0.0);
    std::vector<VfoInfo> moved = f.vfos;
    moved[0].geom.offsetHz = 300e3;
    it.setHostVfos(moved);
    EXPECT_TRUE(it.animating());
    for (int i = 1; i <= 18; ++i) {
        it.tick(0.01 * i, c, out);
        if (i == 5) {
            EXPECT_GT(it.displayedVfoOffset("Radio"), 0.0);
            EXPECT_LT(it.displayedVfoOffset("Radio"), 300e3);
        }
    }
    EXPECT_NEAR(it.displayedVfoOffset("Radio"), 300e3, 0.02 * 300e3);
    EXPECT_NEAR(it.displayedVfos(moved)[0].geom.offsetHz, it.displayedVfoOffset("Radio"), 1e-9);
    settle(it, c, out, 0.18);
    EXPECT_EQ(it.displayedVfoOffset("Radio"), 300e3);
    EXPECT_TRUE(std::isnan(it.displayedVfoOffset("nope")));
    EXPECT_TRUE(out.empty()) << "a host tune sends nothing";
}

TEST(Interaction, KeysPanAndZoom) {
    Fixture f;
    const InputContext c = f.ctx();
    Interaction it;
    std::vector<Request> out;
    it.setHostView({0, 0.5e6}, false);
    it.tick(0.0, c, out);
    it.key(kVkRight, true, 0, c, out);
    it.key(kVkRight, false, 0, c, out);  // key-up does nothing
    double t = settle(it, c, out, 0.0);
    EXPECT_NEAR(it.view().offsetHz, 50e3, 1.0);
    ASSERT_FALSE(ofKind(out, ZSR_REQ_VIEW).empty());
    EXPECT_EQ(ofKind(out, ZSR_REQ_VIEW).back().a, it.view().offsetHz);
    it.key(kVkLeft, true, 0, c, out);
    t = settle(it, c, out, t);
    EXPECT_NEAR(it.view().offsetHz, 0.0, 1.0);
    it.key(kVkAdd, true, 0, c, out);
    t = settle(it, c, out, t);
    EXPECT_NEAR(it.view().spanHz, 0.4e6, 1.0);
    EXPECT_NEAR(it.view().offsetHz, 0.0, 1.0);  // around the view centre
    it.key(kVkSubtract, true, 0, c, out);
    settle(it, c, out, t);
    EXPECT_NEAR(it.view().spanHz, 0.5e6, 1.0);
}

TEST(Interaction, SplitterDragEmitsSplit) {
    Fixture f;
    Interaction it;
    std::vector<Request> out;
    InputContext c = f.ctx(0.3f);
    it.setHostSplit(0.3f);
    ASSERT_NEAR(c.layout.spectrum.bottom(), 240.0f, 1e-3);
    it.pointer(ev(ZSR_PTR_DOWN, 500.0f, 240.0f, 0.0), c, out);
    for (int k = 1; k <= 8; ++k) {
        it.pointer(ev(ZSR_PTR_MOVE, 500.0f, 240.0f + 20.0f * k, 0.01 * k), c, out);
        it.tick(0.01 * k, c, out);
    }
    EXPECT_NEAR(it.split(), 0.5f, 1e-6) << "previewed locally";
    EXPECT_EQ(countKind(out, ZSR_REQ_SPLIT), 0u) << "none before UP";
    it.pointer(ev(ZSR_PTR_UP, 500.0f, 400.0f, 0.09), c, out);
    auto splits = ofKind(out, ZSR_REQ_SPLIT);
    ASSERT_EQ(splits.size(), 1u);
    EXPECT_NEAR(splits[0].a, 0.5, 1e-6);
    EXPECT_EQ(countKind(out, ZSR_REQ_VIEW), 0u);
    EXPECT_NEAR(it.split(), 0.5f, 1e-6) << "kept until the host echoes";
    // The host echoes 0.5; the next drag goes to y = 750 and is clamped to 0.8.
    c = f.ctx(0.5f);
    it.setHostSplit(0.5f);
    out.clear();
    it.pointer(ev(ZSR_PTR_DOWN, 500.0f, 400.0f, 1.0), c, out);
    it.pointer(ev(ZSR_PTR_MOVE, 500.0f, 600.0f, 1.01), c, out);
    it.pointer(ev(ZSR_PTR_MOVE, 500.0f, 750.0f, 1.02), c, out);
    it.pointer(ev(ZSR_PTR_UP, 500.0f, 750.0f, 1.03), c, out);
    splits = ofKind(out, ZSR_REQ_SPLIT);
    ASSERT_EQ(splits.size(), 1u);
    EXPECT_NEAR(splits[0].a, 0.8, 1e-6);
    // A host split change ends the local override.
    it.setHostSplit(0.3f);
    EXPECT_NEAR(it.split(), 0.3f, 1e-6);
}

TEST(Interaction, CursorShapeOnlyOnChange) {
    Fixture f;
    const InputContext c = f.ctx();
    Interaction it;
    std::vector<Request> out;
    for (float x : {100.0f, 150.0f, 200.0f}) it.pointer(ev(ZSR_PTR_MOVE, x, kWfY, 0.0), c, out);
    const float xe = static_cast<float>(hzPx(100e3, kFull));
    for (float y : {kWfY, 520.0f, 600.0f}) it.pointer(ev(ZSR_PTR_MOVE, xe, y, 0.0), c, out);
    it.tick(0.0, c, out);
    ASSERT_EQ(out.size(), 2u);
    EXPECT_EQ(out[0].kind, ZSR_REQ_CURSOR);
    EXPECT_EQ(out[0].a, ZSR_CURSOR_CROSS);
    EXPECT_EQ(out[1].kind, ZSR_REQ_CURSOR);
    EXPECT_EQ(out[1].a, ZSR_CURSOR_SIZE_WE);
    // The splitter, and GRAB while dragging.
    out.clear();
    it.pointer(ev(ZSR_PTR_MOVE, 100.0f, 240.0f, 0.0), c, out);
    ASSERT_EQ(out.size(), 1u);
    EXPECT_EQ(out[0].a, ZSR_CURSOR_SIZE_NS);
    out.clear();
    it.pointer(ev(ZSR_PTR_DOWN, 100.0f, kWfY, 0.1), c, out);
    it.pointer(ev(ZSR_PTR_MOVE, 120.0f, kWfY, 0.11), c, out);
    ASSERT_FALSE(ofKind(out, ZSR_REQ_CURSOR).empty());
    EXPECT_EQ(ofKind(out, ZSR_REQ_CURSOR).back().a, ZSR_CURSOR_GRAB);
}

TEST(Interaction, CancelStopsWithoutFling) {
    Fixture f;
    const InputContext c = f.ctx();
    Fixture empty;
    empty.vfos.clear();  // the pans happen in empty space
    {
        const InputContext cp = empty.ctx();
        Interaction it;
        std::vector<Request> out;
        it.setHostView({0, 0.5e6}, false);
        it.tick(0.0, cp, out);
        drag(it, cp, out, 500.0f, 400.0f, kWfY, 0.0, 10, /*up=*/false);
        it.pointer(ev(ZSR_PTR_CANCEL, 400.0f, kWfY, 0.1), cp, out);
        out.clear();
        const View atCancel = it.tick(0.11, cp, out);
        EXPECT_FALSE(it.animating());
        for (int i = 2; i <= 30; ++i) EXPECT_EQ(it.tick(0.1 + 0.01 * i, cp, out).offsetHz, atCancel.offsetHz);
        EXPECT_EQ(countKind(out, ZSR_REQ_VIEW), 0u) << "no final VIEW request";
    }
    {
        const InputContext cp = empty.ctx();
        // Moves batched into one frame (no tick before the CANCEL): the view returns to what the host knows.
        Interaction it;
        std::vector<Request> out;
        it.setHostView({0, 0.5e6}, false);
        it.pointer(ev(ZSR_PTR_DOWN, 500.0f, kWfY, 0.0), cp, out);
        for (int k = 1; k <= 10; ++k) it.pointer(ev(ZSR_PTR_MOVE, 500.0f - 10.0f * k, kWfY, 0.01 * k), cp, out);
        it.pointer(ev(ZSR_PTR_CANCEL, 400.0f, kWfY, 0.1), cp, out);
        settle(it, cp, out, 0.1);
        EXPECT_EQ(it.view().offsetHz, 0.0);
        EXPECT_EQ(countKind(out, ZSR_REQ_VIEW), 0u);
    }
    {
        // A cancelled VFO drag sends no final request and drops the preview.
        Interaction it;
        std::vector<Request> out;
        it.setHostVfos(f.vfos);
        it.pointer(ev(ZSR_PTR_DOWN, 500.0f, kWfY, 0.0), c, out);
        for (int k = 1; k <= 5; ++k) it.pointer(ev(ZSR_PTR_MOVE, 500.0f + 10.0f * k, kWfY, 0.01 * k), c, out);
        it.pointer(ev(ZSR_PTR_CANCEL, 550.0f, kWfY, 0.05), c, out);
        settle(it, c, out, 0.05);
        EXPECT_EQ(countKind(out, ZSR_REQ_VFO_OFFSET), 0u);
        EXPECT_EQ(it.displayedVfoOffset("Radio"), 0.0);
    }
}

TEST(Interaction, TuneHereButton) {
    Fixture f;
    f.bands.push_back({"2 m", "amateur", "Hams use FM here", 99.9e6, 100.1e6});
    InputContext c = f.ctx();
    const float sy = c.layout.bandStrip.y + c.layout.bandStrip.h / 2;
    c.placed.hoverCard = {512.0f, c.layout.bandStrip.bottom() + 4.0f, 200.0f, 80.0f};
    c.placed.tuneButton = {520.0f, c.placed.hoverCard.y + 50.0f, 80.0f, 24.0f};
    Interaction it;
    std::vector<Request> out;
    EXPECT_EQ(it.hover().region, 0);
    it.pointer(ev(ZSR_PTR_MOVE, 500.0f, sy, 0.0), c, out);
    EXPECT_EQ(it.hover().region, 1);
    EXPECT_EQ(it.hover().bandIndex, 0);
    EXPECT_EQ(it.hover().x, 500.0f);
    // On the way to the button the cursor leaves the strip: the card stays, anchored where it was.
    const zsr::Rect& b = c.placed.tuneButton;
    for (float k : {0.25f, 0.5f, 0.75f, 1.0f}) {
        it.pointer(ev(ZSR_PTR_MOVE, 500.0f + (b.x + 10 - 500.0f) * k, sy + (b.y + 10 - sy) * k, 0.0), c, out);
        EXPECT_EQ(it.hover().region, 1) << k;
        EXPECT_EQ(it.hover().x, 500.0f) << k;
    }
    EXPECT_TRUE(it.hover().overTuneButton);
    ASSERT_FALSE(ofKind(out, ZSR_REQ_CURSOR).empty());
    EXPECT_EQ(ofKind(out, ZSR_REQ_CURSOR).back().a, ZSR_CURSOR_HAND);
    out.clear();
    it.pointer(ev(ZSR_PTR_MOVE, b.x + 12, b.y + 12, 0.1), c, out);
    EXPECT_TRUE(out.empty()) << "HAND only once";
    it.pointer(ev(ZSR_PTR_DOWN, b.x + 12, b.y + 12, 0.2), c, out);
    it.pointer(ev(ZSR_PTR_UP, b.x + 12, b.y + 12, 0.25), c, out);
    const auto tunes = ofKind(out, ZSR_REQ_TUNE);
    ASSERT_EQ(tunes.size(), 1u);
    EXPECT_EQ(tunes[0].vfo, "Radio");
    EXPECT_EQ(tunes[0].a, (99.9e6 + 100.1e6) / 2);
    EXPECT_EQ(countKind(out, ZSR_REQ_VIEW), 0u);
    // Leaving the card ends the hover; the button rect is then just waterfall.
    it.pointer(ev(ZSR_PTR_MOVE, 100.0f, 700.0f, 1.0), c, out);
    EXPECT_EQ(it.hover().region, 0);
    out.clear();
    it.pointer(ev(ZSR_PTR_DOWN, b.x + 12, b.y + 12, 2.0), c, out);
    it.pointer(ev(ZSR_PTR_UP, b.x + 12, b.y + 12, 2.05), c, out);
    EXPECT_EQ(countKind(out, ZSR_REQ_TUNE), 0u);
}

TEST(Interaction, BookmarkChipTunes) {
    Fixture f;
    f.bookmarks = {{"A", 99.5e6, 0x22D3EEFFu}, {"B", 100.3e6, 0x22D3EEFFu}, {"C", 100.7e6, 0x22D3EEFFu}};
    InputContext c = f.ctx();
    const float y = c.layout.waterfall.y + 2;
    c.placed.bookmarkChips = {{100.0f, y, 60.0f, 16.0f}, {300.0f, y, 60.0f, 16.0f}, {}};
    Interaction it;
    std::vector<Request> out;
    it.pointer(ev(ZSR_PTR_MOVE, 330.0f, y + 8, 0.0), c, out);
    ASSERT_EQ(out.size(), 1u);
    EXPECT_EQ(out[0].a, ZSR_CURSOR_HAND);
    it.pointer(ev(ZSR_PTR_DOWN, 330.0f, y + 8, 0.0), c, out);
    it.pointer(ev(ZSR_PTR_UP, 330.0f, y + 8, 0.05), c, out);
    const auto tunes = ofKind(out, ZSR_REQ_TUNE);
    ASSERT_EQ(tunes.size(), 1u);
    EXPECT_EQ(tunes[0].vfo, "Radio");
    EXPECT_EQ(tunes[0].a, 100.3e6);
    // The hidden chip (empty rect) is never hit.
    out.clear();
    it.pointer(ev(ZSR_PTR_DOWN, 0.0f, y, 1.0), c, out);
    it.pointer(ev(ZSR_PTR_UP, 0.0f, y, 1.05), c, out);
    EXPECT_EQ(countKind(out, ZSR_REQ_TUNE), 0u);
}

TEST(Interaction, HostEchoOfSentViewIsIgnored) {
    Fixture f;
    const InputContext c = f.ctx();
    Interaction it;
    std::vector<Request> out;
    it.tick(0.0, c, out);
    it.pointer(ev(ZSR_PTR_WHEEL, 750.0f, kWfY, 0.0, 120.0f, ZSR_MOD_CTRL), c, out);  // Ctrl: zoom (ABI v3)
    it.tick(0.01, c, out);
    it.tick(0.02, c, out);
    const auto views = ofKind(out, ZSR_REQ_VIEW);
    ASSERT_GE(views.size(), 2u);
    // The engine echoes the first request back while the animation continues: it must not pull the view back.
    const View before = it.view();
    it.setHostView({views[0].a, views[0].b}, false);
    EXPECT_EQ(it.view().spanHz, before.spanHz);
    settle(it, c, out, 0.02);
    EXPECT_NEAR(it.view().spanHz, 1.6384e6, 1.0);
    // A different host view is applied.
    it.setHostView({0, 1e6}, false);
    EXPECT_EQ(it.view().spanHz, 1e6);
}

TEST(Interaction, IgnoresNonFiniteInput) {
    Fixture f;
    const InputContext c = f.ctx();
    Interaction it;
    std::vector<Request> out;
    it.setHostView({0, 0.5e6}, false);
    const float nan = std::numeric_limits<float>::quiet_NaN(), inf = std::numeric_limits<float>::infinity();
    it.pointer(ev(ZSR_PTR_WHEEL, nan, kWfY, 0.0, 120.0f), c, out);
    it.pointer(ev(ZSR_PTR_WHEEL, 500.0f, kWfY, 0.0, inf), c, out);
    it.pointer(ev(ZSR_PTR_DOWN, 500.0f, inf, 0.0), c, out);
    it.pointer(ev(ZSR_PTR_MOVE, nan, nan, 0.01), c, out);
    it.manipulation(nan, 0.0f, 500.0f, kWfY, c, out);
    it.manipulation(2.0f, inf, 500.0f, kWfY, c, out);
    it.manipulation(0.0f, 0.0f, 500.0f, kWfY, c, out);
    it.manipulation(2.0f, 0.0f, nan, kWfY, c, out);
    it.setHostView({std::numeric_limits<double>::quiet_NaN(), 1e6}, false);
    settle(it, c, out, 0.0);
    EXPECT_TRUE(out.empty());
    EXPECT_EQ(it.view().offsetHz, 0.0);
    EXPECT_EQ(it.view().spanHz, 0.5e6);
}

// ---- Fix round 1 ---------------------------------------------------------------------------------------------------

// A host that misses the UP (capture or focus lost without CANCEL): the next DOWN of the same pointer cancels the stale
// press first, so its UP cannot finish the old VFO drag at a new position.
TEST(Interaction, StalePressIsCancelledByNextDown) {
    Fixture f;
    const InputContext c = f.ctx();
    Interaction it;
    std::vector<Request> out;
    it.setHostVfos(f.vfos);
    it.pointer(ev(ZSR_PTR_DOWN, 500.0f, kWfY, 0.0), c, out);
    it.pointer(ev(ZSR_PTR_MOVE, 550.0f, kWfY, 0.01), c, out);  // no UP follows
    it.pointer(ev(ZSR_PTR_DOWN, 800.0f, kWfY, 1.0), c, out);
    it.pointer(ev(ZSR_PTR_UP, 800.0f, kWfY, 1.05), c, out);
    settle(it, c, out, 1.1);
    EXPECT_EQ(countKind(out, ZSR_REQ_VFO_OFFSET), 0u);
    EXPECT_EQ(it.displayedVfoOffset("Radio"), 0.0) << "the stale preview is dropped";
}

// Only the left button's UP ends a left press.
TEST(Interaction, RightButtonDoesNotEndLeftDrag) {
    Fixture f;
    const InputContext c = f.ctx();
    Interaction it;
    std::vector<Request> out;
    it.setHostVfos(f.vfos);
    it.pointer(ev(ZSR_PTR_DOWN, 500.0f, kWfY, 0.0), c, out);
    it.pointer(ev(ZSR_PTR_MOVE, 550.0f, kWfY, 0.01), c, out);
    zsr_pointer_event rd = ev(ZSR_PTR_DOWN, 560.0f, kWfY, 0.02), ru = ev(ZSR_PTR_UP, 560.0f, kWfY, 0.03);
    rd.button = ru.button = 1;
    it.pointer(rd, c, out);
    it.pointer(ru, c, out);
    EXPECT_EQ(countKind(out, ZSR_REQ_VFO_OFFSET), 0u) << "the right UP sent no final request";
    it.pointer(ev(ZSR_PTR_MOVE, 600.0f, kWfY, 0.04), c, out);
    EXPECT_NEAR(it.displayedVfoOffset("Radio"), 100 * kBand / kW, 1e-6) << "still dragging";
    it.pointer(ev(ZSR_PTR_UP, 600.0f, kWfY, 0.05), c, out);
    const auto offs = ofKind(out, ZSR_REQ_VFO_OFFSET);
    ASSERT_EQ(offs.size(), 1u);
    EXPECT_NEAR(offs[0].a, 100 * kBand / kW, 1e-6);
}

// The echo filter acknowledges in order: once an echo matched, it and every older entry are gone, so a later genuine
// host view with an already-acknowledged value is applied; so is one arriving after the 1 s window.
TEST(Interaction, AcknowledgedEchoAllowsGenuineView) {
    Fixture f;
    const InputContext c = f.ctx();
    Interaction it;
    std::vector<Request> out;
    it.tick(0.0, c, out);
    it.pointer(ev(ZSR_PTR_WHEEL, 750.0f, kWfY, 0.0, 120.0f, ZSR_MOD_CTRL), c, out);  // Ctrl: zoom (ABI v3)
    for (int i = 1; i <= 3; ++i) it.tick(0.01 * i, c, out);
    const auto views = ofKind(out, ZSR_REQ_VIEW);
    ASSERT_GE(views.size(), 3u);
    const View v0{views[0].a, views[0].b}, v1{views[1].a, views[1].b};
    it.setHostView(v1, false, 0.03);  // the echo of the second request: acknowledged with the first
    settle(it, c, out, 0.03);
    ASSERT_NEAR(it.view().spanHz, 1.6384e6, 1.0);
    it.setHostView(v0, false, 0.5);  // a genuine host view that happens to equal an acknowledged request
    EXPECT_EQ(it.view().spanHz, v0.spanHz);
    EXPECT_EQ(it.view().offsetHz, v0.offsetHz);
    // After the window: a value sent more than 1 s ago is applied too.
    out.clear();
    it.pointer(ev(ZSR_PTR_WHEEL, 750.0f, kWfY, 1.0, 120.0f, ZSR_MOD_CTRL), c, out);
    it.tick(1.0, c, out);
    it.tick(1.01, c, out);
    const auto later = ofKind(out, ZSR_REQ_VIEW);
    ASSERT_FALSE(later.empty());
    settle(it, c, out, 1.01);
    const View old{later[0].a, later[0].b};
    it.setHostView(old, false, 2.5);
    EXPECT_EQ(it.view().spanHz, old.spanHz);
}

// The body preview keeps the reference point inside the band.
TEST(Interaction, BodyPreviewClampedToBand) {
    Fixture f;
    const InputContext c = f.ctx();
    Interaction it;
    std::vector<Request> out;
    it.setHostVfos(f.vfos);
    drag(it, c, out, 500.0f, 2500.0f, kWfY, 0.0, 10);  // a captured pointer far past the right edge
    const auto offs = ofKind(out, ZSR_REQ_VFO_OFFSET);
    ASSERT_FALSE(offs.empty());
    // As the engine clamps (clampOffsetIntoBand): the whole passband stays inside the band.
    const double limit = kBand / 2 - 100e3;
    for (const Request& r : offs) EXPECT_LE(r.a, limit + 1e-6);
    EXPECT_NEAR(offs.back().a, limit, 1e-6);
    EXPECT_LE(it.displayedVfoOffset("Radio"), limit + 1e-6);
}

// After UP the preview holds until the host shows the last sent value: an intermediate echo doesn't snap it back.
TEST(Interaction, PreviewHoldsThroughIntermediateEcho) {
    Fixture f;
    const InputContext c = f.ctx();
    Interaction it;
    std::vector<Request> out;
    it.setHostVfos(f.vfos);
    drag(it, c, out, 500.0f, 600.0f, kWfY, 0.0, 10);
    const auto offs = ofKind(out, ZSR_REQ_VFO_OFFSET);
    ASSERT_GE(offs.size(), 2u);
    const double finalHz = offs.back().a, midHz = offs[offs.size() / 2].a;
    ASSERT_NE(midHz, finalHz);
    std::vector<VfoInfo> echo = f.vfos;
    echo[0].geom.offsetHz = midHz;
    it.setHostVfos(echo);
    for (int i = 1; i <= 5; ++i) it.tick(0.1 + 0.01 * i, c, out);
    EXPECT_EQ(it.displayedVfoOffset("Radio"), finalHz) << "no snap back to the intermediate echo";
    echo[0].geom.offsetHz = finalHz + 0.5;  // the final echo (within 1 Hz) releases the preview
    it.setHostVfos(echo);
    settle(it, c, out, 0.15);
    EXPECT_NEAR(it.displayedVfoOffset("Radio"), finalHz + 0.5, 1e-6);
}

// A host that never answers: the preview and the splitter override are released after 1 s of tick time.
TEST(Interaction, PreviewAndSplitReleasedAfterOneSecond) {
    Fixture f;
    const InputContext c = f.ctx();
    Interaction it;
    std::vector<Request> out;
    it.setHostVfos(f.vfos);
    it.setHostSplit(0.3f);
    drag(it, c, out, 500.0f, 600.0f, kWfY, 0.0, 10);  // UP at t = 0.1
    it.pointer(ev(ZSR_PTR_DOWN, 900.0f, 240.0f, 0.2), c, out);  // splitter
    it.pointer(ev(ZSR_PTR_MOVE, 900.0f, 400.0f, 0.21), c, out);
    it.pointer(ev(ZSR_PTR_UP, 900.0f, 400.0f, 0.22), c, out);
    const double finalHz = 100 * kBand / kW;
    for (int i = 1; i <= 8; ++i) it.tick(0.1 + 0.1 * i, c, out);  // to t = 0.9
    EXPECT_EQ(it.displayedVfoOffset("Radio"), finalHz);
    EXPECT_NEAR(it.split(), 0.5f, 1e-6);
    EXPECT_TRUE(it.animating()) << "the hold needs ticks to time out";
    for (int i = 1; i <= 100; ++i) it.tick(0.9 + 0.01 * i, c, out);  // to t = 1.9
    settle(it, c, out, 1.9);
    EXPECT_EQ(it.displayedVfoOffset("Radio"), 0.0) << "back to the host's value";
    EXPECT_NEAR(it.split(), 0.3f, 1e-6);
    EXPECT_FALSE(it.animating());
}

// ---- Fix round 2 ---------------------------------------------------------------------------------------------------

// Releasing a hold (timeout, or CANCEL) starts the spring from the previewed position: no snap to wherever the
// spring had been heading meanwhile.
TEST(Interaction, PreviewReleaseIsSeamless) {
    Fixture f;
    const InputContext c = f.ctx();
    const double px = kBand / kW;  // 1 px at the full band
    {
        Interaction it;
        std::vector<Request> out;
        it.setHostVfos(f.vfos);
        drag(it, c, out, 500.0f, 600.0f, kWfY, 0.0, 10);  // UP at 0.1
        const auto offs = ofKind(out, ZSR_REQ_VFO_OFFSET);
        ASSERT_GE(offs.size(), 2u);
        const double finalHz = offs.back().a;
        std::vector<VfoInfo> echo = f.vfos;
        echo[0].geom.offsetHz = offs[offs.size() / 2].a;  // an intermediate echo, then silence
        it.setHostVfos(echo);
        double t = 0.1, before = it.displayedVfoOffset("Radio");
        bool released = false;
        for (int i = 0; i < 2000 && !released; ++i) {  // 1 ms ticks: a smooth spring moves < 1 px per tick
            it.tick(t += 0.001, c, out);
            const double now = it.displayedVfoOffset("Radio");
            EXPECT_LE(std::abs(now - before), px) << "jump at t = " << t;
            released = now != finalHz;
            before = now;
        }
        EXPECT_TRUE(released) << "the hold timed out";
    }
    {
        Interaction it;
        std::vector<Request> out;
        it.setHostVfos(f.vfos);
        it.pointer(ev(ZSR_PTR_DOWN, 500.0f, kWfY, 0.0), c, out);
        it.pointer(ev(ZSR_PTR_MOVE, 600.0f, kWfY, 0.05), c, out);
        const double previewHz = it.displayedVfoOffset("Radio");
        it.pointer(ev(ZSR_PTR_CANCEL, 600.0f, kWfY, 0.06), c, out);
        it.tick(0.07, c, out);
        EXPECT_LE(std::abs(it.displayedVfoOffset("Radio") - previewHz), px) << "CANCEL springs back, no snap";
        settle(it, c, out, 0.07);
        EXPECT_EQ(it.displayedVfoOffset("Radio"), 0.0);
    }
}

// Dragging another VFO during a hold releases the held one: it springs to its host value instead of staying put.
TEST(Interaction, DragOnOtherVfoReleasesHold) {
    Fixture f;
    f.vfos = vfosFrom(R"([{"name":"A","offsetHz":-400000,"bandwidthHz":100000,"reference":1},)"
                      R"({"name":"B","offsetHz":400000,"bandwidthHz":100000,"reference":1,"selected":true}])");
    const InputContext c = f.ctx();
    Interaction it;
    std::vector<Request> out;
    it.setHostVfos(f.vfos);
    const float ax = static_cast<float>(hzPx(-400e3, kFull)), bx = static_cast<float>(hzPx(400e3, kFull));
    drag(it, c, out, ax, ax + 50.0f, kWfY, 0.0, 5);  // A held at -400 kHz + 50 px; the host never answers
    const double heldA = it.displayedVfoOffset("A");
    ASSERT_NEAR(heldA, -400e3 + 50 * kBand / kW, 1e-6);
    drag(it, c, out, bx, bx + 50.0f, kWfY, 0.1, 5, /*up=*/false);  // start dragging B (no UP yet)
    for (int i = 1; i <= 30; ++i) it.tick(0.15 + 0.01 * i, c, out);  // 300 ms, well inside A's 1 s hold
    EXPECT_NEAR(it.displayedVfoOffset("A"), -400e3, 0.02 * 50 * kBand / kW) << "A sprang back to its host value";
    EXPECT_NEAR(it.displayedVfoOffset("B"), 400e3 + 50 * kBand / kW, 1e-6) << "B is previewed";
}

// The engine clamps the offset so the whole passband stays in the band; a drag released past the edge sends that
// clamped value, so the host's echo matches and releases the hold at once.
TEST(Interaction, EdgeClampedDragReleasesOnEcho) {
    Fixture f;
    const InputContext c = f.ctx();
    Interaction it;
    std::vector<Request> out;
    it.setHostVfos(f.vfos);
    drag(it, c, out, 500.0f, 2500.0f, kWfY, 0.0, 10);
    const auto offs = ofKind(out, ZSR_REQ_VFO_OFFSET);
    ASSERT_FALSE(offs.empty());
    std::vector<VfoInfo> echo = f.vfos;
    echo[0].geom.offsetHz = kBand / 2 - 100e3;  // what zse_vfo_set_offset stores
    it.setHostVfos(echo);
    EXPECT_FALSE(it.overridesVfos()) << "released without waiting 1 s";
    EXPECT_EQ(it.displayedVfoOffset("Radio"), kBand / 2 - 100e3);
}

// Final review item 12: a host list replaced between DOWN and UP does not redirect the click. The bookmark chip tunes
// to the frequency captured at DOWN; the band card's button to the band captured at DOWN.
TEST(Interaction, ChipClickUsesBookmarkCapturedAtPress) {
    Fixture f;
    f.bookmarks = {{"A", 99.5e6, 0x22D3EEFFu}, {"B", 100.3e6, 0x22D3EEFFu}};
    InputContext c = f.ctx();
    const float y = c.layout.waterfall.y + 2;
    c.placed.bookmarkChips = {{100.0f, y, 60.0f, 16.0f}, {300.0f, y, 60.0f, 16.0f}};
    Interaction it;
    std::vector<Request> out;
    it.pointer(ev(ZSR_PTR_DOWN, 330.0f, y + 8, 0.0), c, out);
    // The host replaces the bookmarks: index 1 is now another frequency.
    f.bookmarks = {{"X", 101.0e6, 0x22D3EEFFu}, {"Y", 101.5e6, 0x22D3EEFFu}};
    const InputContext c2 = [&] {
        InputContext k = f.ctx();
        k.placed = c.placed;
        return k;
    }();
    it.pointer(ev(ZSR_PTR_UP, 330.0f, y + 8, 0.05), c2, out);
    const auto tunes = ofKind(out, ZSR_REQ_TUNE);
    ASSERT_EQ(tunes.size(), 1u);
    EXPECT_EQ(tunes[0].a, 100.3e6) << "the TUNE must use the bookmark under the cursor at DOWN";
}

TEST(Interaction, TuneHereUsesBandCapturedAtPress) {
    Fixture f;
    f.bands.push_back({"2 m", "amateur", "Hams use FM here", 99.9e6, 100.1e6});
    InputContext c = f.ctx();
    const float sy = c.layout.bandStrip.y + c.layout.bandStrip.h / 2;
    c.placed.hoverCard = {512.0f, c.layout.bandStrip.bottom() + 4.0f, 200.0f, 80.0f};
    c.placed.tuneButton = {520.0f, c.placed.hoverCard.y + 50.0f, 80.0f, 24.0f};
    Interaction it;
    std::vector<Request> out;
    it.pointer(ev(ZSR_PTR_MOVE, 500.0f, sy, 0.0), c, out);
    const zsr::Rect& b = c.placed.tuneButton;
    for (float k : {0.25f, 0.5f, 0.75f, 1.0f})
        it.pointer(ev(ZSR_PTR_MOVE, 500.0f + (b.x + 10 - 500.0f) * k, sy + (b.y + 10 - sy) * k, 0.0), c, out);
    ASSERT_TRUE(it.hover().overTuneButton);
    it.pointer(ev(ZSR_PTR_DOWN, b.x + 12, b.y + 12, 0.2), c, out);
    f.bands[0] = {"70 cm", "amateur", "", 100.5e6, 100.7e6};  // replaced while the button is held
    it.pointer(ev(ZSR_PTR_UP, b.x + 12, b.y + 12, 0.25), c, out);
    const auto tunes = ofKind(out, ZSR_REQ_TUNE);
    ASSERT_EQ(tunes.size(), 1u);
    EXPECT_EQ(tunes[0].a, (99.9e6 + 100.1e6) / 2) << "the TUNE must use the band whose card was clicked";
}

// ---- Renderer ABI v3 (Phase 3c Task 7) ----

namespace {
const char* kTwoRadios =
    R"([{"name":"Radio","offsetHz":-300000,"bandwidthHz":200000,"minBw":1000,"maxBw":400000,"snapInterval":100000,)"
    R"("reference":1,"bandwidthLocked":false,"selected":true},)"
    R"({"name":"Radio 2","offsetHz":300000,"bandwidthHz":200000,"minBw":1000,"maxBw":400000,"snapInterval":100000,)"
    R"("reference":1,"bandwidthLocked":false,"selected":false}])";
}  // namespace

// Hovering a bookmark chip for 400 ms shows its card; the card's button tunes to the chip's frequency
TEST(Interaction, ChipHoverShowsCardWithTuneHere) {
    Fixture f;
    f.bookmarks.push_back({"Station", 100.3e6, 0x22D3EEFFu, 0, "Local news"});
    InputContext c = f.ctx();
    const zsr::Rect chip{600.0f, c.layout.waterfall.y + 4.0f, 70.0f, 20.0f};
    c.placed.bookmarkChips = {chip};
    Interaction it;
    std::vector<Request> out;
    it.tick(0.0, c, out);
    it.pointer(ev(ZSR_PTR_MOVE, 620.0f, chip.y + 10.0f, 0.0), c, out);
    it.tick(0.1, c, out);
    EXPECT_EQ(it.hover().region, 0) << "not before 400 ms";
    EXPECT_TRUE(it.animating()) << "the renderer keeps ticking until the card is due";
    it.tick(0.45, c, out);  // the timer started at the first tick after the move (0.1 s): 0.35 s so far
    EXPECT_EQ(it.hover().region, 0);
    it.tick(0.55, c, out);
    ASSERT_EQ(it.hover().region, 2) << "the chip card";
    EXPECT_EQ(it.hover().chipIndex, 0);
    EXPECT_EQ(it.hover().chipHz, 100.3e6);
    // The text layer places the card below the chip; on the way to its button the card stays
    c.placed.hoverCard = {600.0f, chip.bottom() + 4.0f, 200.0f, 80.0f};
    c.placed.tuneButton = {608.0f, c.placed.hoverCard.y + 50.0f, 80.0f, 24.0f};
    const zsr::Rect& b = c.placed.tuneButton;
    for (float k : {0.25f, 0.5f, 0.75f, 1.0f}) {
        it.pointer(ev(ZSR_PTR_MOVE, 620.0f + (b.x + 10 - 620.0f) * k, chip.y + 10.0f + (b.y + 10 - chip.y - 10.0f) * k, 0.5), c, out);
        EXPECT_EQ(it.hover().region, 2) << k;
    }
    EXPECT_TRUE(it.hover().overTuneButton);
    out.clear();
    it.pointer(ev(ZSR_PTR_DOWN, b.x + 12, b.y + 12, 0.6), c, out);
    it.pointer(ev(ZSR_PTR_UP, b.x + 12, b.y + 12, 0.65), c, out);
    const auto tunes = ofKind(out, ZSR_REQ_TUNE);
    ASSERT_EQ(tunes.size(), 1u);
    EXPECT_EQ(tunes[0].a, 100.3e6);
    EXPECT_EQ(tunes[0].vfo, "Radio");
    // Leaving ends the card
    it.pointer(ev(ZSR_PTR_MOVE, 100.0f, 700.0f, 1.0), c, out);
    EXPECT_EQ(it.hover().region, 0);
    // A quick pass over the chip shows nothing
    it.pointer(ev(ZSR_PTR_MOVE, 620.0f, chip.y + 10.0f, 1.1), c, out);
    it.tick(1.2, c, out);
    it.pointer(ev(ZSR_PTR_MOVE, 100.0f, 700.0f, 1.3), c, out);
    it.tick(2.0, c, out);
    EXPECT_EQ(it.hover().region, 0);
}

// A click on another VFO's passband selects it; a drag moves it; a click on the selected VFO does nothing
TEST(Interaction, ClickOnOtherVfoSendsSelect) {
    Fixture f;
    f.vfos = vfosFrom(kTwoRadios);
    const InputContext c = f.ctx();
    Interaction it;
    std::vector<Request> out;
    it.tick(0.0, c, out);
    const float x2 = static_cast<float>(hzPx(300000, kFull)), x1 = static_cast<float>(hzPx(-300000, kFull));
    it.pointer(ev(ZSR_PTR_DOWN, x2, kWfY, 0.1), c, out);
    it.pointer(ev(ZSR_PTR_MOVE, x2 + 1, kWfY, 0.12), c, out);  // within the drag threshold
    it.pointer(ev(ZSR_PTR_UP, x2 + 1, kWfY, 0.15), c, out);
    auto sel = ofKind(out, ZSR_REQ_SELECT_VFO);
    ASSERT_EQ(sel.size(), 1u);
    EXPECT_EQ(sel[0].vfo, "Radio 2");
    EXPECT_EQ(countKind(out, ZSR_REQ_VFO_OFFSET), 0u);
    // A drag past the threshold moves it instead
    out.clear();
    drag(it, c, out, x2, x2 + 60, kWfY, 2.0, 6);
    settle(it, c, out, 2.1);
    EXPECT_EQ(countKind(out, ZSR_REQ_SELECT_VFO), 0u);
    EXPECT_GE(countKind(out, ZSR_REQ_VFO_OFFSET), 1u);
    // A click on the selected VFO sends nothing
    out.clear();
    it.pointer(ev(ZSR_PTR_DOWN, x1, kWfY, 5.0), c, out);
    it.pointer(ev(ZSR_PTR_UP, x1, kWfY, 5.05), c, out);
    EXPECT_EQ(countKind(out, ZSR_REQ_SELECT_VFO), 0u);
    EXPECT_EQ(countKind(out, ZSR_REQ_VFO_OFFSET), 0u);
}

// A click on another VFO's chip selects it too
TEST(Interaction, ClickOnOtherVfoChipSendsSelect) {
    Fixture f;
    f.vfos = vfosFrom(kTwoRadios);
    InputContext c = f.ctx();
    const zsr::Rect chip1{100.0f, c.layout.spectrum.y + 4.0f, 120.0f, 20.0f}, chip2{700.0f, c.layout.spectrum.y + 4.0f, 120.0f, 20.0f};
    c.placed.vfoChip = chip1;  // the selected VFO's chip
    c.placed.vfoChips = {chip1, chip2};
    Interaction it;
    std::vector<Request> out;
    it.tick(0.0, c, out);
    it.pointer(ev(ZSR_PTR_DOWN, 750.0f, chip2.y + 10, 0.1), c, out);
    it.pointer(ev(ZSR_PTR_UP, 751.0f, chip2.y + 10, 0.15), c, out);
    auto sel = ofKind(out, ZSR_REQ_SELECT_VFO);
    ASSERT_EQ(sel.size(), 1u);
    EXPECT_EQ(sel[0].vfo, "Radio 2");
    out.clear();
    it.pointer(ev(ZSR_PTR_DOWN, 150.0f, chip1.y + 10, 1.0), c, out);
    it.pointer(ev(ZSR_PTR_UP, 150.0f, chip1.y + 10, 1.05), c, out);
    EXPECT_EQ(countKind(out, ZSR_REQ_SELECT_VFO), 0u) << "the selected VFO's chip";
}

// ---- Renderer ABI v3: the wheel tunes (owner request) ----

// The plain wheel tunes the selected receiver by one step per notch: away from the user (positive delta) = higher
TEST(Interaction, WheelTunesByNotches) {
    Fixture f;
    const InputContext c = f.ctx();
    Interaction it;
    std::vector<Request> out;
    it.tick(0.0, c, out);
    it.pointer(ev(ZSR_PTR_WHEEL, 750.0f, kWfY, 0.0, 120.0f), c, out);
    it.pointer(ev(ZSR_PTR_WHEEL, 750.0f, kWfY, 0.1, -240.0f), c, out);
    const auto steps = ofKind(out, ZSR_REQ_TUNE_STEP);
    ASSERT_EQ(steps.size(), 2u);
    EXPECT_EQ(steps[0].a, 1.0);
    EXPECT_EQ(steps[0].vfo, "Radio");
    EXPECT_EQ(steps[1].a, -2.0);
    settle(it, c, out, 0.1);
    EXPECT_EQ(countKind(out, ZSR_REQ_VIEW), 0u) << "the view does not change";
    EXPECT_EQ(it.view().spanHz, kBand);
}

// A precision touchpad sends fractions of a notch: they add up, and only whole notches are sent
TEST(Interaction, WheelTouchpadFractionsAccumulate) {
    Fixture f;
    const InputContext c = f.ctx();
    Interaction it;
    std::vector<Request> out;
    it.tick(0.0, c, out);
    for (int i = 0; i < 5; ++i) it.pointer(ev(ZSR_PTR_WHEEL, 750.0f, kWfY, 0.01 * i, 30.0f), c, out);  // 1.25 notches
    auto steps = ofKind(out, ZSR_REQ_TUNE_STEP);
    ASSERT_EQ(steps.size(), 1u);
    EXPECT_EQ(steps[0].a, 1.0);
    out.clear();
    it.pointer(ev(ZSR_PTR_WHEEL, 750.0f, kWfY, 0.1, 90.0f), c, out);  // 0.25 + 0.75 = 1 more
    steps = ofKind(out, ZSR_REQ_TUNE_STEP);
    ASSERT_EQ(steps.size(), 1u);
    EXPECT_EQ(steps[0].a, 1.0);
    // A change of direction starts over (no leftover from the other way)
    out.clear();
    it.pointer(ev(ZSR_PTR_WHEEL, 750.0f, kWfY, 0.2, 60.0f), c, out);   // +0.5
    it.pointer(ev(ZSR_PTR_WHEEL, 750.0f, kWfY, 0.3, -60.0f), c, out);  // reversed: -0.5, not 0
    it.pointer(ev(ZSR_PTR_WHEEL, 750.0f, kWfY, 0.4, -60.0f), c, out);  // -1.0
    steps = ofKind(out, ZSR_REQ_TUNE_STEP);
    ASSERT_EQ(steps.size(), 1u);
    EXPECT_EQ(steps[0].a, -1.0);
}

// Ctrl+wheel zooms (and Shift+wheel and the horizontal wheel pan): no TUNE_STEP
TEST(Interaction, CtrlWheelZoomsShiftWheelPans) {
    Fixture f;
    const InputContext c = f.ctx();
    Interaction it;
    std::vector<Request> out;
    it.tick(0.0, c, out);
    it.pointer(ev(ZSR_PTR_WHEEL, 750.0f, kWfY, 0.0, 120.0f, ZSR_MOD_CTRL), c, out);
    double t = settle(it, c, out, 0.0);
    EXPECT_NEAR(it.view().spanHz, 1.6384e6, 1.0) << "Ctrl+wheel zoomed in";
    const View zoomed = it.view();
    it.pointer(ev(ZSR_PTR_WHEEL, 750.0f, kWfY, t, -120.0f, ZSR_MOD_SHIFT), c, out);
    t = settle(it, c, out, t);
    EXPECT_NE(it.view().offsetHz, zoomed.offsetHz) << "Shift+wheel panned";
    EXPECT_NEAR(it.view().spanHz, zoomed.spanHz, 1.0);
    const View panned = it.view();
    it.pointer(ev(ZSR_PTR_HWHEEL, 750.0f, kWfY, t, -120.0f), c, out);  // left: back from the band edge
    settle(it, c, out, t);
    EXPECT_NE(it.view().offsetHz, panned.offsetHz) << "the horizontal wheel panned";
    EXPECT_EQ(countKind(out, ZSR_REQ_TUNE_STEP), 0u);
}

// The wheel mode "zoom": the plain wheel zooms and Ctrl+wheel tunes
TEST(Interaction, WheelModeZoomSwapsTheActions) {
    Fixture f;
    const InputContext c = f.ctx();
    Interaction it;
    it.setWheelMode(ZSR_WHEEL_ZOOM);
    std::vector<Request> out;
    it.tick(0.0, c, out);
    it.pointer(ev(ZSR_PTR_WHEEL, 750.0f, kWfY, 0.0, 120.0f), c, out);
    const double t = settle(it, c, out, 0.0);
    EXPECT_NEAR(it.view().spanHz, 1.6384e6, 1.0);
    EXPECT_EQ(countKind(out, ZSR_REQ_TUNE_STEP), 0u);
    it.pointer(ev(ZSR_PTR_WHEEL, 750.0f, kWfY, t, 120.0f, ZSR_MOD_CTRL), c, out);
    ASSERT_EQ(countKind(out, ZSR_REQ_TUNE_STEP), 1u);
    EXPECT_EQ(ofKind(out, ZSR_REQ_TUNE_STEP)[0].a, 1.0);
}

// No VFO: TUNE_STEP names no receiver (the host tunes the centre or ignores it); a truncated name sends nothing
TEST(Interaction, WheelTuneWithoutSelectedVfo) {
    Fixture f;
    f.vfos.clear();
    const InputContext c = f.ctx();
    Interaction it;
    std::vector<Request> out;
    it.tick(0.0, c, out);
    it.pointer(ev(ZSR_PTR_WHEEL, 750.0f, kWfY, 0.0, 120.0f), c, out);
    const auto steps = ofKind(out, ZSR_REQ_TUNE_STEP);
    ASSERT_EQ(steps.size(), 1u);
    EXPECT_EQ(steps[0].vfo, "");
}

// Owner bug (beta.5, "when you scroll the wheel it doesn't move in real time"): with a wheel step the renderer draws
// the VFO at the target at once, before the engine's VFO list comes back; TUNE_STEP goes out as always.
TEST(Interaction, WheelStepMovesTheVfoAtOnce) {
    Fixture f;
    const InputContext c = f.ctx();
    Interaction it;
    it.setWheelStep(12500);
    std::vector<Request> out;
    it.tick(0.0, c, out);
    it.setHostVfos(f.vfos);
    it.pointer(ev(ZSR_PTR_WHEEL, 750.0f, kWfY, 0.0, 120.0f), c, out);
    it.pointer(ev(ZSR_PTR_WHEEL, 750.0f, kWfY, 0.01, 240.0f), c, out);  // two more before the host answers
    const auto steps = ofKind(out, ZSR_REQ_TUNE_STEP);
    ASSERT_EQ(steps.size(), 2u);
    EXPECT_EQ(steps[0].vfo, "Radio");
    EXPECT_EQ(steps[0].a, 1.0);
    EXPECT_EQ(steps[1].a, 2.0);
    EXPECT_EQ(countKind(out, ZSR_REQ_TUNE), 0u);
    EXPECT_DOUBLE_EQ(it.displayedVfoOffset("Radio"), 3 * 12500.0) << "drawn there at once";
    EXPECT_DOUBLE_EQ(it.displayedVfos(f.vfos)[0].geom.offsetHz, 3 * 12500.0);
    // The host's late echo of the first notch does not pull it back; the final value releases the preview in place
    std::vector<VfoInfo> echo = f.vfos;
    echo[0].geom.offsetHz = 12500;
    it.setHostVfos(echo);
    EXPECT_DOUBLE_EQ(it.displayedVfoOffset("Radio"), 3 * 12500.0);
    echo[0].geom.offsetHz = 3 * 12500;
    it.setHostVfos(echo);
    it.tick(0.05, c, out);
    EXPECT_NEAR(it.displayedVfoOffset("Radio"), 3 * 12500.0, 1.0) << "no jump when the host agrees";
}

// Off the view (the engine would move the band or the view), nothing is drawn ahead of the host
TEST(Interaction, WheelStepOutsideTheViewWaitsForTheHost) {
    Fixture f;
    const InputContext c = f.ctx();
    Interaction it;
    it.setWheelStep(2e6);
    std::vector<Request> out;
    it.tick(0.0, c, out);
    it.setHostVfos(f.vfos);
    it.pointer(ev(ZSR_PTR_WHEEL, 750.0f, kWfY, 0.0, 120.0f), c, out);
    EXPECT_EQ(countKind(out, ZSR_REQ_TUNE_STEP), 1u);
    EXPECT_DOUBLE_EQ(it.displayedVfoOffset("Radio"), 0.0);
}

// Owner bug (beta.5: "when you double click on a frequency it misses it altogether and is a bit off to one side"):
// a double-click lands where it was made. Close to the VFO's snap grid (within 4 DIP) it lands on the grid; otherwise
// on a grid finer than one pixel. TUNE carries b = 1 (exact: the host tunes without snapping). At 1.0x and 1.5x.
namespace {
Request doubleClickAt(float x, float dpi) {
    Fixture f;
    InputContext c = f.ctx();
    c.layout = computeLayout(static_cast<int>(1000 * dpi), static_cast<int>(800 * dpi), dpi, 0.3f, true);
    c.dpiScale = dpi;
    c.doubleClickPx = 4 * dpi;
    Interaction it;
    std::vector<Request> out;
    it.tick(0.0, c, out);
    const float y = c.layout.waterfall.y + 50 * dpi;
    it.pointer(ev(ZSR_PTR_DOWN, x, y, 0.10), c, out);
    it.pointer(ev(ZSR_PTR_UP, x, y, 0.15), c, out);
    it.pointer(ev(ZSR_PTR_DOWN, x, y, 0.30), c, out);
    it.pointer(ev(ZSR_PTR_UP, x, y, 0.35), c, out);
    const auto t = ofKind(out, ZSR_REQ_TUNE);
    EXPECT_EQ(t.size(), 1u);
    return t.empty() ? Request{} : t[0];
}
}  // namespace

TEST(Interaction, DoubleClickLandsOnTheClickedFrequency) {
    // 1.0x: 1000 px over 2.048 MHz = 2048 Hz per pixel; the VFO snaps to 100 kHz
    Request r = doubleClickAt(623.0f, 1.0f);  // 251.904 kHz above the centre: 48 kHz from the grid, far
    EXPECT_EQ(r.vfo, "Radio");
    EXPECT_DOUBLE_EQ(r.b, 1.0) << "exact";
    EXPECT_DOUBLE_EQ(r.a, 100252000.0) << "the clicked frequency on a 2 kHz grid (one pixel is 2048 Hz)";
    r = doubleClickAt(600.0f, 1.0f);  // 204.8 kHz: 4.8 kHz (2.3 px) from the 100.2 MHz channel
    EXPECT_DOUBLE_EQ(r.a, 100200000.0) << "on the snap grid when that is where the click is";
    EXPECT_DOUBLE_EQ(r.b, 1.0);
    // 1.5x: 1500 px over 2.048 MHz = 1365 Hz per pixel; the snap distance scales with the DPI too
    r = doubleClickAt(934.0f, 1.5f);  // 251.221 kHz
    EXPECT_DOUBLE_EQ(r.a, 100251000.0);
    r = doubleClickAt(900.0f, 1.5f);  // 204.8 kHz: 4.8 kHz = 3.5 px < 6 px
    EXPECT_DOUBLE_EQ(r.a, 100200000.0);
}

// The pixel under the pointer maps to the frequency drawn there: the waterfall and the frequency axis share x
TEST(Interaction, DoubleClickXMapsLikeTheAxis) {
    for (float dpi : {1.0f, 1.5f}) {
        const zsr::Layout l = computeLayout(static_cast<int>(1000 * dpi), static_cast<int>(800 * dpi), dpi, 0.3f, true);
        EXPECT_EQ(l.waterfall.x, l.freqAxis.x);
        EXPECT_EQ(l.waterfall.w, l.freqAxis.w);
        EXPECT_EQ(l.spectrum.x, l.freqAxis.x);
    }
}
