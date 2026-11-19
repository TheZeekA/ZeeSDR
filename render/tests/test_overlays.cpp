// SPDX-License-Identifier: GPL-3.0-or-later
// Post-processing and overlays (Task 10): bloom, frosted VFO bands with edges, reference lines and bandwidth handles,
// the band strip, bookmarks, time ticks, the bottom vignette and the splitter. Offscreen 640 x 400 with the pixel-test
// defaults (features 0, drawText false, auto_levels 0, -110 / -30 dB); each test enables only the features it names
// (R2). Scene rings have slotCount >= rows and every test drains before the measured frame (R1). Overlay goldens
// compare the whole frame. Assertions use exact geometry and colour (compositing formulas applied to a reference
// render without the overlay), never luma thresholds.
#include <gtest/gtest.h>

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "core/format.h"
#include "core/host_data.h"
#include "gpu/renderer.h"
#include "support/fake_ring.h"
#include "support/golden.h"
#include "support/level_metric.h"
#include "support/offscreen.h"
#include "support/scene.h"
#include "support/test_env.h"
#include "zeesdr_render.h"

using namespace zsr_test;

namespace {

constexpr int64_t kMs = 1'000'000;
constexpr int kW = 640, kH = 400;

int64_t sceneTs(int row) { return kSceneFirstTsNs + static_cast<int64_t>(row) * kSceneRowNs; }

struct Px {
    int r, g, b;
};
Px px(const Image& img, int x, int y) {
    if (x < 0 || y < 0 || x >= img.w || y >= img.h) return {0, 0, 0};
    const uint8_t* p = &img.bgra[(static_cast<size_t>(y) * img.w + x) * 4];
    return {p[2], p[1], p[0]};
}
bool samePx(const Image& a, const Image& b, int x, int y) {
    const Px p = px(a, x, y), q = px(b, x, y);
    return p.r == q.r && p.g == q.g && p.b == q.b;
}
// Within tol per channel of the 0..255 colour (r, g, b) (doubles: the expected result of a compositing formula).
bool nearPx(const Px& p, double r, double g, double b, double tol) {
    return std::fabs(p.r - r) <= tol && std::fabs(p.g - g) <= tol && std::fabs(p.b - b) <= tol;
}
double ch(uint32_t rrggbbaa, int shift) { return static_cast<double>((rrggbbaa >> shift) & 0xFFu); }
// An edge line: the accent at alpha 0.9 over whatever lies below (the scene, or the frosted fill when the line's pixel
// centre is inside the passband), so each channel is in [0.9 accent, 0.9 accent + 0.1 * 255].
bool edgePx(const Px& p, uint32_t accent) {
    auto in = [](int v, double a) { return v >= 0.9 * a - 1.5 && v <= 0.9 * a + 25.5 + 1.5; };
    return in(p.r, ch(accent, 24)) && in(p.g, ch(accent, 16)) && in(p.b, ch(accent, 8));
}

// Columns where any row in [y0, y1) differs between a and b.
std::set<int> differingColumns(const Image& a, const Image& b, int y0, int y1) {
    std::set<int> cols;
    for (int x = 0; x < a.w; ++x)
        for (int y = y0; y < y1; ++y)
            if (!samePx(a, b, x, y)) {
                cols.insert(x);
                break;
            }
    return cols;
}
bool sameBox(const Image& a, const Image& b, int x0, int y0, int x1, int y1) {
    for (int y = y0; y <= y1; ++y)
        for (int x = x0; x <= x1; ++x)
            if (!samePx(a, b, x, y)) return false;
    return true;
}

// x of an offset from the centre at full span (2.048 MHz over 640 px).
double hzToX(double offsetHz) { return (offsetHz + kSceneSpanHz / 2) / kSceneSpanHz * kW; }
// The pixel column a 1-px line centred at x covers: centres in [x - 0.5, x + 0.5).
int lineCol(double x) { return static_cast<int>(std::ceil(x - 1.0)); }

std::string vfoJson(double offsetHz, double bwHz, int reference, bool locked, bool selected,
                    const char* name = "Radio", double maxBw = 400000) {
    std::ostringstream s;
    s << "[{\"name\":\"" << name << "\",\"offsetHz\":" << offsetHz << ",\"bandwidthHz\":" << bwHz
      << ",\"minBw\":1000,\"maxBw\":" << maxBw << ",\"snapInterval\":100000,\"reference\":" << reference
      << ",\"bandwidthLocked\":" << (locked ? "true" : "false") << ",\"selected\":" << (selected ? "true" : "false")
      << "}]";
    return s.str();
}

std::string readFile(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    std::ostringstream s;
    s << f.rdbuf();
    return s.str();
}

// Offscreen 640 x 400, split 0.3, scene A of `rows` rows at centerHz.
struct Scene {
    Offscreen o;
    FakeRing ring;
    int rows;
    explicit Scene(int rows_ = 120, double centerHz = 100e6) : o(kW, kH, 1.0f), ring(4096, rows_), rows(rows_) {
        if (!o.r) return;
        EXPECT_EQ(zsr_attach_ring(o.r, ring.header()), ZSR_OK) << zsr_last_error();
        feedSceneA(ring, rows, 4096, centerHz);
        o.drain(now());
    }
    int64_t now() const { return sceneTs(rows - 1) + 100 * kMs; }
    Image frame() { return o.frame(now()); }
    void features(uint32_t f) {
        setDisplay(o.r, [f](zsr_display_settings& d) { d.features = f; });
    }
    void vfos(const std::string& json) { ASSERT_EQ(zsr_set_vfos_json(o.r, json.c_str()), ZSR_OK) << zsr_last_error(); }
};

}  // namespace

