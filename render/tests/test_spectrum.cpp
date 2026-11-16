// SPDX-License-Identifier: GPL-3.0-or-later
// The spectrum pass (Task 9): line, glow, gradient fill, averaging, peak hold, phosphor persistence, the light theme
// and full-resolution columns when zoomed. Offscreen with the pixel-test defaults (features 0, drawText false,
// auto_levels 0, min -110, max -30, so the P22 range is fixed at [-118, -10], R28); each test enables only the
// features it names. Scene rings have slotCount >= rows and every test drains before the measured frame (R1).
// Spectrum goldens compare layout().spectrum only (R2). Levels are measured through line geometry (y of a dB value),
// never luma.
#include <gtest/gtest.h>

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <vector>

#include "gpu/renderer.h"
#include "support/fake_ring.h"
#include "support/golden.h"
#include "support/offscreen.h"
#include "support/scene.h"
#include "support/test_env.h"
#include "zeesdr_render.h"

using namespace zsr_test;

namespace {

constexpr int64_t kMs = 1'000'000;
constexpr double kRangeLo = -118.0, kRangeHi = -10.0;  // P22 of min -110, max -30

int64_t sceneTs(int row) { return kSceneFirstTsNs + static_cast<int64_t>(row) * kSceneRowNs; }

struct Px {
    int r, g, b;
};
Px px(const Image& img, int x, int y) {
    if (x < 0 || y < 0 || x >= img.w || y >= img.h) return {0, 0, 0};
    const uint8_t* p = &img.bgra[(static_cast<size_t>(y) * img.w + x) * 4];
    return {p[2], p[1], p[0]};
}

// Cyan-dominant (the Signal-cyan line, or a strong glow): G and B both exceed R by more than 60.
bool cyanDominant(const Image& img, int x, int y) {
    const Px p = px(img, x, y);
    return p.g > p.r + 60 && p.b > p.r + 60;
}

// Coverage of the dark-theme cyan line (#22D3EE over Night #0B1020) from G - R: 5 on Night, 177 on the line. Warm
// white (peak hold) and the white grid have G - R near 0.
double lineCoverage(const Image& img, int x, int y) {
    const Px p = px(img, x, y);
    return std::clamp(((p.g - p.r) - 5) / 172.0, 0.0, 1.0);
}

// Coverage of the peak-hold line (#FFF7ED at alpha 0.5 over Night: R 11 -> 133). The cyan line alone gives <= 0.19.
double peakCoverage(const Image& img, int x, int y) {
    const Px p = px(img, x, y);
    return std::clamp((p.r - 11) / 122.0, 0.0, 1.0);
}

double yOfDb(const zsr::Rect& sp, double db) { return sp.y + (kRangeHi - db) / (kRangeHi - kRangeLo) * sp.h; }
double dbOfY(const zsr::Rect& sp, double y) { return kRangeHi - (y - sp.y) / sp.h * (kRangeHi - kRangeLo); }

int top(const zsr::Rect& r) { return static_cast<int>(std::lround(r.y)); }
int bottom(const zsr::Rect& r) { return static_cast<int>(std::lround(r.y + r.h)); }

// The topmost row of column x inside the spectrum whose coverage reaches `threshold`, as the continuous y of that
// row's upper edge plus the uncovered fraction (sub-pixel), or -1 if none.
template <class Cov>
double topEdge(const Image& img, const zsr::Rect& sp, int x, double threshold, Cov cov) {
    for (int y = top(sp); y < bottom(sp); ++y)
        if (cov(img, x, y) >= threshold) return y + (1.0 - cov(img, x, y));
    return -1.0;
}

// Coverage-weighted centroid y (pixel centres) of the cyan line in column x.
double lineCentroid(const Image& img, const zsr::Rect& sp, int x) {
    double s = 0, w = 0;
    for (int y = top(sp); y < bottom(sp); ++y) {
        const double c = lineCoverage(img, x, y);
        s += c * (y + 0.5);
        w += c;
    }
    return w > 0 ? s / w : -1.0;
}

uint64_t splitmix(uint64_t x) {
    x += 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}

// Rows [firstRow, firstRow + rows) of noise -100 +- 3 dB at 100 MHz over kSceneSpanHz; carrierDb > -200 adds a 2-bin
// carrier at +300 kHz (as scene A's).
void feedNoise(FakeRing& ring, int firstRow, int rows, uint32_t bins = 4096, float carrierDb = -1000.0f) {
    std::vector<float> d(bins);
    const uint32_t c = sceneBin(300e3, bins);
    for (int row = firstRow; row < firstRow + rows; ++row) {
        for (uint32_t b = 0; b < bins; ++b) {
            const double u = static_cast<double>(splitmix(static_cast<uint64_t>(row) * 2654435761ull + b) >> 11) /
                             9007199254740992.0;
            d[b] = static_cast<float>(-100.0 + 6.0 * (u - 0.5));
        }
        if (carrierDb > -200.0f) d[c] = d[c + 1] = carrierDb;
        ring.write(d, 100e6, kSceneSpanHz, sceneTs(row));
    }
}

// The pixel columns that hold the +300 kHz carrier at full span (it may straddle two).
std::vector<int> carrierColumns(const zsr::Rect& sp) {
    const int x = static_cast<int>(std::floor(sp.x + (300e3 + kSceneSpanHz / 2) / kSceneSpanHz * sp.w));
    return {x - 1, x, x + 1, x + 2};
}

// Offscreen 640 x 400 with the given split (0.6 gives a 240 px spectrum for line-y measurements).
struct Scene {
    Offscreen o;
    explicit Scene(float split = 0.3f) : o(640, 400, 1.0f) {
        if (o.r) pixelDisplayDefaults(o.r, split);
    }
    bool attach(FakeRing& ring) { return o.r && zsr_attach_ring(o.r, ring.header()) == ZSR_OK; }
    void features(uint32_t f) {
        setDisplay(o.r, [f](zsr_display_settings& d) { d.features = f; });
    }
};

// True when some pixel of the carrier columns within 3 px of y(-45 dB) is cyan-dominant (dark) / teal-dominant (light),
// and no such pixel lies more than 3 px above it (the line's top is at the carrier level, not above).
void expectLineAtCarrier(const Image& img, const zsr::Rect& sp) {
    const double y45 = yOfDb(sp, -45.0);
    bool hit = false, above = false;
    for (int x : carrierColumns(sp))
        for (int y = top(sp); y < bottom(sp); ++y) {
            if (!cyanDominant(img, x, y)) continue;
            if (std::abs((y + 0.5) - y45) <= 3.0) hit = true;
            if ((y + 0.5) < y45 - 3.0) above = true;
        }
    EXPECT_TRUE(hit) << "no line pixel within 3 px of y(-45 dB) = " << y45;
    EXPECT_FALSE(above) << "line pixels above y(-45 dB) - 3 px";
}

}  // namespace

