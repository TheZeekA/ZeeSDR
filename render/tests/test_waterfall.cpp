// SPDX-License-Identifier: GPL-3.0-or-later
// Waterfall history and waterfall pass (Task 7): goldens, newest-row placement, sub-row scrolling, retunes, FFT size
// changes and peak/average reduction. Offscreen 640 x 400, split 0.3, features 0, drawText false; the scene ring has
// slotCount >= rows and every test drains before the measured frame (R1). Goldens compare layout().waterfall (R2).
#include <gtest/gtest.h>

#include <windows.h>

#include <algorithm>
#include <array>
#include <climits>
#include <cmath>
#include <cstdio>
#include <limits>
#include <string>
#include <vector>

#include <wrl/client.h>

#include "core/palette.h"
#include "gpu/constants.h"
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

// The palette-inverse level metric: the dB whose Aurora LUT entry (CPU buildLut) is nearest to the pixel in RGB,
// as min + (max - min) * t over the renderer's manual display range (-110 / -30 dB until Task 8).
double levelAt(const Image& img, int x, int y) {
    static const std::array<uint32_t, 256> lut = zsr::buildLut(zsr::builtinPalettes().front());
    const double lo = zsr::gpu::kDefaultMinDb, hi = zsr::gpu::kDefaultMaxDb;
    if (x < 0 || y < 0 || x >= img.w || y >= img.h) return lo;
    const uint8_t* p = &img.bgra[(static_cast<size_t>(y) * img.w + x) * 4];
    int best = 0;
    long bestD = LONG_MAX;
    for (int i = 0; i < 256; ++i) {
        const long dr = long(p[2]) - long(lut[i] & 0xFFu), dg = long(p[1]) - long((lut[i] >> 8) & 0xFFu),
                   db = long(p[0]) - long((lut[i] >> 16) & 0xFFu);
        const long d = dr * dr + dg * dg + db * db;
        if (d < bestD) {
            bestD = d;
            best = i;
        }
    }
    return lo + (hi - lo) * best / 255.0;
}

// Mean levelAt over [x0, x1) of row y, skipping [skip0, skip1).
double meanLevel(const Image& img, int x0, int x1, int y, int skip0 = 0, int skip1 = 0) {
    double s = 0;
    int n = 0;
    for (int x = x0; x < x1; ++x) {
        if (x >= skip0 && x < skip1) continue;
        s += levelAt(img, x, y);
        ++n;
    }
    return n ? s / n : 0.0;
}

// The local noise level around column x: mean levelAt over x-20 .. x+20 without x-3 .. x+3.
double localNoiseDb(const Image& img, int x, int y) { return meanLevel(img, x - 20, x + 21, y, x - 3, x + 4); }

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

// Carrier level minus the mean noise level (dB, levelAt) of the top waterfall row, for a 1-bin carrier at 65536 bins.
double oneBinCarrierContrast(int reduction) {
    Scene s;
    if (!s.o.r) return -1000;
    s.o.impl()->setReduction(reduction);
    constexpr uint32_t kBins = 65536, kCarrier = 40001;
    FakeRing ring(kBins, 8);
    if (!s.attach(ring)) return -1000;
    feedOneBinCarrier(ring, 8, kBins, kCarrier);
    const int64_t now = sceneTs(7) + 100 * kMs;
    s.o.drain(now);
    const Image img = s.o.frame(now);
    const zsr::Rect wf = s.o.layout().waterfall;
    const int y = rowY(wf, 0);
    const int x = static_cast<int>(std::floor(wf.x + (kCarrier + 0.5) / kBins * wf.w));
    double carrier = -1e9;
    for (int dx = -1; dx <= 1; ++dx) carrier = std::max(carrier, levelAt(img, x + dx, y));
    return carrier - meanLevel(img, 20, 620, y, x - 4, x + 5);
}