TEST(Overlay, GoldenVfo) {
    Scene s;
    ASSERT_NE(s.o.r, nullptr);
    const Image plain = s.frame();
    s.vfos(R"([{"name":"Radio","offsetHz":300000,"bandwidthHz":200000,"minBw":1000,"maxBw":400000,"snapInterval":100000,"reference":1,"bandwidthLocked":false,"selected":true}])");
    const Image img = s.frame();
    const zsr::Layout lay = s.o.layout();
    // Edge lines at 200 kHz and 400 kHz: Signal cyan (the first accent) at alpha 0.9.
    const int y = static_cast<int>(lay.waterfall.y) + 30;
    for (double edge : {200e3, 400e3}) {
        const int x = lineCol(hzToX(edge));
        const Px e = px(img, x, y);
        EXPECT_TRUE(edgePx(e, zsr::vfoAccent(0))) << "edge at " << edge << " Hz, column " << x << ": " << e.r << ","
                                                  << e.g << "," << e.b;
    }
    // The selected VFO's reference line at +300 kHz: Warm white at alpha 0.8 over the frosted fill.
    const int xr = lineCol(hzToX(300e3));
    const Px ref = px(img, xr, y);
    EXPECT_GT(ref.r, 200);
    EXPECT_GT(ref.g, 195);
    EXPECT_GT(ref.b, 185);
    // The fill covers the passband on every region from the top of the spectrum to the bottom of the waterfall,
    // and nothing outside the passband changes below the spectrum (the handles live in the spectrum).
    const int xf = lineCol(hzToX(250e3));
    for (int yy : {2, static_cast<int>(lay.freqAxis.y) + 5, static_cast<int>(lay.waterfall.y) + 100, kH - 2})
        EXPECT_FALSE(samePx(img, plain, xf, yy)) << "no fill at y " << yy;
    const std::set<int> cols = differingColumns(img, plain, static_cast<int>(lay.freqAxis.y), kH);
    ASSERT_FALSE(cols.empty());
    EXPECT_EQ(*cols.begin(), lineCol(hzToX(200e3)));
    EXPECT_EQ(*cols.rbegin(), lineCol(hzToX(400e3)));
    expectMatchesGolden(img, "overlay_vfo");
}

TEST(Overlay, ReferencePointDrawnFromOffset) {
    Scene s;
    ASSERT_NE(s.o.r, nullptr);
    const Image plain = s.frame();
    s.vfos(vfoJson(300000, 100000, 0, false, false));
    const Image img = s.frame();
    const zsr::Layout lay = s.o.layout();
    // Waterfall rows only (the handles are in the spectrum): the band spans [hzToPx(300k), hzToPx(400k)].
    const std::set<int> cols = differingColumns(img, plain, static_cast<int>(lay.waterfall.y), kH);
    ASSERT_FALSE(cols.empty());
    EXPECT_NEAR(*cols.begin(), hzToX(300e3), 1.0);
    EXPECT_NEAR(*cols.rbegin(), hzToX(400e3), 1.0);
    // Reference 1 with the same numbers would be centred on +300 kHz instead: its left edge is at 250 kHz.
    s.vfos(vfoJson(300000, 100000, 1, false, false));
    const std::set<int> centred = differingColumns(s.frame(), plain, static_cast<int>(lay.waterfall.y), kH);
    ASSERT_FALSE(centred.empty());
    EXPECT_NEAR(*centred.begin(), hzToX(250e3), 1.0);
    EXPECT_NEAR(*centred.rbegin(), hzToX(350e3), 1.0);
}

TEST(Overlay, ZeroWidthVfoDrawsReferenceLineOnly) {
    Scene s;
    ASSERT_NE(s.o.r, nullptr);
    const Image plain = s.frame();
    s.vfos(vfoJson(300000, 0, 1, false, false, "Zero", 0));
    const Image img = s.frame();
    const std::set<int> cols = differingColumns(img, plain, 0, kH);
    ASSERT_EQ(cols.size(), 1u) << "a zero-width VFO draws exactly one 1-DIP column";
    EXPECT_EQ(*cols.begin(), lineCol(hzToX(300e3)));
    EXPECT_NEAR(*cols.begin(), hzToX(300e3), 1.0);
}

