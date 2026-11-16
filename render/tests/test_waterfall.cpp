// SPDX-License-Identifier: GPL-3.0-or-later
// Waterfall history and waterfall pass (Task 7): goldens, newest-row placement, sub-row scrolling, retunes, FFT size
// changes and peak/average reduction. Offscreen 640 x 400, split 0.3, features 0, drawText false; the scene ring has
// slotCount >= rows and every test drains before the measured frame (R1). Goldens compare layout().waterfall (R2).
#include <gtest/gtest.h>

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "gpu/history.h"
#include "gpu/renderer.h"
#include "support/fake_ring.h"
#include "support/golden.h"
#include "support/offscreen.h"
#include "support/scene.h"
#include "support/test_env.h"
#include "zeesdr_render.h"

using namespace zsr_test;
using zsr::gpu::kNoRowTimestamp;

namespace {

constexpr int64_t kMs = 1'000'000;

int64_t sceneTs(int row) { return kSceneFirstTsNs + static_cast<int64_t>(row) * kSceneRowNs; }

// The pixel column (target coordinates) containing offsetHz at full span.
int columnFor(const zsr::Rect& wf, double offsetHz, double spanHz = kSceneSpanHz) {
    return static_cast<int>(std::floor(wf.x + (offsetHz + spanHz / 2) / spanHz * wf.w));
}

int rowY(const zsr::Rect& wf, int row) { return static_cast<int>(std::lround(wf.y)) + row; }

double meanLuma(const Image& img, int x0, int x1, int y) {
    double s = 0;
    for (int x = x0; x < x1; ++x) s += luma(img, x, y);
    return x1 > x0 ? s / (x1 - x0) : 0.0;
}

int nightPixelsInRow(const Image& img, const zsr::Rect& wf, int row) {
    int n = 0;
    const int x0 = static_cast<int>(std::lround(wf.x)), x1 = static_cast<int>(std::lround(wf.x + wf.w));
    for (int x = x0; x < x1; ++x) n += isNight(img, x, rowY(wf, row)) ? 1 : 0;
    return n;
}

int rectWidth(const zsr::Rect& wf) { return static_cast<int>(std::lround(wf.x + wf.w)) - static_cast<int>(std::lround(wf.x)); }
int rectHeight(const zsr::Rect& wf) { return static_cast<int>(std::lround(wf.y + wf.h)) - static_cast<int>(std::lround(wf.y)); }

// Offscreen 640 x 400 with split 0.3 and an attached scene ring.
struct Scene {
    Offscreen o;
    explicit Scene(uint32_t flags = 0) : o(640, 400, 1.0f, flags) {
        if (o.r) o.impl()->setSplit(0.3f);
    }
    bool attach(FakeRing& ring) { return o.r && zsr_attach_ring(o.r, ring.header()) == ZSR_OK; }
};

uint64_t splitmix(uint64_t x) {
    x += 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}

// Noise -100 +- 3 dB plus a single -50 dB bin, `rows` frames of `bins` at 100 MHz over kSceneSpanHz.
void feedOneBinCarrier(FakeRing& ring, int rows, uint32_t bins, uint32_t carrierBin) {
    std::vector<float> d(bins);
    for (int row = 0; row < rows; ++row) {
        for (uint32_t b = 0; b < bins; ++b) {
            const double u = static_cast<double>(splitmix(static_cast<uint64_t>(row) * 2654435761ull + b) >> 11) /
                             9007199254740992.0;
            d[b] = static_cast<float>(-100.0 + 6.0 * (u - 0.5));
        }
        d[carrierBin] = -50.0f;
        ring.write(d, 100e6, kSceneSpanHz, sceneTs(row));
    }
}

// Carrier luma minus the mean noise luma of the top waterfall row, for a 1-bin carrier at 65536 bins.
double oneBinCarrierContrast(int reduction) {
    Scene s;
    if (!s.o.r) return -1;
    s.o.impl()->setReduction(reduction);
    constexpr uint32_t kBins = 65536, kCarrier = 40001;
    FakeRing ring(kBins, 8);
    if (!s.attach(ring)) return -1;
    feedOneBinCarrier(ring, 8, kBins, kCarrier);
    const int64_t now = sceneTs(7) + 100 * kMs;
    s.o.drain(now);
    const Image img = s.o.frame(now);
    const zsr::Rect wf = s.o.layout().waterfall;
    const int y = rowY(wf, 0);
    const int x = static_cast<int>(std::floor(wf.x + (kCarrier + 0.5) / kBins * wf.w));
    double carrier = 0;
    for (int dx = -1; dx <= 1; ++dx) carrier = std::max(carrier, luma(img, x + dx, y));
    const double noise = (meanLuma(img, 20, x - 4, y) * (x - 24) + meanLuma(img, x + 5, 620, y) * (615 - x)) /
                         ((x - 24) + (615 - x));
    return carrier - noise;
}

// The column of the brightest pixel of the top waterfall row within +-8 px of x.
int brightestNear(const Image& img, const zsr::Rect& wf, int x) {
    int best = x;
    double bestL = -1;
    for (int c = x - 8; c <= x + 8; ++c) {
        const double l = luma(img, c, rowY(wf, 0));
        if (l > bestL) {
            bestL = l;
            best = c;
        }
    }
    return best;
}

}  // namespace