TEST(Spectrum, GoldenDefault) {
    Scene s;
    ASSERT_NE(s.o.r, nullptr);
    s.features(ZSR_FEAT_GLOW | ZSR_FEAT_FILL | ZSR_FEAT_PEAK_HOLD);
    FakeRing ring(4096, 60);
    ASSERT_TRUE(s.attach(ring));
    feedSceneA(ring, 60);
    const int64_t now = sceneTs(59) + 100 * kMs;
    s.o.drain(now);
    const Image img = s.o.frame(now);
    const zsr::Rect sp = s.o.layout().spectrum;
    ASSERT_NEAR(sp.h, 120.0f, 0.01f);
    // Not an empty spectrum: the line crosses the carrier and the fill colours the area below the noise line.
    expectLineAtCarrier(img, sp);
    int filled = 0;
    // At -105 dB (below the -100 +- 3 dB noise line, above the -110 dB floor where Aurora is Night itself).
    const int yFill = static_cast<int>(yOfDb(sp, -105.0));
    for (int x = 20; x < 620; x += 7) filled += px(img, x, yFill).g > 16 + 8 ? 1 : 0;
    EXPECT_GT(filled, 60);
    expectMatchesGolden(crop(img, sp), "spectrum_default");
}

TEST(Spectrum, LineCrossesCarrierPeak) {
    Scene s(0.6f);
    ASSERT_NE(s.o.r, nullptr);
    FakeRing ring(4096, 20);
    ASSERT_TRUE(s.attach(ring));
    feedSceneA(ring, 20);
    const int64_t now = sceneTs(19) + 100 * kMs;
    s.o.drain(now);
    const Image img = s.o.frame(now);
    const zsr::Rect sp = s.o.layout().spectrum;
    ASSERT_NEAR(sp.h, 240.0f, 0.01f);
    expectLineAtCarrier(img, sp);
}