TEST(Overlay, LockedVfoHasNoHandles) {
    Scene s;
    ASSERT_NE(s.o.r, nullptr);
    const zsr::Layout lay = s.o.layout();
    const double cy = lay.spectrum.y + lay.spectrum.h / 2;
    // Unlocked, handles drawn.
    s.vfos(vfoJson(300000, 200000, 1, false, false));
    const Image unlocked = s.frame();
    // Unlocked, handle drawing skipped (test seam).
    zsr::gpu::RenderOptions o = s.o.impl()->options();
    o.drawHandles = false;
    s.o.impl()->setOptions(o);
    const Image skipped = s.frame();
    o.drawHandles = true;
    s.o.impl()->setOptions(o);
    // Locked.
    s.vfos(vfoJson(300000, 200000, 1, true, false));
    const Image locked = s.frame();
    for (double edge : {200e3, 400e3}) {
        const double x = hzToX(edge);
        // The 2 x 24 DIP box around the edge, plus one pixel of anti-aliasing on every side.
        const int x0 = static_cast<int>(std::floor(x - 2)), x1 = static_cast<int>(std::ceil(x + 2));
        const int y0 = static_cast<int>(std::floor(cy - 13)), y1 = static_cast<int>(std::ceil(cy + 13));
        EXPECT_TRUE(sameBox(locked, skipped, x0, y0, x1, y1)) << "locked VFO draws a handle at " << edge;
        EXPECT_FALSE(sameBox(unlocked, skipped, x0, y0, x1, y1)) << "unlocked VFO draws no handle at " << edge;
        // The handle is Warm white over the edge line at its centre.
        const Px h = px(unlocked, lineCol(x), static_cast<int>(cy));
        EXPECT_TRUE(nearPx(h, 0xFF, 0xF7, 0xED, 40.0)) << h.r << "," << h.g << "," << h.b;
    }
    // Outside the boxes the three renders agree.
    EXPECT_TRUE(sameBox(locked, unlocked, 0, static_cast<int>(lay.freqAxis.y), kW - 1, kH - 1));
}

TEST(Overlay, GoldenBloom) {
    Scene s;
    ASSERT_NE(s.o.r, nullptr);
    // Brief defaults (-110 / -30 dB): the -45 dB carrier sits at palette level t = 0.81, inside the bright pass's
    // smoothstep(0.60, 0.85) knee (weight ~0.94), so it blooms; the noise (t ~0.13) does not.
    const Image plain = s.frame();
    s.features(ZSR_FEAT_BLOOM);
    const Image img = s.frame();
    const zsr::Rect wf = s.o.layout().waterfall;
    // The carrier column: the highest level near +300 kHz in a waterfall row with data.
    const int yProbe = static_cast<int>(wf.y) + 10;
    int xc = 0;
    double best = -1e9;
    for (int x = 400; x < 430; ++x) {
        const double l = levelAt(plain, x, yProbe);
        if (l > best) {
            best = l;
            xc = x;
        }
    }
    ASSERT_GT(best, -50.0) << "carrier not found";
    // 4 px beside the carrier, over the rows with data: never darker, and a visible glow of at least 15/255 summed
    // over the channels (per pixel, mean over the rows).
    for (int x : {xc - 4, xc + 4}) {
        long gain = 0;
        int n = 0;
        for (int y = static_cast<int>(wf.y) + 2; y < static_cast<int>(wf.y) + 110; ++y, ++n) {
            const Px a = px(img, x, y), b = px(plain, x, y);
            EXPECT_GE(a.r, b.r - 1);
            EXPECT_GE(a.g, b.g - 1);
            EXPECT_GE(a.b, b.b - 1);
            gain += (a.r + a.g + a.b) - (b.r + b.g + b.b);
        }
        const double mean = static_cast<double>(gain) / n;
        std::printf("[bloom] glow 4 px beside the carrier at x %d: %.1f / 255 summed over RGB\n", x, mean);
        EXPECT_GE(mean, 15.0) << "no visible bloom 4 px beside the carrier at x " << x;
    }
    // The spectrum's cyan line is not bloomed even though it is bright (bloom keys on the waterfall's palette level):
    // the top of the spectrum, far from the waterfall, is unchanged.
    EXPECT_TRUE(sameBox(img, plain, 0, 0, kW - 1, 20));
    // Dim noise far from any carrier doesn't bloom.
    const int yq = static_cast<int>(wf.y) + 60;
    const Px q = px(plain, 100, yq);
    EXPECT_TRUE(nearPx(px(img, 100, yq), q.r, q.g, q.b, 1.0));
    expectMatchesGolden(img, "overlay_bloom");
}