TEST(Waterfall, GoldenAurora) {
    Scene s;
    ASSERT_NE(s.o.r, nullptr);
    FakeRing ring(4096, 300);
    ASSERT_TRUE(s.attach(ring));
    feedSceneA(ring, 300);
    const int64_t now = sceneTs(299) + 100 * kMs;
    s.o.drain(now);
    const Image img = s.o.frame(now);
    const zsr::gpu::History& h = s.o.impl()->history();
    // 300 valid rows: the 300th row from the top (age 299) is scene row 0, the 301st (age 300) is invalid.
    EXPECT_EQ(h.rowTimestampNs(0), sceneTs(299));
    EXPECT_EQ(h.rowTimestampNs(299), sceneTs(0));
    EXPECT_EQ(h.rowTimestampNs(300), kNoRowTimestamp);
    EXPECT_EQ(h.width(), 4096u);
    EXPECT_EQ(h.rows(), 2048u);
    expectMatchesGolden(crop(img, s.o.layout().waterfall), "waterfall_aurora");
}

TEST(Waterfall, NewestRowAtTop) {
    Scene s;
    ASSERT_NE(s.o.r, nullptr);
    FakeRing ring(4096, 40);
    ASSERT_TRUE(s.attach(ring));
    feedSceneA(ring, 40);
    const int64_t now = sceneTs(39) + 100 * kMs;
    s.o.drain(now);
    const Image img = s.o.frame(now);
    const zsr::gpu::History& h = s.o.impl()->history();
    ASSERT_GE(h.head(), 0);
    EXPECT_EQ(h.head(), 39);  // index of the newest written row (R9)
    EXPECT_EQ(h.rowTimestampNs(0), sceneTs(39));

    const zsr::Rect wf = s.o.layout().waterfall;
    const int y = rowY(wf, 0);
    const double carrier = luma(img, columnFor(wf, 300.5e3), y);
    const double noise = meanLuma(img, columnFor(wf, 100e3), columnFor(wf, 200e3), y);
    std::printf("top row: carrier %.3f, noise %.3f\n", carrier, noise);
    EXPECT_GT(carrier - noise, 0.3) << "carrier " << carrier << " noise " << noise;
    EXPECT_EQ(nightPixelsInRow(img, wf, 0), 0) << "a Night row at the top";
}

