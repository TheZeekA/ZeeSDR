// SPDX-License-Identifier: GPL-3.0-or-later
// Display settings on the GPU (Task 8): atomic validation, palette recolouring, auto-levels, contrast, the reduction
// switch and the frame cap. Offscreen 640 x 400, features 0, drawText false (pixel-test defaults, R2); level assertions
// use levelAt (the palette-inverse dB metric), never luma.
#include <gtest/gtest.h>

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <string>
#include <utility>
#include <vector>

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

int64_t sceneTs(int row) { return kSceneFirstTsNs + static_cast<int64_t>(row) * kSceneRowNs; }

int rowY(const zsr::Rect& wf, int row) { return static_cast<int>(std::lround(wf.y)) + row; }

uint64_t splitmix(uint64_t x) {
    x += 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}

bool sameSettings(const zsr_display_settings& a, const zsr_display_settings& b) {
    return a.struct_size == b.struct_size && a.palette == b.palette && a.auto_levels == b.auto_levels &&
           a.min_db == b.min_db && a.max_db == b.max_db && a.contrast == b.contrast && a.reduction == b.reduction &&
           a.split == b.split && a.features == b.features && a.spectrum_averaging == b.spectrum_averaging &&
           a.peak_hold_decay_db_s == b.peak_hold_decay_db_s && a.max_fps == b.max_fps && a.theme == b.theme;
}

// Fills the waterfall (>= 281 valid rows at 640 x 400 split 0.3) so no Night row is left.
void feedFull(FakeRing& ring, float noiseDb = -100.0f) { feedSceneA(ring, 300, 4096, 100e6, 0, noiseDb); }

}  // namespace

TEST(Levels, RejectedDisplayLeavesStateUnchanged) {
    Offscreen o;
    ASSERT_NE(o.r, nullptr);
    zsr_display_settings s{};
    s.struct_size = sizeof s;
    ASSERT_EQ(zsr_display_defaults(&s), ZSR_OK);
    s.palette = 2;
    s.auto_levels = 0;
    s.min_db = -100.0f;
    s.max_db = -20.0f;
    s.contrast = 1.5f;
    s.reduction = ZSR_REDUCE_AVERAGE;
    s.split = 0.2f;
    s.features = ZSR_FEAT_GLOW | ZSR_FEAT_CROSSHAIR;
    s.spectrum_averaging = 0.5f;
    s.peak_hold_decay_db_s = 20.0f;
    s.max_fps = 30;
    s.theme = ZSR_THEME_LIGHT;
    ASSERT_EQ(zsr_set_display(o.r, &s), ZSR_OK) << zsr_last_error();
    ASSERT_TRUE(sameSettings(o.impl()->displaySettings(), s));
    FakeRing ring(4096, 40);
    ASSERT_EQ(zsr_attach_ring(o.r, ring.header()), ZSR_OK);
    feedSceneA(ring, 40);
    o.drain(sceneTs(39) + 100 * kMs);
    const Image before = o.frame(sceneTs(39) + 100 * kMs);
    ASSERT_FALSE(before.bgra.empty());

    constexpr float nan = std::numeric_limits<float>::quiet_NaN();
    const std::vector<std::function<void(zsr_display_settings&)>> bad = {
        [](zsr_display_settings& d) { d.palette = 99; },
        [](zsr_display_settings& d) { d.min_db = d.max_db; },
        [&](zsr_display_settings& d) { d.max_db = nan; },
        [](zsr_display_settings& d) { d.contrast = 9.0f; },
        [](zsr_display_settings& d) { d.split = 0.95f; },
        [](zsr_display_settings& d) { d.spectrum_averaging = 1.0f; },
        [](zsr_display_settings& d) { d.peak_hold_decay_db_s = 500.0f; },
        [](zsr_display_settings& d) { d.max_fps = 5000; },
        [](zsr_display_settings& d) { d.theme = 7; },
        [](zsr_display_settings& d) { d.features |= 0x8000u; },
        // A valid palette change together with a bad contrast: neither is applied.
        [](zsr_display_settings& d) {
            d.palette = 4;
            d.contrast = 0.0f;
        },
    };
    for (size_t i = 0; i < bad.size(); ++i) {
        zsr_display_settings d = s;
        bad[i](d);
        EXPECT_EQ(zsr_set_display(o.r, &d), ZSR_ERR_INVALID_ARG) << "case " << i;
        EXPECT_TRUE(sameSettings(o.impl()->displaySettings(), s)) << "case " << i << " changed the latched settings";
    }
    // The rejected palette change did not reach the render thread either: the next frame is pixel-identical (still
    // palette 2, min/max/contrast unchanged).
    const Image after = o.frame(sceneTs(39) + 100 * kMs);
    ASSERT_FALSE(after.bgra.empty());
    EXPECT_EQ(compareImages(after, before, 0).fractionOver, 0.0);
    EXPECT_TRUE(sameSettings(o.impl()->displaySettings(), s));
}