// Fix round 2: a wide strong signal keeps its hue. Bloom is masked by the pixel's own palette level, so the interior
// of a ~40-column block at -45 dB (t = 0.81) changes by at most 3/255 per channel with bloom on.
TEST(Overlay, BloomKeepsWidePlateauHue) {
    Offscreen o(kW, kH, 1.0f);
    ASSERT_NE(o.r, nullptr);
    FakeRing ring(4096, 120);
    ASSERT_EQ(zsr_attach_ring(o.r, ring.header()), ZSR_OK);
    // Bins [2048 + 512, 2048 + 768) = +256..+384 kHz: 256 bins = 40 columns at 6.4 bins per column.
    const uint32_t b0 = 2048 + 512, b1 = 2048 + 768;
    std::vector<float> d(4096);
    for (int row = 0; row < 120; ++row) {
        for (uint32_t b = 0; b < 4096; ++b) d[b] = (b >= b0 && b < b1) ? -45.0f : -100.0f;
        ring.write(d, 100e6, kSceneSpanHz, sceneTs(row));
    }
    const int64_t now = sceneTs(119) + 100 * kMs;
    o.drain(now);
    const Image plain = o.frame(now);
    setDisplay(o.r, [](zsr_display_settings& s) { s.features = ZSR_FEAT_BLOOM; });
    const Image img = o.frame(now);
    const zsr::Rect wf = o.layout().waterfall;
    const int x0 = static_cast<int>(std::ceil(b0 / 6.4)) + 6, x1 = static_cast<int>(std::floor(b1 / 6.4)) - 6;
    ASSERT_GT(x1 - x0, 20);
    int worst = 0;
    for (int y = static_cast<int>(wf.y) + 10; y < static_cast<int>(wf.y) + 100; ++y)
        for (int x = x0; x < x1; ++x) {
            const Px a = px(img, x, y), b = px(plain, x, y);
            worst = std::max({worst, std::abs(a.r - b.r), std::abs(a.g - b.g), std::abs(a.b - b.b)});
        }
    std::printf("[bloom] plateau interior max change: %d / 255 per channel\n", worst);
    EXPECT_LE(worst, 3) << "bloom washes a wide strong signal toward white";
    // Next to the block, on the noise, the glow is still there.
    long gain = 0;
    for (int y = static_cast<int>(wf.y) + 10; y < static_cast<int>(wf.y) + 100; ++y) {
        const int x = static_cast<int>(std::floor(b1 / 6.4)) + 4;
        const Px a = px(img, x, y), b = px(plain, x, y);
        gain += (a.r + a.g + a.b) - (b.r + b.g + b.b);
    }
    EXPECT_GT(gain, 90 * 15);
}

TEST(Overlay, GoldenBands) {
    Offscreen o(kW, kH, 1.0f);
    ASSERT_NE(o.r, nullptr);
    setDisplay(o.r, [](zsr_display_settings& d) { d.features = ZSR_FEAT_BAND_STRIP; });
    FakeRing ring(4096, 120);
    ASSERT_EQ(zsr_attach_ring(o.r, ring.header()), ZSR_OK);
    feedSceneA(ring, 120, 4096, 145e6);
    ASSERT_EQ(zsr_set_center_frequency(o.r, 145e6, 0), ZSR_OK);
    const std::string plan = readFile(std::string(ZSR_DEMO_DATA_DIR) + "/sample_bandplan.json");
    ASSERT_FALSE(plan.empty()) << "sample_bandplan.json missing";
    const int64_t now = sceneTs(119) + 100 * kMs;
    o.drain(now);
    const Image plain = o.frame(now);
    ASSERT_EQ(zsr_set_band_plan_json(o.r, plan.c_str()), ZSR_OK) << zsr_last_error();
    const Image img = o.frame(now);
    const zsr::Rect strip = o.layout().bandStrip;
    ASSERT_NEAR(strip.h, 16.0f, 0.01f);
    const int y = static_cast<int>(strip.y + strip.h / 2);
    auto x = [](double hz) { return static_cast<int>(std::floor(hzToX(hz - 145e6))); };
    // Amateur (violet #8B5CF6) at alpha 0.7 over the strip background inside 144.0-144.4, 144.4-146 and 146-148 MHz
    // (the view is 143.976-146.024 MHz).
    const uint32_t violet = zsr::bandTypeColor("amateur");
    for (double hz : {144.2e6, 145.0e6, 145.9e6, 146.012e6}) {
        const Px b = px(plain, x(hz), y);
        EXPECT_TRUE(nearPx(px(img, x(hz), y), 0.3 * b.r + 0.7 * ch(violet, 24), 0.3 * b.g + 0.7 * ch(violet, 16),
                           0.3 * b.b + 0.7 * ch(violet, 8), 2.0))
            << "no amateur colour at " << hz << ": got " << px(img, x(hz), y).r << "," << px(img, x(hz), y).g << ","
            << px(img, x(hz), y).b << " over " << b.r << "," << b.g << "," << b.b;
    }
    // Below 144.0 MHz there is no segment, and each segment's first DIP is a divider, so the 144.4 MHz boundary
    // between two amateur segments is visible.
    EXPECT_TRUE(samePx(img, plain, x(143.985e6), y));
    const int xb = static_cast<int>(std::ceil(hzToX(144.4e6 - 145e6) - 0.5));
    EXPECT_TRUE(samePx(img, plain, xb, y)) << "no divider at 144.4 MHz (column " << xb << ")";
    EXPECT_FALSE(samePx(img, plain, xb + 1, y));
    EXPECT_FALSE(samePx(img, plain, xb - 1, y));
    // Nothing outside the strip changes.
    EXPECT_TRUE(sameBox(img, plain, 0, 0, kW - 1, static_cast<int>(strip.y) - 1));
    EXPECT_TRUE(sameBox(img, plain, 0, static_cast<int>(strip.bottom()), kW - 1, kH - 1));
    expectMatchesGolden(img, "overlay_bands");
}