TEST(Waterfall, SubRowScroll) {
    Scene s;
    ASSERT_NE(s.o.r, nullptr);
    FakeRing ring(4096, 40);
    ASSERT_TRUE(s.attach(ring));
    feedSceneA(ring, 40);
    const int64_t last = sceneTs(39);
    s.o.drain(last + 100 * kMs);
    ASSERT_NEAR(s.o.impl()->history().rowIntervalSec(), 0.05, 1e-9);
    const Image p0 = s.o.frame(last);                  // p = 0
    const Image p05 = s.o.frame(last + 25 * kMs);      // p = 0.5
    const Image p1 = s.o.frame(last + 50 * kMs);       // p = 1
    const zsr::Rect wf = s.o.layout().waterfall;
    const Image c0 = crop(p0, wf), c05 = crop(p05, wf), c1 = crop(p1, wf);
    EXPECT_GT(compareImages(c05, c0, 0).fractionOver, 0.0);
    EXPECT_GT(compareImages(c05, c1, 0).fractionOver, 0.0);
    EXPECT_GT(compareImages(c0, c1, 0).fractionOver, 0.0);

    // Top row: luma at p = 0.5 lies between p = 0 and p = 1, pixel by pixel and on average.
    const int w = rectWidth(wf);
    int between = 0;
    for (int x = 0; x < w; ++x) {
        const double a = luma(c0, x, 0), b = luma(c1, x, 0), m = luma(c05, x, 0);
        if (m >= std::min(a, b) - 1.5 / 255 && m <= std::max(a, b) + 1.5 / 255) ++between;
    }
    EXPECT_GE(between, w * 99 / 100);
    const double m0 = meanLuma(c0, 0, w, 0), m1 = meanLuma(c1, 0, w, 0), m05 = meanLuma(c05, 0, w, 0);
    EXPECT_GT(m05, std::min(m0, m1) - 0.002);
    EXPECT_LT(m05, std::max(m0, m1) + 0.002);
    EXPECT_NE(m0, m1);
}