TEST(Levels, PaletteChangeRecoloursWholeHistoryNextFrame) {
    Offscreen o;
    ASSERT_NE(o.r, nullptr);
    FakeRing ring(4096, 300);
    ASSERT_EQ(zsr_attach_ring(o.r, ring.header()), ZSR_OK);
    feedFull(ring);
    const int64_t now = sceneTs(299) + 100 * kMs;
    o.drain(now);
    const zsr::Rect wf = o.layout().waterfall;
    const int x0 = static_cast<int>(std::lround(wf.x)), x1 = static_cast<int>(std::lround(wf.x + wf.w));
    const int y0 = static_cast<int>(std::lround(wf.y)), y1 = static_cast<int>(std::lround(wf.y + wf.h));

    auto isGrey = [](const Image& img, int x, int y) {
        const uint8_t* p = &img.bgra[(static_cast<size_t>(y) * img.w + x) * 4];
        return std::abs(int(p[2]) - int(p[1])) <= 1 && std::abs(int(p[1]) - int(p[0])) <= 1;
    };
    const Image aurora = o.frame(now);
    int greyAurora = 0;
    for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x) greyAurora += isGrey(aurora, x, y) ? 1 : 0;
    EXPECT_LT(greyAurora, (x1 - x0) * (y1 - y0) / 4) << "Aurora must not look grey";

    setDisplay(o.r, [](zsr_display_settings& d) { d.palette = 5; });  // Grayscale, no new FFT frame
    const Image grey = o.frame(now);
    int notGrey = 0;
    for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x) notGrey += isGrey(grey, x, y) ? 0 : 1;
    EXPECT_EQ(notGrey, 0) << "every waterfall pixel, old rows included, must be grey after the palette change";
    EXPECT_GT(compareImages(crop(grey, wf), crop(aurora, wf), 0).fractionOver, 0.5);
}

TEST(Levels, GoldenAutoLevels) {
    // Auto-levels on a scene whose noise sits at -80 dB gives the same look as manual levels on noise at -100 dB.
    auto render = [](float noiseDb, bool autoLevels, Image& out) {
        Offscreen o;
        ASSERT_NE(o.r, nullptr);
        setDisplay(o.r, [&](zsr_display_settings& d) { d.auto_levels = autoLevels ? 1 : 0; });
        FakeRing ring(4096, 300);
        ASSERT_EQ(zsr_attach_ring(o.r, ring.header()), ZSR_OK);
        feedFull(ring, noiseDb);
        const int64_t now = sceneTs(299) + 100 * kMs;
        o.drain(now);
        out = o.frame(now);
    };
    Image autoImg, manualImg;
    render(-80.0f, true, autoImg);
    ASSERT_FALSE(autoImg.bgra.empty());
    expectMatchesGolden(crop(autoImg, Offscreen(640, 400).layout().waterfall), "waterfall_autolevels");

    render(-100.0f, false, manualImg);
    ASSERT_FALSE(manualImg.bgra.empty());
    // Noise-only columns (clear of every carrier): mean level in the manual -110 / -30 scale vs the auto picture's
    // own scale. The metric inverts the palette, so both are read as t * 80 - 110.
    Offscreen probe(640, 400);
    const zsr::Rect wf = probe.layout().waterfall;
    double sumAuto = 0, sumManual = 0;
    int n = 0;
    for (int y = rowY(wf, 5); y < rowY(wf, 250); y += 5) {
        for (int x = 500; x < 560; ++x) {  // +700 kHz carrier is at x ~ 567 and the -45 dB one at ~ 480
            sumAuto += levelAt(autoImg, x, y);
            sumManual += levelAt(manualImg, x, y);
            ++n;
        }
    }
    const double meanAuto = sumAuto / n, meanManual = sumManual / n;
    std::printf("noise floor level: auto %.2f, manual(-100 dB) %.2f\n", meanAuto, meanManual);
    EXPECT_NEAR(meanAuto, meanManual, 6.0) << "the auto-levelled noise floor must look like noise at -100 dB";
    EXPECT_LT(meanAuto, -90.0) << "the noise floor must be dark";
}