TEST(Overlay, VignetteDarkensBottom) {
    Scene s(300);  // fills the 260-row waterfall
    ASSERT_NE(s.o.r, nullptr);
    const Image plain = s.frame();
    s.features(ZSR_FEAT_VIGNETTE);
    const Image img = s.frame();
    const zsr::Rect wf = s.o.layout().waterfall;
    const int bottomRow = static_cast<int>(wf.bottom()) - 1;
    const int row70 = static_cast<int>(wf.y + 0.7f * wf.h);
    auto meanSum = [&](const Image& im, int y) {
        double t = 0;
        for (int x = 0; x < kW; ++x) {
            const Px p = px(im, x, y);
            t += p.r + p.g + p.b;
        }
        return t / kW;
    };
    EXPECT_LE(meanSum(img, bottomRow), 0.8 * meanSum(img, row70));
    // The bottom row is the reference darkened by x0.75 (smoothstep at the bottom edge).
    for (int x = 0; x < kW; x += 13) {
        const Px b = px(plain, x, bottomRow);
        EXPECT_TRUE(nearPx(px(img, x, bottomRow), 0.75 * b.r, 0.75 * b.g, 0.75 * b.b, 1.0)) << "x " << x;
    }
    // Everything above 80 % of the waterfall height is unchanged.
    const int y80 = static_cast<int>(std::floor(wf.y + 0.8f * wf.h));
    EXPECT_TRUE(sameBox(img, plain, 0, 0, kW - 1, y80 - 1));
    EXPECT_FALSE(sameBox(img, plain, 0, y80, kW - 1, kH - 1));
}

TEST(Overlay, TimeTicksAtIntervalCrossings) {
    Scene s(300);  // 50 ms rows: 80 DIP = 4 s, so ticks every 5 s = 100 rows
    ASSERT_NE(s.o.r, nullptr);
    const Image plain = s.frame();
    s.features(ZSR_FEAT_TIME_TICKS);
    const Image img = s.frame();
    const zsr::Rect wf = s.o.layout().waterfall;
    std::vector<int> rows;
    for (int y = 0; y < kH; ++y) {
        bool diff = false;
        for (int x = 0; x < kW && !diff; ++x) diff = !samePx(img, plain, x, y);
        if (!diff) continue;
        rows.push_back(y);
        EXPECT_GE(y, static_cast<int>(wf.y)) << "tick outside the waterfall";
        for (int x = 0; x < kW; x += 17) {  // white at alpha 0.07
            const Px b = px(plain, x, y);
            EXPECT_TRUE(nearPx(px(img, x, y), b.r + 0.07 * (255 - b.r), b.g + 0.07 * (255 - b.g),
                               b.b + 0.07 * (255 - b.b), 1.0));
        }
    }
    // M4: the exact rows from the scene timestamps. Scene row r (newest r = 299, at p = 1 on screen row 0) is on screen
    // row 299 - r; a tick sits on the first row of each 5 s period: ts(r) a multiple of 5 s with ts(r - 1) before it.
    std::vector<int> expected;
    const int64_t period = 5'000'000'000;
    for (int r = s.rows - 1; r >= 1; --r) {
        const int y = s.rows - 1 - r;
        if (y >= static_cast<int>(wf.h)) break;
        if (sceneTs(r) / period != sceneTs(r - 1) / period) expected.push_back(static_cast<int>(wf.y) + y);
    }
    ASSERT_EQ(expected.size(), 2u);  // scene rows 200 and 100
    EXPECT_EQ(rows, expected);
    // The tick sits on the newest row of a 5 s period: its timestamp is a multiple of 5 s or just past one.
    EXPECT_DOUBLE_EQ(zsr::gpu::timeTickIntervalSec(0.05, 1.0f), 5.0);
    EXPECT_DOUBLE_EQ(zsr::gpu::timeTickIntervalSec(0.05, 2.0f), 10.0);
    EXPECT_DOUBLE_EQ(zsr::gpu::timeTickIntervalSec(0.001, 1.0f), 0.1);
}

