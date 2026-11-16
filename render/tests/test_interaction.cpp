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
    it.pointer(ev(ZSR_PTR_WHEEL, 750.0f, kWfY, 0.0, 120.0f), c, out);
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
    EXPECT_NEAR(tunes[0].a, kCenter + pxToHz(600.0, kFull, kW), 1e-6);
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
    EXPECT_NEAR(tunes[0].a, kCenter + pxToHz(600.0, kFull, kW), 1e-6);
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
    it.pointer(ev(ZSR_PTR_WHEEL, 750.0f, kWfY, 0.0, 120.0f), c, out);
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