TEST(Levels, AutoLevelsUsesOnlyBinsInView) {
    // With the view on the quiet half only, the loud half must not raise max: the picture matches a quiet-only scene.
    Offscreen o;
    ASSERT_NE(o.r, nullptr);
    setDisplay(o.r, [](zsr_display_settings& d) { d.auto_levels = 1; });
    ASSERT_EQ(zsr_set_view(o.r, -kSceneSpanHz / 4, kSceneSpanHz / 2, 0), ZSR_OK);
    constexpr uint32_t kBins = 4096;
    FakeRing ring(kBins, 300);
    ASSERT_EQ(zsr_attach_ring(o.r, ring.header()), ZSR_OK);
    std::vector<float> d(kBins);
    for (int row = 0; row < 300; ++row) {
        for (uint32_t b = 0; b < kBins; ++b) {
            const double u = static_cast<double>(splitmix(static_cast<uint64_t>(row) * 7919u + b) >> 11) /
                             9007199254740992.0;
            // Lower half (the view): -100 +- 3 dB; upper half: loud -20 dB.
            d[b] = b < kBins / 2 ? static_cast<float>(-100.0 + 6.0 * (u - 0.5)) : -20.0f;
        }
        ring.write(d, 100e6, kSceneSpanHz, sceneTs(row));
    }
    const int64_t now = sceneTs(299) + 100 * kMs;
    o.drain(now);
    const Image img = o.frame(now);
    const zsr::Rect wf = o.layout().waterfall;
    // The scale follows the visible noise (-100 +- 3): its pixels span a wide part of the palette, i.e. the level metric
    // over the fixed -110 / -30 scale is nowhere near the dark floor it would be if the -20 dB half set max.
    double lo = 1e9, hi = -1e9;
    for (int x = 20; x < 620; x += 3) {
        const double l = levelAt(img, x, rowY(wf, 100));
        lo = std::min(lo, l);
        hi = std::max(hi, l);
    }
    std::printf("in-view auto-levelled spread: %.1f .. %.1f\n", lo, hi);
    EXPECT_GT(hi - lo, 15.0);
}

TEST(Levels, ReductionChangeRebuildsPyramid) {
    // R29: 16384 bins, so level 0 is the raw frame and only the pyramid depends on the reduction.
    Offscreen o;
    ASSERT_NE(o.r, nullptr);
    setDisplay(o.r, [](zsr_display_settings& d) { d.reduction = ZSR_REDUCE_AVERAGE; });
    constexpr uint32_t kBins = 16384, kCarrier = 9001;
    FakeRing ring(kBins, 8);
    ASSERT_EQ(zsr_attach_ring(o.r, ring.header()), ZSR_OK);
    std::vector<float> d(kBins);
    for (int row = 0; row < 8; ++row) {
        for (uint32_t b = 0; b < kBins; ++b) {
            const double u = static_cast<double>(splitmix(static_cast<uint64_t>(row) * 2654435761ull + b) >> 11) /
                             9007199254740992.0;
            d[b] = static_cast<float>(-100.0 + 6.0 * (u - 0.5));
        }
        d[kCarrier] = -50.0f;
        ring.write(d, 100e6, kSceneSpanHz, sceneTs(row));
    }
    const int64_t now = sceneTs(7) + 100 * kMs;
    o.drain(now);
    const zsr::Rect wf = o.layout().waterfall;
    const int xc = static_cast<int>(std::floor(wf.x + (kCarrier + 0.5) / kBins * wf.w));
    auto contrast = [&](const Image& img) {
        double carrier = -1e9, noise = 0;
        int n = 0;
        const int y = rowY(wf, 3);  // an old row (no row is ingested after the switch)
        for (int dx = -1; dx <= 1; ++dx) carrier = std::max(carrier, levelAt(img, xc + dx, y));
        for (int x = 20; x < 620; ++x) {
            if (std::abs(x - xc) <= 4) continue;
            noise += levelAt(img, x, y);
            ++n;
        }
        return carrier - noise / n;
    };
    const double before = contrast(o.frame(now));
    const uint64_t ingested = getStats(o.r).fft_frames_ingested;
    setDisplay(o.r, [](zsr_display_settings& s) { s.reduction = ZSR_REDUCE_PEAK; });
    const double after = contrast(o.frame(now));
    EXPECT_EQ(getStats(o.r).fft_frames_ingested, ingested) << "no new frames between the two pictures";
    std::printf("carrier above noise: average %.2f dB, after switching to peak %.2f dB\n", before, after);
    EXPECT_LT(before, 10.0);
    EXPECT_GT(after, before + 25.0) << "the old rows' carrier must rise once the pyramid is rebuilt with PEAK";
}