TEST(Spectrum, PeakHoldDecays) {
    Scene s(0.6f);
    ASSERT_NE(s.o.r, nullptr);
    setDisplay(s.o.r, [](zsr_display_settings& d) {
        d.features = ZSR_FEAT_PEAK_HOLD;
        d.peak_hold_decay_db_s = 10.0f;
        d.spectrum_averaging = 0.0f;
    });
    FakeRing ring(4096, 64);
    ASSERT_TRUE(s.attach(ring));
    feedNoise(ring, 0, 20, 4096, -45.0f);  // rows 0..19 with the carrier
    s.o.drain(sceneTs(19) + 10 * kMs);
    feedNoise(ring, 20, 1);  // carrier removed at row 20: peak = -45 - 10 * 0.05
    s.o.drain(sceneTs(20) + 10 * kMs);
    const zsr::Rect sp = s.o.layout().spectrum;
    auto peakDb = [&](const Image& img) {
        double best = 1e9;  // the highest (smallest y) peak-line top over the carrier columns
        for (int x : carrierColumns(sp)) {
            const double y = topEdge(img, sp, x, 0.5, peakCoverage);
            if (y >= 0) best = std::min(best, y);
        }
        return best < 1e9 ? dbOfY(sp, best) : -1000.0;
    };
    const double first = peakDb(s.o.frame(sceneTs(20) + 10 * kMs));
    // The cyan line has dropped to the noise: it is not what was measured.
    feedNoise(ring, 21, 20);  // 1 s later (row 40)
    s.o.drain(sceneTs(40) + 10 * kMs);
    const double later = peakDb(s.o.frame(sceneTs(40) + 10 * kMs));
    std::printf("peak hold: %.2f dB, 1 s later %.2f dB\n", first, later);
    EXPECT_NEAR(first, -45.0, 1.5);
    EXPECT_NEAR(first - later, 10.0, 1.5);
}

TEST(Spectrum, AveragingSmoothsNoise) {
    auto lineStd = [](float averaging) {
        Scene s(0.6f);
        if (!s.o.r) return -1.0;
        setDisplay(s.o.r, [averaging](zsr_display_settings& d) { d.spectrum_averaging = averaging; });
        FakeRing ring(4096, 60);
        if (!s.attach(ring)) return -1.0;
        feedNoise(ring, 0, 60);
        const int64_t now = sceneTs(59) + 100 * kMs;
        s.o.drain(now);
        const Image img = s.o.frame(now);
        const zsr::Rect sp = s.o.layout().spectrum;
        std::vector<double> ys;
        for (int x = 20; x < 620; ++x) {
            const double y = lineCentroid(img, sp, x);
            if (y >= 0) ys.push_back(y);
        }
        if (ys.size() < 500) return -1.0;
        double m = 0;
        for (double y : ys) m += y;
        m /= ys.size();
        double v = 0;
        for (double y : ys) v += (y - m) * (y - m);
        return std::sqrt(v / ys.size());
    };
    const double raw = lineStd(0.0f), smooth = lineStd(0.9f);
    std::printf("line y std: averaging 0 -> %.3f px, 0.9 -> %.3f px\n", raw, smooth);
    ASSERT_GT(raw, 0.0);
    ASSERT_GT(smooth, 0.0);
    EXPECT_LT(smooth, raw * 0.7);
}