TEST(Waterfall, StopsScrollingWhenFramesStop) {
    Scene s;
    ASSERT_NE(s.o.r, nullptr);
    FakeRing ring(4096, 40);
    ASSERT_TRUE(s.attach(ring));
    feedSceneA(ring, 40);
    const int64_t last = sceneTs(39);
    s.o.drain(last + 100 * kMs);
    const zsr::Rect wf = s.o.layout().waterfall;
    const Image a = crop(s.o.frame(last + 1'000 * kMs), wf);
    const Image b = crop(s.o.frame(last + 10'000 * kMs), wf);
    EXPECT_EQ(compareImages(a, b, 0).fractionOver, 0.0);
    EXPECT_EQ(nightPixelsInRow(a, zsr::Rect{0, 0, wf.w, wf.h}, 0), 0);  // not trivially Night
}

namespace {

// 4096-bin frames, then the old ring's generation bumps and the host attaches a new 1024-bin ring.
void runBinCountChangeResetsHistory(Scene& s) {
    ASSERT_NE(s.o.r, nullptr);
    FakeRing a(4096, 100);
    ASSERT_TRUE(s.attach(a));
    feedSceneA(a, 100);
    s.o.drain(sceneTs(99) + 100 * kMs);
    EXPECT_EQ(getStats(s.o.r).history_width, 4096u);

    a.bumpGeneration();
    FakeRing b(1024, 20);
    ASSERT_TRUE(s.attach(b));
    feedSceneA(b, 20, 1024, 100e6, 100);
    const int64_t now = sceneTs(119) + 100 * kMs;
    s.o.drain(now);
    const Image img = s.o.frame(now);
    EXPECT_EQ(getStats(s.o.r).history_width, 1024u);
    EXPECT_EQ(s.o.impl()->history().width(), 1024u);
    EXPECT_EQ(s.o.impl()->history().rowTimestampNs(19), sceneTs(100));
    EXPECT_EQ(s.o.impl()->history().rowTimestampNs(20), kNoRowTimestamp);

    const zsr::Rect wf = s.o.layout().waterfall;
    const int w = rectWidth(wf), h = rectHeight(wf);
    EXPECT_EQ(nightPixelsInRow(img, wf, 0), 0);
    EXPECT_EQ(nightPixelsInRow(img, wf, 19), 0);
    for (int row = 20; row < h; ++row) ASSERT_EQ(nightPixelsInRow(img, wf, row), w) << "row " << row;
}

}  // namespace

TEST(History, BinCountChangeResetsHistory) {
    Scene s;
    runBinCountChangeResetsHistory(s);
}

// The debug-layer leg (R23): no D3D11 errors. d3d11_3SDKLayers.dll is absent locally and on CI, so it skips there
// (an expected skip, [HW] batch).
TEST(History, BinCountChangeResetsHistoryDebugLayer) {
    zsr_create_desc d = makeDesc(ZSR_TARGET_OFFSCREEN, nullptr, 640, 400);
    d.flags = ZSR_CREATE_DEBUG_LAYER;
    zsr_renderer* probe = nullptr;
    if (zsr_create(&d, &probe) != ZSR_OK) {
        const std::string e = zsr_last_error();
        ASSERT_NE(e.find("debug layer unavailable"), std::string::npos) << e;
        std::printf("[debug layer unavailable]\n");
        GTEST_SKIP() << "[debug layer unavailable] " << e;
    }
    zsr_destroy(probe);
    Scene s(ZSR_CREATE_DEBUG_LAYER);
    runBinCountChangeResetsHistory(s);
    ASSERT_NE(s.o.r, nullptr);
    EXPECT_EQ(s.o.impl()->debugD3DErrorCount(), 0u);
}

TEST(History, BinCountChangeWithoutReallocation) {
    Scene s;
    ASSERT_NE(s.o.r, nullptr);
    FakeRing ring(4096, 128);  // one ring, one generation, max_bins 4096
    ASSERT_TRUE(s.attach(ring));
    feedSceneA(ring, 100, 4096);
    s.o.drain(sceneTs(99) + 100 * kMs);
    EXPECT_EQ(getStats(s.o.r).history_width, 4096u);

    feedSceneA(ring, 20, 1024, 100e6, 100);  // the engine shrinks the FFT inside the same ring
    const int64_t now = sceneTs(119) + 100 * kMs;
    s.o.drain(now);
    const Image img = s.o.frame(now);
    EXPECT_EQ(getStats(s.o.r).history_width, 1024u);
    EXPECT_EQ(s.o.impl()->history().bins(), 1024u);
    EXPECT_EQ(s.o.impl()->history().rowTimestampNs(20), kNoRowTimestamp);  // old rows cleared

    const zsr::Rect wf = s.o.layout().waterfall;
    const int w = rectWidth(wf), h = rectHeight(wf);
    for (int row = 20; row < h; ++row) ASSERT_EQ(nightPixelsInRow(img, wf, row), w) << "row " << row;
    // The new rows map 1024 columns over the full band: the +300 kHz carrier is where it belongs.
    const int y = rowY(wf, 0);
    const double carrier = luma(img, columnFor(wf, 300.5e3), y);
    const double noise = meanLuma(img, columnFor(wf, 100e3), columnFor(wf, 200e3), y);
    EXPECT_GT(carrier - noise, 0.3);
    EXPECT_EQ(nightPixelsInRow(img, wf, 0), 0);
}

TEST(History, WideFftDecimatedTo16384) {
    Scene s;
    ASSERT_NE(s.o.r, nullptr);
    FakeRing ring(65536, 4);
    ASSERT_TRUE(s.attach(ring));
    feedOneBinCarrier(ring, 4, 65536, 1000);
    s.o.drain(sceneTs(3) + 100 * kMs);
    const zsr_stats st = getStats(s.o.r);
    EXPECT_EQ(st.history_width, 16384u);
    EXPECT_EQ(st.history_rows, 2048u);
    EXPECT_EQ(s.o.impl()->history().bins(), 65536u);
    EXPECT_EQ(s.o.impl()->history().levels(), 15);  // 16384 .. 1
    EXPECT_EQ(s.o.impl()->history().latestBins(), 65536u);
}

TEST(Waterfall, PeakKeepsOneBinCarrier) {
    const double peak = oneBinCarrierContrast(zsr::gpu::kReducePeak);
    const double average = oneBinCarrierContrast(zsr::gpu::kReduceAverage);
    std::printf("carrier contrast: peak %.3f, average %.3f\n", peak, average);
    EXPECT_GT(peak, 0.25);
    EXPECT_LT(average, 0.25);
}

TEST(Waterfall, GoldenRetuned) {
    Scene s;
    ASSERT_NE(s.o.r, nullptr);
    FakeRing ring(4096, 300);
    ASSERT_TRUE(s.attach(ring));
    feedSceneA(ring, 150, 4096, 100e6, 0);
    s.o.drain(sceneTs(149) + 100 * kMs);
    ASSERT_EQ(zsr_set_center_frequency(s.o.r, 100.5e6, 0), ZSR_OK);
    feedSceneA(ring, 150, 4096, 100.5e6, 150);
    const int64_t now = sceneTs(299) + 100 * kMs;
    s.o.drain(now);
    const Image img = s.o.frame(now);
    const zsr::Rect wf = s.o.layout().waterfall;

    // New rows (top 150) fill the band; old rows sit 500 kHz to the left, Night right of their upper band edge
    // (+1.024 MHz - 500 kHz = +524 kHz relative to the display centre).
    EXPECT_EQ(nightPixelsInRow(img, wf, 10), 0);
    const int edge = columnFor(wf, 524e3);
    const int oldRow = rowY(wf, 200);
    int nightRight = 0, nightLeft = 0;
    for (int x = edge + 2; x < static_cast<int>(wf.x + wf.w); ++x) nightRight += isNight(img, x, oldRow) ? 0 : 1;
    for (int x = static_cast<int>(wf.x); x < edge - 2; ++x) nightLeft += isNight(img, x, oldRow) ? 1 : 0;
    EXPECT_EQ(nightRight, 0) << "old rows must be Night right of +524 kHz";
    EXPECT_EQ(nightLeft, 0) << "old rows must be data left of +524 kHz";
    // The old +300 kHz carrier now appears at -200 kHz.
    const double oldCarrier = luma(img, columnFor(wf, -199.5e3), oldRow);
    const double oldNoise = meanLuma(img, columnFor(wf, -400e3), columnFor(wf, -300e3), oldRow);
    EXPECT_GT(oldCarrier - oldNoise, 0.3);
    expectMatchesGolden(crop(img, wf), "waterfall_retuned");
}

TEST(Waterfall, DisplayCentreFallsBackToFrame) {
    auto carrierColumn = [](double centerHz, int& column, double& contrast) {
        Scene s;
        ASSERT_NE(s.o.r, nullptr);
        FakeRing ring(4096, 40);
        ASSERT_TRUE(s.attach(ring));
        feedSceneA(ring, 40, 4096, centerHz);
        const int64_t now = sceneTs(39) + 100 * kMs;
        s.o.drain(now);
        const Image img = s.o.frame(now);
        const zsr::Rect wf = s.o.layout().waterfall;
        column = brightestNear(img, wf, columnFor(wf, 300.5e3));
        contrast = luma(img, column, rowY(wf, 0)) -
                   meanLuma(img, columnFor(wf, 100e3), columnFor(wf, 200e3), rowY(wf, 0));
    };
    int xRef = -1, xShifted = -2;
    double cRef = 0, cShifted = 0;
    carrierColumn(100e6, xRef, cRef);      // as GoldenAurora
    carrierColumn(100.5e6, xShifted, cShifted);  // no zsr_set_center_frequency: the frame's centre is the display's
    EXPECT_EQ(xShifted, xRef);
    EXPECT_GT(cRef, 0.3);
    EXPECT_GT(cShifted, 0.3);
}