TEST(Levels, ContrastChangesMidtones) {
    Offscreen o;
    ASSERT_NE(o.r, nullptr);
    constexpr uint32_t kBins = 4096;
    FakeRing ring(kBins, 16);
    ASSERT_EQ(zsr_attach_ring(o.r, ring.header()), ZSR_OK);
    std::vector<float> d(kBins);
    for (uint32_t b = 0; b < kBins; ++b) d[b] = b < kBins / 3 ? -110.0f : (b < 2 * kBins / 3 ? -70.0f : -30.0f);
    for (int row = 0; row < 16; ++row) ring.write(d, 100e6, kSceneSpanHz, sceneTs(row));
    const int64_t now = sceneTs(15) + 100 * kMs;
    o.drain(now);
    const zsr::Rect wf = o.layout().waterfall;
    const int y = rowY(wf, 5);
    const int xLow = static_cast<int>(wf.x + wf.w / 6), xMid = static_cast<int>(wf.x + wf.w / 2),
              xHigh = static_cast<int>(wf.x + wf.w * 5 / 6);

    setDisplay(o.r, [](zsr_display_settings& s) { s.contrast = 1.0f; });
    const Image c1 = o.frame(now);
    setDisplay(o.r, [](zsr_display_settings& s) { s.contrast = 2.0f; });
    const Image c2 = o.frame(now);
    const double low1 = levelAt(c1, xLow, y), mid1 = levelAt(c1, xMid, y), high1 = levelAt(c1, xHigh, y);
    const double low2 = levelAt(c2, xLow, y), mid2 = levelAt(c2, xMid, y), high2 = levelAt(c2, xHigh, y);
    std::printf("levels at contrast 1: %.1f %.1f %.1f; at contrast 2: %.1f %.1f %.1f\n", low1, mid1, high1, low2,
                mid2, high2);
    EXPECT_NEAR(mid1, -70.0, 2.0);
    EXPECT_LT(mid2, mid1 - 10.0) << "contrast 2 must darken the -70 dB midtone (t = 0.5 -> 0.25)";
    EXPECT_NEAR(low2, low1, 1.5);
    EXPECT_NEAR(high2, high1, 1.5);
    EXPECT_NEAR(low1, -110.0, 2.0);
    EXPECT_NEAR(high1, -30.0, 2.0);
}

TEST(Levels, MaxFpsSyncInterval) {
    Offscreen o;
    ASSERT_NE(o.r, nullptr);
    o.impl()->debugSetRefreshHz(180.0);
    struct Case {
        int32_t maxFps;
        int expected;
    };
    for (const Case c : {Case{90, 2}, Case{60, 3}, Case{30, 4} /* ceil(6) capped at 4 */, Case{0, 1}, Case{180, 1},
                         Case{1000, 1}, Case{45, 4}}) {
        setDisplay(o.r, [&](zsr_display_settings& d) { d.max_fps = c.maxFps; });
        EXPECT_EQ(o.impl()->presentInterval(), c.expected) << "max_fps " << c.maxFps;
    }
    o.impl()->debugSetRefreshHz(60.0);
    setDisplay(o.r, [](zsr_display_settings& d) { d.max_fps = 30; });
    EXPECT_EQ(o.impl()->presentInterval(), 2);
}


// ---- Fix round 1 ------------------------------------------------------------------------------------------------------