// The column of the highest-level pixel (levelAt) of the top waterfall row within +-8 px of x.
int brightestNear(const Image& img, const zsr::Rect& wf, int x) {
    int best = x;
    double bestL = -1;
    for (int c = x - 8; c <= x + 8; ++c) {
        const double l = levelAt(img, c, rowY(wf, 0));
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
    // 39 scene rows, then a 40th frame (noise only) with a unique -40 dB marker at +600 kHz (2 bins).
    feedSceneA(ring, 39);
    {
        std::vector<float> d(4096);
        for (uint32_t b = 0; b < 4096; ++b) {
            const double u = static_cast<double>(splitmix(0xC0FFEEull * 4096 + b) >> 11) / 9007199254740992.0;
            d[b] = static_cast<float>(-100.0 + 6.0 * (u - 0.5));
        }
        const uint32_t m = sceneBin(600e3, 4096);
        d[m] = d[m + 1] = -40.0f;
        ring.write(d, 100e6, kSceneSpanHz, sceneTs(39));
    }
    const int64_t now = sceneTs(39) + 100 * kMs;
    s.o.drain(now);
    const Image img = s.o.frame(now);
    const zsr::gpu::History& h = s.o.impl()->history();
    ASSERT_GE(h.head(), 0);
    EXPECT_EQ(h.head(), 39);  // index of the newest written row (R9)
    EXPECT_EQ(h.rowTimestampNs(0), sceneTs(39));

    // Fails on an off-by-one in R(y) (marker in row 1 or absent), inverted order (row 0 = oldest) and an empty
    // (Night) top row.
    const zsr::Rect wf = s.o.layout().waterfall;
    const int x = columnFor(wf, 600.5e3);
    const double row0 = levelAt(img, x, rowY(wf, 0)) - localNoiseDb(img, x, rowY(wf, 0));
    const double row1 = levelAt(img, x, rowY(wf, 1)) - localNoiseDb(img, x, rowY(wf, 1));
    std::printf("marker above local noise: row 0 %.2f dB, row 1 %.2f dB\n", row0, row1);
    EXPECT_GE(row0, 20.0) << "the newest row (with the marker) must be the top row";
    EXPECT_LE(row1, 3.0) << "the marker must appear only in the top row";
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
    const int xc = columnFor(wf, 300.5e3);
    EXPECT_GE(levelAt(img, xc, y) - localNoiseDb(img, xc, y), 20.0);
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
    // The top level is one texel wide: waterfall_ps's 3-texel combine covers any cpp there (fix round 1, item 4).
    EXPECT_EQ(s.o.impl()->history().levelWidth(14), 1u);
    EXPECT_EQ(s.o.impl()->history().levelWidth(0), 16384u);
    EXPECT_EQ(s.o.impl()->history().latestBins(), 65536u);
}

TEST(Waterfall, PeakKeepsOneBinCarrier) {
    const double peak = oneBinCarrierContrast(zsr::gpu::kReducePeak);
    const double average = oneBinCarrierContrast(zsr::gpu::kReduceAverage);
    std::printf("1-bin carrier above noise: peak %.2f dB, average %.2f dB\n", peak, average);
    EXPECT_GT(peak, 30.0);
    EXPECT_LT(average, 10.0);
}

namespace {

float halfToFloat(uint16_t h) {
    const uint32_t sign = (h >> 15) & 1u, exp = (h >> 10) & 0x1Fu, man = h & 0x3FFu;
    float v;
    if (exp == 0)
        v = std::ldexp(static_cast<float>(man), -24);
    else if (exp == 31)
        v = man ? std::numeric_limits<float>::quiet_NaN() : std::numeric_limits<float>::infinity();
    else
        v = std::ldexp(static_cast<float>(man | 0x400u), static_cast<int>(exp) - 25);
    return sign ? -v : v;
}

// Level-0 values of history row `row`, columns [0, count), read back through a staging copy.
std::vector<float> readLevel0Row(const zsr::gpu::History& h, uint32_t row, uint32_t count) {
    std::vector<float> out;
    ID3D11ShaderResourceView* srv = h.level(0);
    if (!srv) return out;
    Microsoft::WRL::ComPtr<ID3D11Resource> res;
    srv->GetResource(&res);
    Microsoft::WRL::ComPtr<ID3D11Device> dev;
    srv->GetDevice(&dev);
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> ctx;
    dev->GetImmediateContext(&ctx);
    D3D11_TEXTURE2D_DESC d{};
    d.Width = count;
    d.Height = 1;
    d.MipLevels = 1;
    d.ArraySize = 1;
    d.Format = DXGI_FORMAT_R16_FLOAT;
    d.SampleDesc.Count = 1;
    d.Usage = D3D11_USAGE_STAGING;
    d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> staging;
    if (FAILED(dev->CreateTexture2D(&d, nullptr, &staging))) return out;
    const D3D11_BOX box{0, row, 0, count, row + 1, 1};
    ctx->CopySubresourceRegion(staging.Get(), 0, 0, 0, 0, res.Get(), 0, &box);
    D3D11_MAPPED_SUBRESOURCE m{};
    if (FAILED(ctx->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &m))) return out;
    const auto* p = static_cast<const uint16_t*>(m.pData);
    for (uint32_t i = 0; i < count; ++i) out.push_back(halfToFloat(p[i]));
    ctx->Unmap(staging.Get(), 0);
    return out;
}

}  // namespace