TEST(Overlay, BookmarksInSpectrumOnly) {
    Scene s;
    ASSERT_NE(s.o.r, nullptr);
    s.features(ZSR_FEAT_BOOKMARKS);
    const Image plain = s.frame();
    ASSERT_EQ(zsr_set_bookmarks_json(s.o.r, R"([{"name":"Test","frequency":100300000,"color":"#FF0000"}])"), ZSR_OK)
        << zsr_last_error();
    const Image img = s.frame();
    const zsr::Rect sp = s.o.layout().spectrum;
    const std::set<int> cols = differingColumns(img, plain, 0, kH);
    ASSERT_EQ(cols.size(), 1u);
    const int x = *cols.begin();
    EXPECT_EQ(x, lineCol(hzToX(300e3)));
    for (int y = 0; y < kH; ++y) {
        const Px b = px(plain, x, y);
        if (y < static_cast<int>(sp.bottom()))
            EXPECT_TRUE(nearPx(px(img, x, y), 0.5 * b.r + 0.5 * 255, 0.5 * b.g, 0.5 * b.b, 1.5)) << "y " << y;
        else
            EXPECT_TRUE(samePx(img, plain, x, y)) << "bookmark outside the spectrum at y " << y;
    }
    // Feature off: not drawn.
    s.features(0);
    EXPECT_TRUE(sameBox(s.frame(), plain, 0, 0, kW - 1, kH - 1));
}

TEST(Overlay, SplitterLineIsDeep) {
    Scene s;
    ASSERT_NE(s.o.r, nullptr);
    const Image img = s.frame();
    const zsr::Layout lay = s.o.layout();
    const int y = static_cast<int>(lay.spectrum.bottom());
    for (int x = 0; x < kW; x += 31) EXPECT_TRUE(nearPx(px(img, x, y), 0x14, 0x1B, 0x33, 0.0)) << "x " << x;
    EXPECT_FALSE(nearPx(px(img, 5, y + 1), 0x14, 0x1B, 0x33, 0.0));
}

// Requirement 5: post targets and host data survive a device loss + zsr_recover, and a resize.
TEST(Overlay, SurviveDeviceRecoveryAndResize) {
    Offscreen o(kW, kH, 1.0f);
    ASSERT_NE(o.r, nullptr);
    ASSERT_EQ(zsr_set_center_frequency(o.r, 145e6, 0), ZSR_OK);
    ASSERT_EQ(zsr_set_sample_rate(o.r, kSceneSpanHz), ZSR_OK);
    setDisplay(o.r, [](zsr_display_settings& d) {
        d.features = ZSR_FEAT_BAND_STRIP | ZSR_FEAT_BOOKMARKS | ZSR_FEAT_VIGNETTE | ZSR_FEAT_BLOOM;
    });
    const Image empty = o.frame(1);
    ASSERT_EQ(zsr_set_vfos_json(o.r, vfoJson(300000, 200000, 1, false, true).c_str()), ZSR_OK);
    ASSERT_EQ(zsr_set_band_plan_json(o.r, readFile(std::string(ZSR_DEMO_DATA_DIR) + "/sample_bandplan.json").c_str()),
              ZSR_OK)
        << zsr_last_error();
    ASSERT_EQ(zsr_set_bookmarks_json(o.r, R"([{"name":"B","frequency":144800000}])"), ZSR_OK);
    const Image before = o.frame(2);
    ASSERT_FALSE(sameBox(before, empty, 0, 0, kW - 1, kH - 1));

    o.impl()->debugSimulateDeviceLoss();
    EXPECT_EQ(zsr_render_frame(o.r, 3), ZSR_ERR_DEVICE_LOST);
    ASSERT_EQ(zsr_recover(o.r), ZSR_OK) << zsr_last_error();
    const Image after = o.frame(4);
    EXPECT_TRUE(sameBox(after, before, 0, 0, kW - 1, kH - 1)) << "overlays differ after zsr_recover";

    // A resize reallocates the post targets: the VFO follows the new width, and returning restores the frame.
    ASSERT_EQ(zsr_resize(o.r, 800, 500, 1.0f), ZSR_OK);
    const Image big = o.frame(5);
    ASSERT_EQ(big.w, 800);
    const zsr::Layout lay = o.layout();
    const int yw = static_cast<int>(lay.waterfall.y) + 20;
    // Left edge (200 kHz) at 800 px: Signal cyan at alpha 0.9.
    const int xl = static_cast<int>(std::ceil((200e3 + kSceneSpanHz / 2) / kSceneSpanHz * 800 - 1.0));
    EXPECT_TRUE(edgePx(px(big, xl, yw), zsr::vfoAccent(0)))
        << "left edge line not at the new hzToPx";
    ASSERT_EQ(zsr_resize(o.r, kW, kH, 1.0f), ZSR_OK);
    EXPECT_TRUE(sameBox(o.frame(6), before, 0, 0, kW - 1, kH - 1)) << "overlays differ after resizing back";
}

// zsr_set_vfo_label stores the label; a new VFO list keeps it for a VFO that keeps its name, and a failed parse keeps
// the whole list (labels included).
TEST(Overlay, LabelKeptAcrossVfoList) {
    Offscreen o(64, 64, 1.0f);
    ASSERT_NE(o.r, nullptr);
    ASSERT_EQ(zsr_set_vfos_json(o.r, vfoJson(0, 1000, 1, false, true).c_str()), ZSR_OK);
    ASSERT_EQ(zsr_set_vfo_label(o.r, "Radio", "WFM"), ZSR_OK) << zsr_last_error();
    ASSERT_EQ(o.impl()->vfos().size(), 1u);
    EXPECT_EQ(o.impl()->vfos()[0].label, "WFM");
    ASSERT_EQ(zsr_set_vfos_json(o.r, vfoJson(5000, 2000, 1, false, true).c_str()), ZSR_OK);
    EXPECT_EQ(o.impl()->vfos()[0].label, "WFM");
    EXPECT_EQ(o.impl()->vfos()[0].geom.offsetHz, 5000.0);
    EXPECT_EQ(zsr_set_vfos_json(o.r, "[{"), ZSR_ERR_PARSE);
    ASSERT_EQ(o.impl()->vfos().size(), 1u);
    EXPECT_EQ(o.impl()->vfos()[0].label, "WFM");
    EXPECT_EQ(o.impl()->vfos()[0].geom.offsetHz, 5000.0);
    // M5: a VFO with another name is a different VFO; it starts without a label.
    ASSERT_EQ(zsr_set_vfos_json(o.r, vfoJson(5000, 2000, 1, false, true, "Other").c_str()), ZSR_OK);
    ASSERT_EQ(o.impl()->vfos().size(), 1u);
    EXPECT_EQ(o.impl()->vfos()[0].label, "");
    // A name longer than 127 bytes is stored cut; the label call finds it by the full engine name.
    const std::string longName(130, 'n');
    ASSERT_EQ(zsr_set_vfos_json(o.r, vfoJson(0, 1000, 1, false, false, longName.c_str()).c_str()), ZSR_OK);
    EXPECT_EQ(zsr_set_vfo_label(o.r, longName.c_str(), "NFM"), ZSR_OK) << zsr_last_error();
    EXPECT_EQ(o.impl()->vfos()[0].label, "NFM");
    EXPECT_TRUE(o.impl()->vfos()[0].nameTruncated);
}

// M6: the host-data setters, called from the test thread in a loop for about 1 s while a windowed renderer's render
// thread draws, neither deadlock nor lose updates; the final state is the last one set.
TEST(Overlay, HostDataSettersRaceRenderThread) {
    HiddenWindow win(320, 200);
    ASSERT_NE(win.hwnd(), nullptr);
    zsr_create_desc d = makeDesc(ZSR_TARGET_HWND, win.hwnd(), 320, 200);
    zsr_renderer* r = nullptr;
    const zsr_status st = zsr_create(&d, &r);
    if (st != ZSR_OK && !dwmCompositionEnabled()) GTEST_SKIP() << "DWM composition disabled";
    ASSERT_EQ(st, ZSR_OK) << zsr_last_error();
    zsr::internalRenderer(r)->setOptions({false});
    zsr_display_settings ds{};
    ds.struct_size = sizeof ds;
    zsr_display_defaults(&ds);
    ds.features = ZSR_FEAT_BAND_STRIP | ZSR_FEAT_BOOKMARKS | ZSR_FEAT_BLOOM | ZSR_FEAT_TIME_TICKS;
    ASSERT_EQ(zsr_set_display(r, &ds), ZSR_OK);
    ASSERT_EQ(zsr_set_center_frequency(r, 100e6, 0), ZSR_OK);
    ASSERT_EQ(zsr_set_sample_rate(r, kSceneSpanHz), ZSR_OK);
    const uint64_t framesBefore = getStats(r).frames_rendered;
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(1000);
    int i = 0;
    for (; std::chrono::steady_clock::now() < end; ++i) {
        const double off = (i % 200) * 1000.0;
        ASSERT_EQ(zsr_set_vfos_json(r, vfoJson(off, 50000, 1, (i & 1) != 0, true).c_str()), ZSR_OK);
        ASSERT_EQ(zsr_set_vfo_label(r, "Radio", (i & 2) ? "WFM" : "NFM"), ZSR_OK);
        std::string ev = "{\"name\":\"Radio\",\"offsetHz\":" + std::to_string(off + 500) + ",\"bandwidthHz\":60000}";
        ASSERT_EQ(zsr_apply_vfo_event_json(r, ev.c_str()), ZSR_OK);
        std::string bm = "[{\"name\":\"B\",\"frequency\":" + std::to_string(100e6 + off) + "}]";
        ASSERT_EQ(zsr_set_bookmarks_json(r, bm.c_str()), ZSR_OK);
        ASSERT_EQ(zsr_set_band_plan_json(r, R"({"bands":[{"name":"x","type":"amateur","start":99.5e6,"end":100.5e6}]})"),
                  ZSR_OK);
        EXPECT_EQ(zsr_set_vfos_json(r, "[{"), ZSR_ERR_PARSE);  // a rejected update in the mix
    }
    const uint64_t framesAtEnd = getStats(r).frames_rendered;  // sampled right at the end of the setter loop
    EXPECT_GT(i, 10);
    // The render thread kept drawing during the loop (not only after it).
    EXPECT_GT(framesAtEnd, framesBefore + 2) << "the render thread stalled while the setters ran";
    const std::vector<zsr::VfoInfo> v = zsr::internalRenderer(r)->vfos();
    ASSERT_EQ(v.size(), 1u);
    const int last = i - 1;
    EXPECT_EQ(v[0].geom.offsetHz, (last % 200) * 1000.0 + 500);
    EXPECT_EQ(v[0].geom.bandwidthHz, 60000.0);
    EXPECT_EQ(v[0].label, (last & 2) ? "WFM" : "NFM");
    zsr_destroy(r);
}

// Fix round 2: when the post targets are unavailable the passes draw straight into the backbuffer. The waterfall
// writes its palette level to alpha for the bloom key, but the backbuffer must stay opaque (zsr_read_pixels, PNG).
// RenderOptions::forcePostFallback forces that path (an allocation failure can't be provoked on WARP).
TEST(Overlay, FallbackWithoutPostTargetsIsOpaque) {
    Scene s;
    ASSERT_NE(s.o.r, nullptr);
    const Image post = s.frame();
    zsr::gpu::RenderOptions o = s.o.impl()->options();
    o.forcePostFallback = true;
    s.o.impl()->setOptions(o);
    const Image fb = s.frame();
    const zsr::Layout lay = s.o.layout();
    // The fallback really ran: no splitter (a composite step) at the top of the freq axis.
    const int ys = static_cast<int>(lay.spectrum.bottom());
    EXPECT_TRUE(nearPx(px(post, 5, ys), 0x14, 0x1B, 0x33, 0.0));
    EXPECT_FALSE(nearPx(px(fb, 5, ys), 0x14, 0x1B, 0x33, 0.0)) << "the fallback path was not taken";
    // Every pixel is opaque, including the waterfall rows (alpha would be t there).
    int translucent = 0;
    for (size_t i = 3; i < fb.bgra.size(); i += 4) translucent += fb.bgra[i] != 255 ? 1 : 0;
    EXPECT_EQ(translucent, 0);
    // The colours are the scene's: the waterfall matches the post path (which copies the scene through composite).
    const int y = static_cast<int>(lay.waterfall.y) + 20;
    for (int x = 0; x < kW; x += 23) {
        const Px a = px(fb, x, y);
        const Px b = px(post, x, y);
        EXPECT_TRUE(nearPx(a, b.r, b.g, b.b, 1.0)) << "x " << x;
    }
}

// Phase 1d (R16): the VFO's reference line and edge lines stay out of the frequency-axis strip, so they never cross its
// numbers; the frosted fill still spans it. Drawn twice with the VFO centred on a labelled tick: selected (reference
// line) and unselected (none). In the axis strip the centre column is identical in the two frames, which isolates the
// line from the label text and the fill; in the spectrum it differs, so the line is still drawn there.
TEST(Overlays, VfoCentreLineSkipsFrequencyAxis) {
    Scene s;
    ASSERT_NE(s.o.r, nullptr);
    zsr::gpu::RenderOptions opt = s.o.impl()->options();
    opt.drawText = true;  // the axis numbers are drawn
    s.o.impl()->setOptions(opt);
    const zsr::Layout lay = s.o.layout();
    const double low = 100e6 - kSceneSpanHz / 2;
    // A labelled tick near the centre (not the edges, so the passband and its chip stay in view)
    double tickHz = 0;
    for (const zsr::Tick& t : zsr::frequencyTicks(low, low + kSceneSpanHz, kW, 90.0)) {
        const double x = (t.value - low) / kSceneSpanHz * kW;
        if (x > kW * 0.25 && x < kW * 0.75) {
            tickHz = t.value;
            break;
        }
    }
    ASSERT_GT(tickHz, 0.0) << "no tick near the centre";
    const double offset = tickHz - 100e6;
    s.vfos(vfoJson(offset, 200000, 1, false, true));
    const Image selected = s.frame();
    s.vfos(vfoJson(offset, 200000, 1, false, false));
    const Image unselected = s.frame();
    const int col = lineCol(hzToX(offset));
    const int ax0 = static_cast<int>(std::ceil(lay.freqAxis.y)), ax1 = static_cast<int>(std::floor(lay.freqAxis.bottom()));
    ASSERT_GT(ax1, ax0);
    for (int y = ax0; y < ax1; ++y)
        EXPECT_TRUE(samePx(selected, unselected, col, y)) << "the reference line crosses the axis at row " << y;
    int differing = 0;
    for (int y = static_cast<int>(lay.spectrum.y) + 30; y < static_cast<int>(lay.spectrum.bottom()) - 2; ++y)
        differing += samePx(selected, unselected, col, y) ? 0 : 1;
    EXPECT_GT(differing, 10) << "the reference line is still drawn in the spectrum";
    // The edge lines skip the axis too (accent at alpha 0.9 in the waterfall, never in the axis strip)
    const int edge = lineCol(hzToX(offset - 100000));
    int edgeInAxis = 0;
    for (int y = ax0; y < ax1; ++y) edgeInAxis += edgePx(px(unselected, edge, y), zsr::vfoAccent(0)) ? 1 : 0;
    int edgeInWaterfall = 0;
    for (int y = static_cast<int>(lay.waterfall.y) + 5; y < static_cast<int>(lay.waterfall.y) + 25; ++y)
        edgeInWaterfall += edgePx(px(unselected, edge, y), zsr::vfoAccent(0)) ? 1 : 0;
    EXPECT_EQ(edgeInWaterfall, 20) << "the edge line is drawn in the waterfall";
    EXPECT_EQ(edgeInAxis, 0) << "the edge line crosses the axis";
}