TEST(Spectrum, GoldenPersistence) {
    auto render = [](uint32_t features) {
        Scene s;
        Image img;
        if (!s.o.r) return img;
        s.features(features);
        FakeRing ring(4096, 60);
        if (!s.attach(ring)) return img;
        feedSceneA(ring, 60);
        const int64_t now = sceneTs(59) + 100 * kMs;
        s.o.drain(now);
        return crop(s.o.frame(now), s.o.layout().spectrum);
    };
    const Image plain = render(0), persist = render(ZSR_FEAT_PERSISTENCE), fill = render(ZSR_FEAT_FILL);
    ASSERT_FALSE(plain.bgra.empty());
    ASSERT_FALSE(persist.bgra.empty());
    ASSERT_FALSE(fill.bgra.empty());
    ASSERT_EQ(persist.h, 120);
    // The trace region has non-background pixels that the plain line does not draw.
    int differ = 0;
    for (int y = 0; y < persist.h; ++y)
        for (int x = 0; x < persist.w; ++x) {
            const Px a = px(plain, x, y), b = px(persist, x, y);
            differ += (std::abs(a.r - b.r) > 3 || std::abs(a.g - b.g) > 3 || std::abs(a.b - b.b) > 3) ? 1 : 0;
        }
    EXPECT_GT(differ, persist.w) << "persistence drew nothing";
    // The fill is absent: rows between -104 and -108 dB (below every trace of the -100 +- 3 dB noise, above the
    // -110 dB floor where Aurora's LUT is Night itself) match the plain render, which FILL would change.
    const zsr::Rect local{0, 0, static_cast<float>(persist.w), static_cast<float>(persist.h)};
    int bottomDiff = 0, fillDiff = 0;
    for (int y = static_cast<int>(std::ceil(yOfDb(local, -104.0))); y <= static_cast<int>(yOfDb(local, -108.0)); ++y)
        for (int x = 0; x < persist.w; ++x) {
            const Px a = px(plain, x, y), b = px(persist, x, y), c = px(fill, x, y);
            bottomDiff += (std::abs(a.r - b.r) > 1 || std::abs(a.g - b.g) > 1 || std::abs(a.b - b.b) > 1) ? 1 : 0;
            fillDiff += (std::abs(a.r - c.r) > 1 || std::abs(a.g - c.g) > 1 || std::abs(a.b - c.b) > 1) ? 1 : 0;
        }
    EXPECT_EQ(bottomDiff, 0) << "persistence must replace the fill";
    EXPECT_GT(fillDiff, persist.w) << "control: FILL changes the bottom rows";
    expectMatchesGolden(persist, "spectrum_persistence");
}

TEST(Spectrum, GoldenLightTheme) {
    Scene s;
    ASSERT_NE(s.o.r, nullptr);
    setDisplay(s.o.r, [](zsr_display_settings& d) {
        d.theme = ZSR_THEME_LIGHT;
        d.features = ZSR_FEAT_GLOW | ZSR_FEAT_FILL | ZSR_FEAT_PEAK_HOLD;  // fix round 1: the light peak-hold colour
    });
    FakeRing ring(4096, 60);
    ASSERT_TRUE(s.attach(ring));
    feedSceneA(ring, 60);
    const int64_t now = sceneTs(59) + 100 * kMs;
    s.o.drain(now);
    const Image img = s.o.frame(now);
    const zsr::Rect sp = s.o.layout().spectrum;
    const Px bg = px(img, static_cast<int>(sp.x), top(sp));
    EXPECT_NEAR(bg.r, 0xF8, 1);
    EXPECT_NEAR(bg.g, 0xFA, 1);
    EXPECT_NEAR(bg.b, 0xFC, 1);
    // The waterfall stays on Night in both themes (P21): its first row below the axis is data, not #F8FAFC.
    const Px wf = px(img, 2, top(s.o.layout().waterfall));
    EXPECT_LT(wf.r, 0xC0);
    expectMatchesGolden(crop(img, sp), "spectrum_light");
}