TEST(Levels, PaletteSurvivesDeviceRecovery) {
    Offscreen o;
    ASSERT_NE(o.r, nullptr);
    setDisplay(o.r, [](zsr_display_settings& d) { d.palette = 5; });  // Grayscale
    FakeRing ring(4096, 700);
    ASSERT_EQ(zsr_attach_ring(o.r, ring.header()), ZSR_OK);
    feedSceneA(ring, 300);
    o.drain(sceneTs(299) + 100 * kMs);
    o.impl()->debugSimulateDeviceLoss();
    EXPECT_EQ(zsr_render_frame(o.r, sceneTs(299) + 100 * kMs), ZSR_ERR_DEVICE_LOST);
    ASSERT_EQ(zsr_recover(o.r), ZSR_OK) << zsr_last_error();
    feedSceneA(ring, 300, 4096, 100e6, 300);  // the history was released with the device
    const int64_t now = sceneTs(599) + 100 * kMs;
    o.drain(now);
    const Image img = o.frame(now);
    ASSERT_FALSE(img.bgra.empty());
    const zsr::Rect wf = o.layout().waterfall;
    int notGrey = 0;
    for (int y = static_cast<int>(std::lround(wf.y)); y < static_cast<int>(std::lround(wf.y + wf.h)); ++y)
        for (int x = static_cast<int>(wf.x); x < static_cast<int>(wf.x + wf.w); ++x) {
            const uint8_t* p = &img.bgra[(static_cast<size_t>(y) * img.w + x) * 4];
            notGrey += (std::abs(int(p[2]) - int(p[1])) <= 1 && std::abs(int(p[1]) - int(p[0])) <= 1) ? 0 : 1;
        }
    EXPECT_EQ(notGrey, 0) << "the selected palette must survive zsr_recover";
}

TEST(Levels, IntervalRoundingTolerance) {
    Offscreen o;
    ASSERT_NE(o.r, nullptr);
    struct Case {
        double hz;
        int32_t fps;
        int expected;
    };
    // ceil(refresh / max_fps - 1e-3): a rational DWM rate just above a multiple does not skip an interval.
    for (const Case c : {Case{60.004, 30, 2}, Case{59.94, 30, 2}, Case{143.99, 60, 3}, Case{60.0, 30, 2},
                         Case{60.0, 60, 1}, Case{60.004, 60, 1}, Case{60.0, 45, 2}, Case{180.0, 30, 4}}) {
        o.impl()->debugSetRefreshHz(c.hz);
        setDisplay(o.r, [&](zsr_display_settings& d) { d.max_fps = c.fps; });
        EXPECT_EQ(o.impl()->presentInterval(), c.expected) << c.hz << " Hz, max_fps " << c.fps;
    }
}

TEST(Levels, StepPassesCappedIntervalToPresent) {
    Offscreen o;
    ASSERT_NE(o.r, nullptr);
    o.impl()->debugSetRefreshHz(180.0);
    for (const auto& c : {std::pair<int32_t, int>{90, 2}, {60, 3}, {30, 4}, {0, 1}}) {
        setDisplay(o.r, [&](zsr_display_settings& d) { d.max_fps = c.first; });
        ASSERT_EQ(zsr_render_frame(o.r, 0), ZSR_OK);
        EXPECT_EQ(o.impl()->debugLastPresentInterval(), c.second) << "max_fps " << c.first;
        EXPECT_EQ(o.impl()->debugLastPresentInterval(), o.impl()->presentInterval());
    }
}

TEST(Levels, AutoLevelsResetWhenToggledOn) {
    Offscreen o;
    ASSERT_NE(o.r, nullptr);
    setDisplay(o.r, [](zsr_display_settings& d) { d.auto_levels = 1; });  // ingest updates the levels
    FakeRing ring(4096, 300);
    ASSERT_EQ(zsr_attach_ring(o.r, ring.header()), ZSR_OK);
    feedFull(ring, -80.0f);
    const int64_t now = sceneTs(299) + 100 * kMs;
    o.drain(now);
    setDisplay(o.r, [](zsr_display_settings& d) { d.auto_levels = 0; });
    const Image manual = o.frame(now);
    setDisplay(o.r, [](zsr_display_settings& d) { d.auto_levels = 1; });
    const Image reenabled = o.frame(now);  // no frame arrived since: stale auto levels must not be reused
    const zsr::Rect wf = o.layout().waterfall;
    EXPECT_EQ(compareImages(crop(reenabled, wf), crop(manual, wf), 0).fractionOver, 0.0);
}