// Average reduction at ingest (65536 -> 16384, 4 bins per column) leaves non-finite bins out of the sum and the
// count; a column of only non-finite bins is -300 dB (fix round 1, item 3).
TEST(History, AverageIngestSkipsNonFiniteBins) {
    Scene s;
    ASSERT_NE(s.o.r, nullptr);
    s.o.impl()->setReduction(zsr::gpu::kReduceAverage);
    FakeRing ring(65536, 2);
    ASSERT_TRUE(s.attach(ring));
    const float inf = std::numeric_limits<float>::infinity(), nan = std::numeric_limits<float>::quiet_NaN();
    std::vector<float> d(65536, -100.0f);
    d[0] = -inf, d[1] = nan, d[2] = -inf, d[3] = -50.0f;  // column 0: mean of the one finite bin
    d[4] = nan, d[5] = -inf, d[6] = inf, d[7] = nan;      // column 1: nothing finite
    d[8] = -60.0f, d[9] = inf, d[10] = -80.0f, d[11] = nan;  // column 2: mean of -60 and -80
    ring.write(d, 100e6, kSceneSpanHz, sceneTs(0));
    s.o.drain(sceneTs(0) + 100 * kMs);
    const zsr::gpu::History& h = s.o.impl()->history();
    ASSERT_EQ(h.head(), 0);
    ASSERT_EQ(h.width(), 16384u);
    const std::vector<float> v = readLevel0Row(h, 0, 4);
    ASSERT_EQ(v.size(), 4u);
    EXPECT_FLOAT_EQ(v[0], -50.0f);
    EXPECT_FLOAT_EQ(v[1], -300.0f);
    EXPECT_FLOAT_EQ(v[2], -70.0f);
    EXPECT_FLOAT_EQ(v[3], -100.0f);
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
    const int xOld = columnFor(wf, -199.5e3);
    EXPECT_GE(levelAt(img, xOld, oldRow) - localNoiseDb(img, xOld, oldRow), 20.0);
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
        contrast = levelAt(img, column, rowY(wf, 0)) - localNoiseDb(img, column, rowY(wf, 0));
    };
    int xRef = -1, xShifted = -2;
    double cRef = 0, cShifted = 0;
    carrierColumn(100e6, xRef, cRef);      // as GoldenAurora
    carrierColumn(100.5e6, xShifted, cShifted);  // no zsr_set_center_frequency: the frame's centre is the display's
    EXPECT_EQ(xShifted, xRef);
    EXPECT_GE(cRef, 20.0);
    EXPECT_GE(cShifted, 20.0);
}