TEST(Spectrum, HiddenWhenSplitZero) {
    Scene s(0.0f);
    ASSERT_NE(s.o.r, nullptr);
    s.features(ZSR_FEAT_BAND_STRIP | ZSR_FEAT_GLOW | ZSR_FEAT_FILL | ZSR_FEAT_PEAK_HOLD);
    FakeRing ring(4096, 30);
    ASSERT_TRUE(s.attach(ring));
    feedSceneA(ring, 30);
    const int64_t now = sceneTs(29) + 100 * kMs;
    s.o.drain(now);
    const Image img = s.o.frame(now);
    const zsr::Layout lay = s.o.layout();
    EXPECT_EQ(lay.spectrum.h, 0.0f);
    EXPECT_EQ(lay.freqAxis.y, 0.0f);
    EXPECT_EQ(lay.waterfall.y, 36.0f);
    int cyan = 0;
    for (int y = 0; y < 20; ++y)
        for (int x = 0; x < img.w; ++x) cyan += cyanDominant(img, x, y) ? 1 : 0;
    EXPECT_EQ(cyan, 0);
}

TEST(Spectrum, FullResolutionWhenZoomed) {
    Scene s;
    ASSERT_NE(s.o.r, nullptr);
    constexpr uint32_t kBins = 65536;
    const double binHz = kSceneSpanHz / kBins;  // 31.25 Hz
    // 2048 bins (64 kHz) centred on the band: the left edge is bin 31744, 3.2 bins per pixel.
    ASSERT_EQ(zsr_set_view(s.o.r, 0.0, 2048 * binHz, 0), ZSR_OK);
    FakeRing ring(kBins, 4);
    ASSERT_TRUE(s.attach(ring));
    // Two 1-bin carriers 8 bins apart: bin 32769 falls in pixel 320 only, bin 32777 in pixels 322 and 323; pixel 321
    // (bins 32771..32774) holds noise.
    std::vector<float> d(kBins);
    for (int row = 0; row < 4; ++row) {
        for (uint32_t b = 0; b < kBins; ++b) {
            const double u = static_cast<double>(splitmix(static_cast<uint64_t>(row) * 2654435761ull + b) >> 11) /
                             9007199254740992.0;
            d[b] = static_cast<float>(-100.0 + 6.0 * (u - 0.5));
        }
        d[32769] = d[32777] = -50.0f;
        ring.write(d, 100e6, kSceneSpanHz, sceneTs(row));
    }
    const int64_t now = sceneTs(3) + 100 * kMs;
    s.o.drain(now);
    EXPECT_EQ(s.o.impl()->history().width(), 16384u);
    const Image img = s.o.frame(now);
    const zsr::Rect sp = s.o.layout().spectrum;
    auto lineTop = [&](int x) {
        const double y = topEdge(img, sp, x, 0.75, lineCoverage);
        return y < 0 ? 1e9 : y;
    };
    const double a = lineTop(320), gap = lineTop(321), b = std::min(lineTop(322), lineTop(323));
    std::printf("line top: px 320 %.1f, px 321 %.1f, px 322/323 %.1f (y(-50 dB) %.1f)\n", a, gap, b,
                yOfDb(sp, -50.0));
    EXPECT_NEAR(a, yOfDb(sp, -50.0), 3.0);
    EXPECT_NEAR(b, yOfDb(sp, -50.0), 3.0);
    EXPECT_GT(gap, a + 10.0) << "the carriers merged into one maximum";
    EXPECT_GT(gap, b + 10.0) << "the carriers merged into one maximum";
}

TEST(Spectrum, SurvivesDeviceRecovery) {
    Scene s(0.6f);
    ASSERT_NE(s.o.r, nullptr);
    setDisplay(s.o.r, [](zsr_display_settings& d) {
        d.theme = ZSR_THEME_LIGHT;
        d.features = ZSR_FEAT_PEAK_HOLD;
    });
    FakeRing ring(4096, 64);
    ASSERT_TRUE(s.attach(ring));
    feedSceneA(ring, 20);
    s.o.drain(sceneTs(19) + 100 * kMs);
    s.o.impl()->debugSimulateDeviceLoss();
    EXPECT_EQ(zsr_render_frame(s.o.r, sceneTs(19) + 100 * kMs), ZSR_ERR_DEVICE_LOST);
    ASSERT_EQ(zsr_recover(s.o.r), ZSR_OK) << zsr_last_error();
    feedSceneA(ring, 20, 4096, 100e6, 20);  // GPU state was released with the device
    const int64_t now = sceneTs(39) + 100 * kMs;
    s.o.drain(now);
    const Image img = s.o.frame(now);
    const zsr::Rect sp = s.o.layout().spectrum;
    ASSERT_NEAR(sp.h, 240.0f, 0.01f);
    // The light theme survived: background #F8FAFC.
    const Px bg = px(img, 1, 1);
    EXPECT_NEAR(bg.r, 0xF8, 1);
    EXPECT_NEAR(bg.g, 0xFA, 1);
    EXPECT_NEAR(bg.b, 0xFC, 1);
    // The line (#0E7490 in the light theme) crosses the carrier at -45 dB again.
    const double y45 = yOfDb(sp, -45.0);
    bool hit = false;
    for (int x : carrierColumns(sp))
        for (int y = static_cast<int>(y45) - 3; y <= static_cast<int>(y45) + 3; ++y) {
            const Px p = px(img, x, y);
            hit |= p.g > p.r + 60 && p.b > p.r + 60;
        }
    EXPECT_TRUE(hit) << "no line pixel within 3 px of y(-45 dB) after zsr_recover";
}

// ---- Fix round 1 ------------------------------------------------------------------------------------------------------

namespace {

// Deterministic noise -100 +- 3 dB for bin b of frame `row`.
float noiseAt(int row, uint32_t b) {
    const double u =
        static_cast<double>(splitmix(static_cast<uint64_t>(row) * 2654435761ull + b) >> 11) / 9007199254740992.0;
    return static_cast<float>(-100.0 + 6.0 * (u - 0.5));
}

}  // namespace

// I1: a 524288-bin frame in a 128 px rect (4000 bins per pixel, block-unaligned at both ends of every column): the max,
// min, mean and peakMax columns match a CPU reference over the same bins.
TEST(Spectrum, WideFftColumnsMatchCpuReference) {
    Offscreen o(128, 400);
    ASSERT_NE(o.r, nullptr);
    constexpr uint32_t kBins = 524288;
    // 0.256 bins/Hz: span 2 MHz over 128 px is 4000 bins/px, and the left edge is bin 1000 (= 15 * 64 + 40).
    ASSERT_EQ(zsr_set_view(o.r, -20093.75, 2.0e6, 0), ZSR_OK);
    FakeRing ring(kBins, 2);
    ASSERT_EQ(zsr_attach_ring(o.r, ring.header()), ZSR_OK);
    std::vector<float> d(kBins);
    for (uint32_t b = 0; b < kBins; ++b) d[b] = noiseAt(7, b);
    for (uint32_t b = 1000; b < kBins; b += 3989) d[b] = -40.0f - static_cast<float>(b % 17);  // spikes anywhere
    ring.write(d, 100e6, kSceneSpanHz, sceneTs(0));
    const int64_t now = sceneTs(0) + 100 * kMs;
    o.drain(now);
    ASSERT_FALSE(o.frame(now).bgra.empty());
    const zsr::gpu::SpectrumPass& sp = o.impl()->spectrum();
    ASSERT_EQ(sp.bins(), kBins);
    const auto cols = sp.debugReadColumns();
    ASSERT_EQ(cols.size(), 128u);
    int bad = 0;
    for (uint32_t x = 0; x < 128; ++x) {
        const uint32_t b0 = 1000 + 4000 * x, b1 = b0 + 4000;
        float mx = -1e30f, mn = 1e30f;
        double sum = 0;
        for (uint32_t b = b0; b < b1; ++b) {
            mx = std::max(mx, d[b]);
            mn = std::min(mn, d[b]);
            sum += d[b];
        }
        const double mean = sum / 4000.0;
        const auto& c = cols[x];
        if (c[0] != mx || c[1] != mn || std::abs(c[2] - mean) > 2e-3 || c[3] != mx) {
            if (++bad <= 5)
                ADD_FAILURE() << "column " << x << ": gpu (" << c[0] << ", " << c[1] << ", " << c[2] << ", " << c[3]
                              << ") cpu (" << mx << ", " << mn << ", " << mean << ", " << mx << ")";
        }
    }
    EXPECT_EQ(bad, 0);
}

// I1: columns() is not re-dispatched for a display frame without a new FFT frame or a view change.
TEST(Spectrum, ColumnsSkippedWhenNothingChanged) {
    Scene s;
    ASSERT_NE(s.o.r, nullptr);
    FakeRing ring(4096, 20);
    ASSERT_TRUE(s.attach(ring));
    feedSceneA(ring, 20);
    const int64_t now = sceneTs(19) + 100 * kMs;
    s.o.drain(now);
    const Image a = s.o.frame(now);
    const uint64_t n1 = s.o.impl()->spectrum().debugColumnsDispatches();
    ASSERT_GT(n1, 0u);
    const Image b = s.o.frame(now);
    EXPECT_EQ(s.o.impl()->spectrum().debugColumnsDispatches(), n1) << "nothing changed, yet columns were recomputed";
    EXPECT_EQ(compareImages(crop(a, s.o.layout().spectrum), crop(b, s.o.layout().spectrum), 0).fractionOver, 0.0);
    ASSERT_EQ(zsr_set_view(s.o.r, 0.0, 1.0e6, 0), ZSR_OK);
    ASSERT_FALSE(s.o.frame(now).bgra.empty());
    EXPECT_EQ(s.o.impl()->spectrum().debugColumnsDispatches(), n1 + 1) << "a view change must recompute the columns";
    feedSceneA(ring, 1, 4096, 100e6, 20);
    s.o.drain(sceneTs(20) + 100 * kMs);
    EXPECT_GT(s.o.impl()->spectrum().debugColumnsDispatches(), n1 + 1) << "a new frame must recompute the columns";
}

// M1, M8: NaN / -inf / +inf bins keep avg and peak finite; a bin whose first value is NaN is seeded by its first finite
// value (not -300 dB); the line is drawn.
TEST(Spectrum, NonFiniteBinsKeepAveragesFinite) {
    Scene s;
    ASSERT_NE(s.o.r, nullptr);
    FakeRing ring(4096, 4);
    ASSERT_TRUE(s.attach(ring));
    constexpr float nan = std::numeric_limits<float>::quiet_NaN(), inf = std::numeric_limits<float>::infinity();
    std::vector<float> d(4096);
    for (int row = 0; row < 2; ++row) {
        for (uint32_t b = 0; b < 4096; ++b) d[b] = noiseAt(row, b);
        d[100] = nan;
        d[200] = -inf;
        d[400] = inf;
        d[300] = row == 0 ? nan : -80.0f;
        ring.write(d, 100e6, kSceneSpanHz, sceneTs(row));
    }
    const int64_t now = sceneTs(1) + 100 * kMs;
    s.o.drain(now);
    const Image img = s.o.frame(now);
    const zsr::gpu::SpectrumPass& sp = s.o.impl()->spectrum();
    const std::vector<float> avg = sp.debugReadAvg(), peak = sp.debugReadPeak();
    ASSERT_EQ(avg.size(), 4096u);
    ASSERT_EQ(peak.size(), 4096u);
    int nonFinite = 0;
    for (size_t i = 0; i < avg.size(); ++i) nonFinite += (std::isfinite(avg[i]) && std::isfinite(peak[i])) ? 0 : 1;
    EXPECT_EQ(nonFinite, 0);
    EXPECT_FLOAT_EQ(avg[300], -80.0f) << "seeded from the first finite value";
    EXPECT_FLOAT_EQ(peak[300], -80.0f);
    for (const auto& c : sp.debugReadColumns())
        for (float v : c) ASSERT_TRUE(std::isfinite(v) && v >= -300.0f && v <= 300.0f) << v;
    int lineCols = 0;
    const zsr::Rect r = s.o.layout().spectrum;
    for (int x = 0; x < img.w; ++x)
        for (int y = top(r); y < bottom(r); ++y)
            if (cyanDominant(img, x, y)) {
                ++lineCols;
                break;
            }
    EXPECT_GT(lineCols, 600);
}

// M8: persistence restarts on a view change and on a resize.
TEST(Spectrum, PersistenceResetsOnViewChangeAndResize) {
    Scene s;
    ASSERT_NE(s.o.r, nullptr);
    s.features(ZSR_FEAT_PERSISTENCE);
    FakeRing ring(4096, 64);
    ASSERT_TRUE(s.attach(ring));
    feedSceneA(ring, 30);
    s.o.drain(sceneTs(29) + 100 * kMs);
    ASSERT_FALSE(s.o.frame(sceneTs(29) + 100 * kMs).bgra.empty());
    EXPECT_GT(s.o.impl()->spectrum().debugPersistenceSum(), 100.0);
    ASSERT_EQ(zsr_set_view(s.o.r, 0.0, 1.0e6, 0), ZSR_OK);
    ASSERT_FALSE(s.o.frame(sceneTs(29) + 100 * kMs).bgra.empty());
    EXPECT_EQ(s.o.impl()->spectrum().debugPersistenceSum(), 0.0) << "a view change must reset persistence";

    feedSceneA(ring, 10, 4096, 100e6, 30);
    s.o.drain(sceneTs(39) + 100 * kMs);
    EXPECT_GT(s.o.impl()->spectrum().debugPersistenceSum(), 10.0);
    ASSERT_EQ(zsr_resize(s.o.r, 600, 400, 1.0f), ZSR_OK);
    ASSERT_FALSE(s.o.frame(sceneTs(39) + 100 * kMs).bgra.empty());
    EXPECT_EQ(s.o.impl()->spectrum().cols(), 600u);
    EXPECT_EQ(s.o.impl()->spectrum().debugPersistenceSum(), 0.0) << "a resize must reset persistence";
}

// M8: the FFT size changes inside the same ring mid-run (4096 -> 1024): the pass follows and the line is right.
TEST(Spectrum, FftSizeChangeMidRun) {
    Scene s(0.6f);
    ASSERT_NE(s.o.r, nullptr);
    s.features(ZSR_FEAT_PEAK_HOLD);
    FakeRing ring(4096, 64);
    ASSERT_TRUE(s.attach(ring));
    feedSceneA(ring, 30, 4096);
    s.o.drain(sceneTs(29) + 100 * kMs);
    EXPECT_EQ(s.o.impl()->spectrum().bins(), 4096u);
    feedSceneA(ring, 20, 1024, 100e6, 30);
    const int64_t now = sceneTs(49) + 100 * kMs;
    s.o.drain(now);
    const Image img = s.o.frame(now);
    EXPECT_EQ(s.o.impl()->spectrum().bins(), 1024u);
    EXPECT_EQ(s.o.impl()->spectrum().debugReadAvg().size(), 1024u);
    expectLineAtCarrier(img, s.o.layout().spectrum);
}

// Ruling (fix round 1): in the light theme the peak hold is #475569 at alpha 0.6 (Warm white is invisible on #F8FAFC).
TEST(Spectrum, LightPeakHoldVisible) {
    Scene s(0.6f);
    ASSERT_NE(s.o.r, nullptr);
    setDisplay(s.o.r, [](zsr_display_settings& d) {
        d.theme = ZSR_THEME_LIGHT;
        d.features = ZSR_FEAT_PEAK_HOLD;
        d.spectrum_averaging = 0.0f;
    });
    FakeRing ring(4096, 64);
    ASSERT_TRUE(s.attach(ring));
    feedNoise(ring, 0, 20, 4096, -45.0f);
    feedNoise(ring, 20, 10);  // the line drops to the noise; the peak hold stays near -50 dB
    const int64_t now = sceneTs(29) + 10 * kMs;
    s.o.drain(now);
    const Image img = s.o.frame(now);
    const zsr::Rect sp = s.o.layout().spectrum;
    // 0.6 * #475569 + 0.4 * #F8FAFC = (142, 151, 164).
    int hits = 0;
    for (int x : carrierColumns(sp))
        for (int y = top(sp); y < static_cast<int>(yOfDb(sp, -70.0)); ++y) {
            const Px p = px(img, x, y);
            hits += (std::abs(p.r - 142) <= 6 && std::abs(p.g - 151) <= 6 && std::abs(p.b - 164) <= 6) ? 1 : 0;
        }
    EXPECT_GT(hits, 0) << "no #475569 alpha 0.6 peak-hold pixel above -70 dB in the carrier columns";
}
