// SPDX-License-Identifier: GPL-3.0-or-later
// Text layer and crosshair readout (Task 11). Offscreen 640 x 400 with the pixel-test defaults (features 0, auto_levels
// 0) and drawText = true set explicitly (the helper's default is false, R2). Scenes use FakeRing(4096, 120) + feedSceneA
// 120 rows + drain (R1). Fonts and ClearType differ between machines, so text is checked by presence and position
// (bright-pixel coverage in expected rectangles), never by exact glyphs; goldens stay text-free (P18).
#include <gtest/gtest.h>

#include <windows.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "core/format.h"
#include "core/layout.h"
#include "gpu/renderer.h"
#include "gpu/text_layer.h"
#include "support/fake_ring.h"
#include "support/golden.h"
#include "support/offscreen.h"
#include "support/scene.h"
#include "support/test_env.h"
#include "zeesdr_render.h"

using namespace zsr_test;

namespace {

constexpr int64_t kMs = 1'000'000;
constexpr int kW = 640, kH = 400;

int64_t sceneTs(int row) { return kSceneFirstTsNs + static_cast<int64_t>(row) * kSceneRowNs; }

double lum(const Image& img, int x, int y) {
    if (x < 0 || y < 0 || x >= img.w || y >= img.h) return 0;
    const uint8_t* p = &img.bgra[(static_cast<size_t>(y) * img.w + x) * 4];
    return (0.2126 * p[2] + 0.7152 * p[1] + 0.0722 * p[0]) / 255.0;
}
// Pixels with luminance > 0.6 in [x0, x1) x [y0, y1).
int brightIn(const Image& img, int x0, int y0, int x1, int y1) {
    int n = 0;
    for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x) n += lum(img, x, y) > 0.6 ? 1 : 0;
    return n;
}
// Pixels that differ in any channel in [x0, x1) x [y0, y1).
int diffIn(const Image& a, const Image& b, int x0, int y0, int x1, int y1) {
    int n = 0;
    for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x) {
            const size_t i = (static_cast<size_t>(y) * a.w + x) * 4;
            n += (a.bgra[i] != b.bgra[i] || a.bgra[i + 1] != b.bgra[i + 1] || a.bgra[i + 2] != b.bgra[i + 2]) ? 1 : 0;
        }
    return n;
}
bool inside(const zsr::Rect& in, const zsr::Rect& out) {
    return in.x >= out.x && in.y >= out.y && in.right() <= out.right() && in.bottom() <= out.bottom();
}

void setText(Offscreen& o, bool on) {
    zsr::gpu::RenderOptions opt = o.impl()->options();
    opt.drawText = on;
    o.impl()->setOptions(opt);
}

zsr_status pointer(zsr_renderer* r, int32_t kind, float x, float y) {
    zsr_pointer_event e{};
    e.struct_size = sizeof e;
    e.kind = kind;
    e.device = ZSR_DEV_MOUSE;
    e.x = x;
    e.y = y;
    return zsr_pointer(r, &e);
}

zsr_cursor_readout readout(zsr_renderer* r) {
    zsr_cursor_readout c{};
    c.struct_size = sizeof c;
    EXPECT_EQ(zsr_get_cursor_readout(r, &c), ZSR_OK) << zsr_last_error();
    return c;
}

// x of an offset from the centre at full span (2.048 MHz over 640 px).
double hzToX(double offsetHz) { return (offsetHz + kSceneSpanHz / 2) / kSceneSpanHz * kW; }
// Inside the pixel column that shows the -45 dB carrier (bins 2648..2649 = +300.0 .. +301.0 kHz).
constexpr float kCarrierX = 413.9f;

// Offscreen 640 x 400, split 0.3, drawText on, scene A of 120 rows at 100 MHz, drained.
struct Scene {
    Offscreen o;
    FakeRing ring;
    explicit Scene(int w = kW, int h = kH, double centerHz = 100e6) : o(w, h, 1.0f), ring(4096, 120) {
        if (!o.r) return;
        setText(o, true);
        EXPECT_EQ(zsr_attach_ring(o.r, ring.header()), ZSR_OK) << zsr_last_error();
        feedSceneA(ring, 120, 4096, centerHz);
        o.drain(now());
    }
    int64_t now() const { return sceneTs(119) + 100 * kMs; }
    Image frame() { return o.frame(now()); }
    void features(uint32_t f) {
        setDisplay(o.r, [f](zsr_display_settings& d) { d.features = f; });
    }
};

// The expected boxes of the frequency labels: centred on each tick of frequencyTicks (90 DIP spacing, as the spectrum
// grid), 40 px wide, over the frequency axis; only boxes fully inside the target.
struct LabelBox {
    int x0, y0, x1, y1;
    std::string label;
};
std::vector<LabelBox> freqLabelBoxes(const zsr::Layout& lay, int w, double centerHz = 100e6) {
    std::vector<LabelBox> out;
    const double low = centerHz - kSceneSpanHz / 2;
    for (const zsr::Tick& t : zsr::frequencyTicks(low, low + kSceneSpanHz, w, 90.0)) {
        const double x = (t.value - low) / kSceneSpanHz * w;
        if (x - 20 < 0 || x + 20 > w) continue;
        out.push_back({static_cast<int>(x - 20), static_cast<int>(lay.freqAxis.y),
                       static_cast<int>(x + 20), static_cast<int>(lay.freqAxis.bottom()), t.label});
    }
    return out;
}

void expectFreqLabels(const Image& img, const zsr::Layout& lay, const char* when) {
    const auto boxes = freqLabelBoxes(lay, img.w);
    ASSERT_GE(boxes.size(), 2u);
    for (const LabelBox& b : boxes) {
        const int n = brightIn(img, b.x0, b.y0, b.x1, b.y1);
        EXPECT_GT(n, 20) << when << ": label \"" << b.label << "\" box [" << b.x0 << ", " << b.x1 << ") has " << n
                         << " bright pixels";
        // Centred on its tick: the bright pixels' horizontal extent is centred within +-3 px of the tick x.
        int lo = img.w, hi = -1;
        for (int y = b.y0; y < b.y1; ++y)
            for (int x = b.x0; x < b.x1; ++x)
                if (lum(img, x, y) > 0.6) {
                    lo = std::min(lo, x);
                    hi = std::max(hi, x);
                }
        const double tickX = (b.x0 + b.x1) / 2.0;
        EXPECT_NEAR((lo + hi + 1) / 2.0, tickX, 3.0) << when << ": label \"" << b.label << "\" is not centred";
    }
}

}  // namespace

TEST(Text, FamiliesResolved) {
    Offscreen o(kW, kH, 1.0f);
    ASSERT_NE(o.r, nullptr);
    const std::wstring mono = o.impl()->text().monoFamily();
    const std::wstring ui = o.impl()->text().uiFamily();
    EXPECT_TRUE(mono == L"Cascadia Mono" || mono == L"Consolas");
    EXPECT_TRUE(ui == L"Segoe UI Variable Text" || ui == L"Segoe UI");
    std::printf("[text] families: UI \"%ls\", mono \"%ls\"\n", ui.c_str(), mono.c_str());
}

TEST(Text, FrequencyLabelsDrawn) {
    Scene s;
    ASSERT_NE(s.o.r, nullptr);
    const Image on = s.frame();
    const zsr::Layout lay = s.o.layout();
    expectFreqLabels(on, lay, "drawText on");
    setText(s.o, false);
    const Image off = s.frame();
    for (const LabelBox& b : freqLabelBoxes(lay, kW))
        EXPECT_EQ(brightIn(off, b.x0, b.y0, b.x1, b.y1), 0) << "drawText off: label \"" << b.label << "\"";
}

TEST(Text, DbLabelsLeftAlignedInSpectrum) {
    Scene s;
    ASSERT_NE(s.o.r, nullptr);
    const Image on = s.frame();
    setText(s.o, false);
    const Image off = s.frame();
    const zsr::Rect sp = s.o.layout().spectrum;
    // Text pixels in the left 40 px of the spectrum, none in its middle (no other text there without features).
    EXPECT_GT(diffIn(on, off, 0, static_cast<int>(sp.y), 40, static_cast<int>(sp.bottom())), 20);
    EXPECT_EQ(diffIn(on, off, 100, static_cast<int>(sp.y), 600, static_cast<int>(sp.bottom())), 0);
}

// Binding (Task 10 review): text goes on the backbuffer after the composite, so it never feeds the bloom (scene alpha
// = waterfall level). With bloom on, the waterfall is identical with labels on and off; the axis differs.
TEST(Text, LabelsDoNotChangeBloom) {
    Scene s;
    ASSERT_NE(s.o.r, nullptr);
    s.features(ZSR_FEAT_BLOOM);
    const Image on = s.frame();
    setText(s.o, false);
    const Image off = s.frame();
    const zsr::Layout lay = s.o.layout();
    EXPECT_EQ(diffIn(on, off, 0, static_cast<int>(lay.waterfall.y), kW, kH), 0) << "labels changed the bloomed waterfall";
    EXPECT_GT(diffIn(on, off, 0, static_cast<int>(lay.freqAxis.y), kW, static_cast<int>(lay.freqAxis.bottom())), 100);
}

// The fallback path (no post targets) draws text on the backbuffer too, and the frame stays opaque.
TEST(Text, FallbackPathDrawsTextOpaque) {
    Scene s;
    ASSERT_NE(s.o.r, nullptr);
    zsr::gpu::RenderOptions opt = s.o.impl()->options();
    opt.forcePostFallback = true;
    s.o.impl()->setOptions(opt);
    const Image img = s.frame();
    expectFreqLabels(img, s.o.layout(), "fallback");
    int translucent = 0;
    for (size_t i = 3; i < img.bgra.size(); i += 4) translucent += img.bgra[i] != 255 ? 1 : 0;
    EXPECT_EQ(translucent, 0);
}

TEST(Text, TimeLabelsAtTickLines) {
    Scene s;
    ASSERT_NE(s.o.r, nullptr);
    s.features(ZSR_FEAT_TIME_TICKS);
    const Image on = s.frame();
    setText(s.o, false);
    const Image off = s.frame();
    const zsr::Rect wf = s.o.layout().waterfall;
    // 120 rows of 50 ms with 80-DIP spacing: 5 s ticks, so 6 s of rows show at least one crossing.
    EXPECT_GT(diffIn(on, off, 0, static_cast<int>(wf.y), 80, kH), 20) << "no time label at the left edge";
    EXPECT_EQ(diffIn(on, off, 100, static_cast<int>(wf.y), kW, kH), 0) << "time labels away from the left edge";
    // The one crossing (1005.0 s) is row 100, age 19; at p = 1 its tick line is screen row 19 (P8). The label sits
    // just above it: every text pixel is in the 20 rows above the line, and the lowest within 8 rows of it.
    const int tickY = static_cast<int>(wf.y) + 19;
    int top = kH, bottom = -1;
    for (int y = static_cast<int>(wf.y); y < kH; ++y)
        if (diffIn(on, off, 0, y, 80, y + 1) > 0) {
            top = std::min(top, y);
            bottom = std::max(bottom, y);
        }
    EXPECT_LT(bottom, tickY) << "the label overlaps or is below its tick line";
    EXPECT_GE(bottom, tickY - 8) << "the label is not just above its tick line";
    EXPECT_GE(top, tickY - 20);
}

TEST(Text, ChipClampedInsideSpectrum) {
    Scene s;
    ASSERT_NE(s.o.r, nullptr);
    // Passband 0.9 .. 1.1 MHz above the centre; the band ends at +1.024 MHz.
    ASSERT_EQ(zsr_set_vfos_json(s.o.r, R"([{"name":"Radio","offsetHz":1000000,"bandwidthHz":200000,"selected":true}])"),
              ZSR_OK)
        << zsr_last_error();
    ASSERT_EQ(zsr_set_vfo_label(s.o.r, "Radio", "WFM"), ZSR_OK);
    const Image img = s.frame();
    const zsr::Layout lay = s.o.layout();
    const zsr::Rect chip = s.o.impl()->placedRects().vfoChip;
    EXPECT_GT(chip.w, 40.0f);
    EXPECT_GT(chip.h, 8.0f);
    EXPECT_TRUE(inside(chip, lay.spectrum)) << chip.x << "," << chip.y << " " << chip.w << "x" << chip.h;
    EXPECT_GE(chip.right(), kW - 1.0f) << "the chip is clamped against the right edge";
    // The chip's text is drawn in its rect.
    EXPECT_GT(brightIn(img, static_cast<int>(chip.x), static_cast<int>(chip.y), static_cast<int>(chip.right()),
                       static_cast<int>(chip.bottom())),
              20);
}

TEST(Text, BookmarkChipsStaggerIntoTwoRows) {
    Scene s;
    ASSERT_NE(s.o.r, nullptr);
    s.features(ZSR_FEAT_BOOKMARKS);
    ASSERT_EQ(zsr_set_bookmarks_json(s.o.r, R"([{"name":"Alpha","frequency":100100000},
        {"name":"Bravo","frequency":100110000},{"name":"Charlie","frequency":100120000},
        {"name":"Far","frequency":250000000}])"),
              ZSR_OK)
        << zsr_last_error();
    s.frame();
    const zsr::Rect wf = s.o.layout().waterfall;
    const std::vector<zsr::Rect> chips = s.o.impl()->placedRects().bookmarkChips;
    ASSERT_EQ(chips.size(), 4u);  // one per bookmark; hidden ones are empty
    ASSERT_GT(chips[0].w, 0.0f);
    ASSERT_GT(chips[1].w, 0.0f);
    EXPECT_NEAR(chips[0].y, wf.y + 4.0f, 0.5f);
    EXPECT_GT(chips[1].y, chips[0].bottom() - 0.5f) << "the second chip staggers into row 2";
    EXPECT_EQ(chips[2].w, 0.0f) << "a third overlapping chip is hidden";
    EXPECT_EQ(chips[3].w, 0.0f) << "a bookmark outside the view has no chip";
    for (int i = 0; i < 2; ++i) EXPECT_TRUE(inside(chips[i], wf));
}

TEST(Text, ReadoutInWaterfall) {
    Scene s;
    ASSERT_NE(s.o.r, nullptr);
    const zsr::Rect wf = s.o.layout().waterfall;
    ASSERT_EQ(pointer(s.o.r, ZSR_PTR_MOVE, kCarrierX, wf.y + 40.5f), ZSR_OK) << zsr_last_error();
    s.frame();
    s.frame();  // the 1-texel readback lands one frame later
    const zsr_cursor_readout c = readout(s.o.r);
    EXPECT_EQ(c.region, 2);
    EXPECT_NEAR(c.hz, 100.3e6, kSceneSpanHz / kW);
    EXPECT_NEAR(c.db, -45.0f, 3.0f);
    EXPECT_NEAR(c.seconds_ago, 40 * 0.05 + (s.now() - sceneTs(119)) / 1e9, 0.03);
    // Off the carrier, on the noise.
    ASSERT_EQ(pointer(s.o.r, ZSR_PTR_MOVE, 100.5f, wf.y + 40.5f), ZSR_OK);
    s.frame();
    s.frame();
    EXPECT_NEAR(readout(s.o.r).db, -100.0f, 4.0f);
}

TEST(Text, ReadoutInSpectrum) {
    Scene s;
    ASSERT_NE(s.o.r, nullptr);
    const zsr::Rect sp = s.o.layout().spectrum;
    ASSERT_EQ(pointer(s.o.r, ZSR_PTR_MOVE, kCarrierX, sp.y + sp.h / 2), ZSR_OK);
    s.frame();
    s.frame();  // the column readback lands one frame later
    const zsr_cursor_readout c = readout(s.o.r);
    EXPECT_EQ(c.region, 1);
    EXPECT_NEAR(c.hz, 100.3e6, kSceneSpanHz / kW);
    EXPECT_NEAR(c.db, -45.0f, 3.0f);
}

// Fix round 1, I1: while the cursor moves, a new readback is in flight every frame; the last completed value is kept,
// so dB never flickers to NaN once a value exists.
TEST(Text, ReadoutDbStaysFiniteWhileMoving) {
    Scene s;
    ASSERT_NE(s.o.r, nullptr);
    const zsr::Layout lay = s.o.layout();
    for (const float y0 : {lay.waterfall.y + 40.5f, lay.spectrum.y + 30.5f}) {
        bool seen = false;
        for (int i = 0; i < 10; ++i) {
            ASSERT_EQ(pointer(s.o.r, ZSR_PTR_MOVE, 200.5f + i, y0), ZSR_OK);
            s.frame();
            const float db = readout(s.o.r).db;
            if (seen) EXPECT_TRUE(std::isfinite(db)) << "frame " << i << " at y " << y0 << ": dB is " << db;
            seen |= std::isfinite(db);
        }
        EXPECT_TRUE(seen) << "no dB value at y " << y0;
    }
}

// Ruling (fix round 1): the waterfall readout reads the texels the shader combines, at the shader's pyramid level. A
// one-bin carrier in a zoomed-out view (6.4 bins per pixel) is reported at the carrier pixel in peak mode, even when
// the cursor frequency itself falls on a noise bin.
TEST(Text, WaterfallReadoutMatchesPeakPixel) {
    Offscreen o(kW, kH, 1.0f);
    ASSERT_NE(o.r, nullptr);
    setText(o, true);
    FakeRing ring(4096, 120);
    ASSERT_EQ(zsr_attach_ring(o.r, ring.header()), ZSR_OK);
    constexpr uint32_t kBin = 2650;  // pixel 414 covers bins [2649.6, 2656.0)
    std::vector<float> d(4096);
    for (int row = 0; row < 120; ++row) {
        for (uint32_t b = 0; b < 4096; ++b) d[b] = -100.0f;
        d[kBin] = -45.0f;
        ring.write(d, 100e6, kSceneSpanHz, sceneTs(row));
    }
    const int64_t now = sceneTs(119) + 100 * kMs;
    o.drain(now);
    const zsr::Rect wf = o.layout().waterfall;
    // x 414.9: the cursor frequency is bin 2655 (noise); the pixel (414) shows the carrier.
    ASSERT_EQ(pointer(o.r, ZSR_PTR_MOVE, 414.9f, wf.y + 20.5f), ZSR_OK);
    o.frame(now);
    o.frame(now);
    const zsr_cursor_readout c = readout(o.r);
    EXPECT_EQ(c.region, 2);
    EXPECT_NEAR(c.db, -45.0f, 3.0f) << "the readout does not show the drawn (peak) pixel";
    // Average mode: the mean of the shader's texels, well below the carrier and above the noise.
    setDisplay(o.r, [](zsr_display_settings& s) { s.reduction = ZSR_REDUCE_AVERAGE; });
    o.frame(now);
    o.frame(now);
    const float avg = readout(o.r).db;
    EXPECT_GT(avg, -99.0f);
    EXPECT_LT(avg, -60.0f);
}

// Ruling (fix round 1): the spectrum readout reads the drawn column (the averaged spectrum), not the latest raw frame.
TEST(Text, SpectrumReadoutMatchesDrawnLine) {
    Offscreen o(kW, kH, 1.0f);
    ASSERT_NE(o.r, nullptr);
    setText(o, true);
    setDisplay(o.r, [](zsr_display_settings& s) { s.spectrum_averaging = 0.9f; });
    FakeRing ring(4096, 40);
    ASSERT_EQ(zsr_attach_ring(o.r, ring.header()), ZSR_OK);
    constexpr uint32_t kBin = 2650;
    std::vector<float> d(4096);
    // The carrier alternates -40 / -70 dB, the last frame at -40: the averaged line sits near -55.
    for (int row = 0; row < 40; ++row) {
        for (uint32_t b = 0; b < 4096; ++b) d[b] = -100.0f;
        d[kBin] = row % 2 ? -40.0f : -70.0f;
        ring.write(d, 100e6, kSceneSpanHz, sceneTs(row));
    }
    const int64_t now = sceneTs(39) + 100 * kMs;
    o.drain(now);
    const zsr::Rect sp = o.layout().spectrum;
    ASSERT_EQ(pointer(o.r, ZSR_PTR_MOVE, 414.5f, sp.y + 30.5f), ZSR_OK);
    o.frame(now);
    o.frame(now);
    const auto cols = o.impl()->spectrum().debugReadColumns();
    ASSERT_GT(cols.size(), 414u);
    const float drawn = cols[414][0];  // peak reduction: the column max is the line
    const float db = readout(o.r).db;
    std::printf("[readout] drawn line %.2f dB, readout %.2f dB\n", drawn, db);
    EXPECT_LT(drawn, -45.0f) << "averaging is not in effect";
    EXPECT_NEAR(db, drawn, 1.0f);
}

TEST(Text, ReadoutNoneOutside) {
    Scene s;
    ASSERT_NE(s.o.r, nullptr);
    const zsr::Layout lay = s.o.layout();
    EXPECT_EQ(readout(s.o.r).region, 0) << "no pointer yet";
    ASSERT_EQ(pointer(s.o.r, ZSR_PTR_MOVE, 200.0f, lay.waterfall.y + 10), ZSR_OK);
    s.frame();
    EXPECT_EQ(readout(s.o.r).region, 2);
    ASSERT_EQ(pointer(s.o.r, ZSR_PTR_LEAVE, 0.0f, 0.0f), ZSR_OK);
    s.frame();
    EXPECT_EQ(readout(s.o.r).region, 0);
    // The frequency axis is neither region.
    ASSERT_EQ(pointer(s.o.r, ZSR_PTR_MOVE, 200.0f, lay.freqAxis.y + 5), ZSR_OK);
    s.frame();
    EXPECT_EQ(readout(s.o.r).region, 0);
}

TEST(Text, PointerAndReadoutValidated) {
    Scene s;
    ASSERT_NE(s.o.r, nullptr);
    EXPECT_EQ(zsr_pointer(s.o.r, nullptr), ZSR_ERR_INVALID_ARG);
    EXPECT_EQ(zsr_pointer(nullptr, nullptr), ZSR_ERR_INVALID_ARG);
    zsr_pointer_event e{};
    e.struct_size = sizeof e - 1;
    e.kind = ZSR_PTR_MOVE;
    EXPECT_EQ(zsr_pointer(s.o.r, &e), ZSR_ERR_INVALID_ARG);
    e.struct_size = sizeof e;
    e.kind = 0;
    EXPECT_EQ(zsr_pointer(s.o.r, &e), ZSR_ERR_INVALID_ARG) << "unknown kind";
    e.kind = ZSR_PTR_MOVE;
    e.device = 7;
    EXPECT_EQ(zsr_pointer(s.o.r, &e), ZSR_ERR_INVALID_ARG) << "unknown device";
    e.device = ZSR_DEV_MOUSE;
    e.x = NAN;
    EXPECT_EQ(zsr_pointer(s.o.r, &e), ZSR_ERR_INVALID_ARG) << "NaN x";
    e.x = 1;
    e.modifiers = 0x80;
    EXPECT_EQ(zsr_pointer(s.o.r, &e), ZSR_ERR_INVALID_ARG) << "unknown modifiers";
    e.modifiers = ZSR_MOD_SHIFT | ZSR_MOD_CTRL | ZSR_MOD_ALT;
    e.button = 3;
    EXPECT_EQ(zsr_pointer(s.o.r, &e), ZSR_ERR_INVALID_ARG) << "unknown button";
    e.button = 0;
    e.wheel_delta = INFINITY;
    EXPECT_EQ(zsr_pointer(s.o.r, &e), ZSR_ERR_INVALID_ARG) << "infinite wheel delta";
    e.wheel_delta = 0;
    EXPECT_EQ(zsr_pointer(s.o.r, &e), ZSR_OK) << zsr_last_error();
    zsr_cursor_readout c{};
    c.struct_size = sizeof c - 1;
    EXPECT_EQ(zsr_get_cursor_readout(s.o.r, &c), ZSR_ERR_INVALID_ARG);
    EXPECT_EQ(zsr_get_cursor_readout(s.o.r, nullptr), ZSR_ERR_INVALID_ARG);
    // A flood of events is bounded (the queue keeps the newest) and still ends at the last position.
    for (int i = 0; i < 20000; ++i) ASSERT_EQ(pointer(s.o.r, ZSR_PTR_MOVE, 300.0f, 10.0f + (i % 50)), ZSR_OK);
    ASSERT_EQ(pointer(s.o.r, ZSR_PTR_MOVE, 300.0f, s.o.layout().waterfall.y + 5), ZSR_OK);
    s.frame();
    EXPECT_EQ(readout(s.o.r).region, 2);
}

TEST(Text, CrosshairAndReadoutCard) {
    Scene s;
    ASSERT_NE(s.o.r, nullptr);
    s.features(ZSR_FEAT_CROSSHAIR);
    const Image plain = s.frame();
    const zsr::Rect wf = s.o.layout().waterfall;
    const float cx = 200.5f, cy = wf.y + 40.5f;
    ASSERT_EQ(pointer(s.o.r, ZSR_PTR_MOVE, cx, cy), ZSR_OK);
    s.frame();
    const Image img = s.frame();
    // The vertical line runs through the spectrum too; the horizontal one across the waterfall.
    EXPECT_GT(diffIn(img, plain, 200, 5, 201, 100), 80) << "no vertical crosshair line";
    EXPECT_GT(diffIn(img, plain, 20, static_cast<int>(cy), 180, static_cast<int>(cy) + 1), 140) << "no horizontal line";
    // Card 12 DIP right of and below the cursor: text there; nothing up-left of the cursor besides the lines.
    EXPECT_GT(brightIn(img, static_cast<int>(cx) + 12, static_cast<int>(cy) + 12, static_cast<int>(cx) + 160,
                       static_cast<int>(cy) + 80),
              30);
    EXPECT_EQ(brightIn(img, static_cast<int>(cx) - 150, static_cast<int>(wf.y) + 2, static_cast<int>(cx) - 2,
                       static_cast<int>(cy) - 2),
              0);
    // Near the bottom-right corner the card flips to the cursor's upper left.
    const float fx = kW - 10.5f, fy = kH - 10.5f;
    ASSERT_EQ(pointer(s.o.r, ZSR_PTR_MOVE, fx, fy), ZSR_OK);
    const Image flipped = s.frame();
    EXPECT_GT(brightIn(flipped, static_cast<int>(fx) - 170, static_cast<int>(fy) - 90, static_cast<int>(fx) - 12,
                       static_cast<int>(fy) - 12),
              30)
        << "the card did not flip inside the target";
    // Without CROSSHAIR there are no lines and no card, but the readout still works.
    s.features(0);
    const Image noCross = s.frame();
    EXPECT_EQ(diffIn(noCross, plain, 0, static_cast<int>(wf.y), kW, kH), 0);
    EXPECT_EQ(readout(s.o.r).region, 2);
}

TEST(Text, HoverCardOverBand) {
    Scene s;
    ASSERT_NE(s.o.r, nullptr);
    s.features(ZSR_FEAT_BAND_STRIP);
    ASSERT_EQ(zsr_set_band_plan_json(s.o.r, R"({"name":"T","bands":[{"name":"Test band","type":"amateur",
        "start":99800000,"end":100200000,"hint":"Hams use FM here, try NFM 12.5 kHz"}]})"),
              ZSR_OK)
        << zsr_last_error();
    const zsr::Layout lay = s.o.layout();
    ASSERT_GT(lay.bandStrip.h, 0.0f);
    s.frame();
    EXPECT_EQ(s.o.impl()->placedRects().hoverCard.w, 0.0f) << "no card without hover";
    ASSERT_EQ(pointer(s.o.r, ZSR_PTR_MOVE, static_cast<float>(hzToX(0)), lay.bandStrip.y + lay.bandStrip.h / 2), ZSR_OK);
    const Image img = s.frame();
    const zsr::PlacedRects pr = s.o.impl()->placedRects();
    EXPECT_GT(pr.hoverCard.w, 60.0f);
    EXPECT_GT(pr.tuneButton.w, 20.0f);
    EXPECT_TRUE(inside(pr.tuneButton, pr.hoverCard));
    EXPECT_TRUE(inside(pr.hoverCard, zsr::Rect{0, 0, kW, kH}));
    EXPECT_GT(brightIn(img, static_cast<int>(pr.hoverCard.x), static_cast<int>(pr.hoverCard.y),
                       static_cast<int>(pr.hoverCard.right()), static_cast<int>(pr.hoverCard.bottom())),
              40);
}

TEST(Text, ResizeRebindsTarget) {
    Scene s;
    ASSERT_NE(s.o.r, nullptr);
    s.frame();
    ASSERT_EQ(zsr_resize(s.o.r, 800, 500, 1.0f), ZSR_OK);
    ASSERT_EQ(zsr_render_frame(s.o.r, s.now()), ZSR_OK) << zsr_last_error();
    const Image big = s.frame();
    ASSERT_EQ(big.w, 800);
    expectFreqLabels(big, s.o.layout(), "after resize");
    ASSERT_EQ(zsr_resize(s.o.r, kW, kH, 1.0f), ZSR_OK);
    expectFreqLabels(s.frame(), s.o.layout(), "after resizing back");
}

TEST(Text, RecoverRecreatesTextResources) {
    Scene s;
    ASSERT_NE(s.o.r, nullptr);
    expectFreqLabels(s.frame(), s.o.layout(), "before loss");
    s.o.impl()->debugSimulateDeviceLoss();
    EXPECT_EQ(zsr_render_frame(s.o.r, s.now()), ZSR_ERR_DEVICE_LOST);
    ASSERT_EQ(zsr_recover(s.o.r), ZSR_OK) << zsr_last_error();
    // The history is gone after a recover; refill it so the axis has a band to label.
    feedSceneA(s.ring, 120, 4096, 100e6, 120);
    s.o.drain(s.now());
    expectFreqLabels(s.frame(), s.o.layout(), "after zsr_recover");
}

// D2DERR_RECREATE_TARGET from EndDraw takes the device-lost path (one ZSR_REQ_DEVICE_LOST), and zsr_recover restores
// the text.
TEST(Text, RecreateTargetIsDeviceLoss) {
    struct Counts {
        int lost = 0, other = 0;
    } counts;
    zsr_create_desc d = makeDesc(ZSR_TARGET_OFFSCREEN, nullptr, kW, kH, 1.0f);
    d.callback = [](const zsr_request* q, void* user) {
        auto* c = static_cast<Counts*>(user);
        (q->kind == ZSR_REQ_DEVICE_LOST ? c->lost : c->other) += 1;
    };
    d.user = &counts;
    zsr_renderer* r = nullptr;
    ASSERT_EQ(zsr_create(&d, &r), ZSR_OK) << zsr_last_error();
    pixelDisplayDefaults(r);
    FakeRing ring(4096, 240);
    ASSERT_EQ(zsr_attach_ring(r, ring.header()), ZSR_OK);
    feedSceneA(ring, 120, 4096, 100e6);
    const int64_t now = sceneTs(119) + 100 * kMs;
    for (int i = 0; i < 3; ++i) ASSERT_EQ(zsr_render_frame(r, now), ZSR_OK);
    zsr::internalRenderer(r)->debugFailNext(zsr::gpu::Renderer::FailPoint::TextEndDraw, D2DERR_RECREATE_TARGET);
    EXPECT_EQ(zsr_render_frame(r, now), ZSR_ERR_DEVICE_LOST);
    EXPECT_EQ(zsr_render_frame(r, now), ZSR_ERR_DEVICE_LOST);  // still lost; not notified again
    EXPECT_EQ(counts.lost, 1) << "exactly one ZSR_REQ_DEVICE_LOST";
    EXPECT_EQ(counts.other, 0);
    ASSERT_EQ(zsr_recover(r), ZSR_OK) << zsr_last_error();
    feedSceneA(ring, 120, 4096, 100e6, 120);
    for (int i = 0; i < 3; ++i) ASSERT_EQ(zsr_render_frame(r, now), ZSR_OK);
    Image img;
    size_t needed = 0;
    int32_t w = 0, h = 0;
    zsr_read_pixels(r, nullptr, 0, &needed, &w, &h);
    img.bgra.resize(needed);
    ASSERT_EQ(zsr_read_pixels(r, img.bgra.data(), img.bgra.size(), &needed, &w, &h), ZSR_OK);
    img.w = w;
    img.h = h;
    expectFreqLabels(img, zsr::internalRenderer(r)->currentLayout(), "after recreate-target recovery");
    EXPECT_EQ(counts.lost, 1);
    zsr_destroy(r);
}

// ---- Fix round 1, I2: untrusted strings are bounded ------------------------------------------------------------------

// A 127-byte bookmark name gives a chip of at most 160 DIP (ellipsis-trimmed), still drawn.
TEST(Text, LongBookmarkNameChipCapped) {
    Scene s;
    ASSERT_NE(s.o.r, nullptr);
    s.features(ZSR_FEAT_BOOKMARKS);
    const std::string name(127, 'W');
    ASSERT_EQ(zsr_set_bookmarks_json(s.o.r, ("[{\"name\":\"" + name + "\",\"frequency\":100000000}]").c_str()), ZSR_OK)
        << zsr_last_error();
    s.frame();
    const std::vector<zsr::Rect> chips = s.o.impl()->placedRects().bookmarkChips;
    ASSERT_EQ(chips.size(), 1u);
    EXPECT_GT(chips[0].w, 40.0f) << "the chip is not drawn";
    EXPECT_LE(chips[0].w, 160.0f);
}

// A long label makes the VFO chip at most kMaxChipDip (240 DIP since 1d) too.
TEST(Text, LongVfoLabelChipCapped) {
    Scene s;
    ASSERT_NE(s.o.r, nullptr);
    ASSERT_EQ(zsr_set_vfos_json(s.o.r, R"([{"name":"Radio","offsetHz":0,"bandwidthHz":200000,"selected":true}])"),
              ZSR_OK);
    ASSERT_EQ(zsr_set_vfo_label(s.o.r, "Radio", "WWWWWWWWWWWWWWWWWWWWWWWWWWWWWWWW"), ZSR_OK);
    s.frame();
    const zsr::Rect chip = s.o.impl()->placedRects().vfoChip;
    EXPECT_GT(chip.w, 40.0f);
    EXPECT_LE(chip.w, zsr::gpu::kMaxChipDip);
}

namespace {
// The natural (untrimmed) width in DIP of one line of `utf8` in the text layer's mono family at 12 DIP (dpi scale 1).
float naturalMonoWidth(const std::wstring& family, const std::string& utf8) {
    Microsoft::WRL::ComPtr<IDWriteFactory> dw;
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   reinterpret_cast<IUnknown**>(dw.GetAddressOf()))))
        return -1;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmt;
    if (FAILED(dw->CreateTextFormat(family.c_str(), nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                    DWRITE_FONT_STRETCH_NORMAL, 12.0f, L"en-us", &fmt)))
        return -1;
    const int n = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), w.data(), n);
    Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
    if (FAILED(dw->CreateTextLayout(w.c_str(), static_cast<UINT32>(w.size()), fmt.Get(), 10000.0f, 1000.0f, &layout)))
        return -1;
    DWRITE_TEXT_METRICS m{};
    if (FAILED(layout->GetMetrics(&m))) return -1;
    return m.widthIncludingTrailingWhitespace;
}
}  // namespace

// Phase 1d (P13): the usual VFO chips are placed at their full measured text width (no ellipsis), within kMaxChipDip.
TEST(Text, VfoChipNotTruncated) {
    struct Case {
        const char* label;
        double centerHz, bwHz;
    };
    for (const Case& c : {Case{"WFM", 100'000'000, 150'000}, Case{"USB", 145'012'500, 2'800}}) {
        Scene s(kW, kH, c.centerHz);
        ASSERT_NE(s.o.r, nullptr);
        const std::string json = R"([{"name":"Radio","offsetHz":0,"bandwidthHz":)" + std::to_string(c.bwHz) +
                                 R"(,"selected":true}])";
        ASSERT_EQ(zsr_set_vfos_json(s.o.r, json.c_str()), ZSR_OK) << zsr_last_error();
        ASSERT_EQ(zsr_set_vfo_label(s.o.r, "Radio", c.label), ZSR_OK);
        s.frame();
        const std::string text = zsr::formatChip(c.label, c.centerHz, c.bwHz);
        const float natural = naturalMonoWidth(s.o.impl()->text().monoFamily(), text);
        ASSERT_GT(natural, 0.0f) << text;
        const zsr::Rect chip = s.o.impl()->placedRects().vfoChip;
        // The chip is the text plus 8 DIP of padding on each side
        EXPECT_NEAR(chip.w, natural + 16.0f, 1.0f) << "\"" << text << "\" is trimmed";
        EXPECT_LE(chip.w, zsr::gpu::kMaxChipDip) << text;
    }
}

// A 512-byte hint without spaces breaks inside words; the card stays inside the target.
TEST(Text, LongHintCardInsideTarget) {
    Scene s;
    ASSERT_NE(s.o.r, nullptr);
    s.features(ZSR_FEAT_BAND_STRIP);
    const std::string hint(512, 'M');
    const std::string title(127, 'W');
    ASSERT_EQ(zsr_set_band_plan_json(s.o.r, ("{\"bands\":[{\"name\":\"" + title + "\",\"start\":99000000,"
                                             "\"end\":101000000,\"hint\":\"" + hint + "\"}]}")
                                                .c_str()),
              ZSR_OK)
        << zsr_last_error();
    const zsr::Layout lay = s.o.layout();
    ASSERT_EQ(pointer(s.o.r, ZSR_PTR_MOVE, 600.0f, lay.bandStrip.y + lay.bandStrip.h / 2), ZSR_OK);
    s.frame();
    const zsr::PlacedRects pr = s.o.impl()->placedRects();
    EXPECT_GT(pr.hoverCard.w, 60.0f);
    EXPECT_LE(pr.hoverCard.w, 260.0f);
    EXPECT_TRUE(inside(pr.hoverCard, zsr::Rect{0, 0, kW, kH}))
        << pr.hoverCard.x << "," << pr.hoverCard.y << " " << pr.hoverCard.w << "x" << pr.hoverCard.h;
    EXPECT_TRUE(inside(pr.tuneButton, pr.hoverCard));
}

// Control characters are spaces: a name with \n stays one line (the chip is as tall as a normal one).
TEST(Text, ControlCharactersStayOneLine) {
    Scene s;
    ASSERT_NE(s.o.r, nullptr);
    s.features(ZSR_FEAT_BOOKMARKS);
    ASSERT_EQ(zsr_set_bookmarks_json(s.o.r, R"([{"name":"Alpha","frequency":99500000},
        {"name":"Two\nLines\r\tx","frequency":100500000}])"),
              ZSR_OK)
        << zsr_last_error();
    s.frame();
    const std::vector<zsr::Rect> chips = s.o.impl()->placedRects().bookmarkChips;
    ASSERT_EQ(chips.size(), 2u);
    ASSERT_GT(chips[0].h, 0.0f);
    ASSERT_GT(chips[1].h, 0.0f);
    EXPECT_FLOAT_EQ(chips[1].h, chips[0].h);
}

// U+2028, U+2029 and U+0085 are hard breaks to DirectWrite: they become spaces too.
TEST(Text, UnicodeLineSeparatorsStayOneLine) {
    Scene s;
    ASSERT_NE(s.o.r, nullptr);
    s.features(ZSR_FEAT_BOOKMARKS);
    ASSERT_EQ(zsr_set_bookmarks_json(s.o.r, R"([{"name":"Alpha","frequency":99500000},
        {"name":"A\u2028B\u2029C\u0085D","frequency":100500000}])"),
              ZSR_OK)
        << zsr_last_error();
    s.frame();
    const std::vector<zsr::Rect> chips = s.o.impl()->placedRects().bookmarkChips;
    ASSERT_EQ(chips.size(), 2u);
    ASSERT_GT(chips[0].h, 0.0f);
    ASSERT_GT(chips[1].h, 0.0f);
    EXPECT_FLOAT_EQ(chips[1].h, chips[0].h);
}

// ---- Light theme ------------------------------------------------------------------------------------------------------

// dB labels are #1F2937 on the light spectrum; the readout card is light (white at 0.85) over the waterfall.
TEST(Text, LightThemeLabelAndCardColours) {
    Scene s;
    ASSERT_NE(s.o.r, nullptr);
    setDisplay(s.o.r, [](zsr_display_settings& d) {
        d.theme = ZSR_THEME_LIGHT;
        d.features = ZSR_FEAT_CROSSHAIR;
    });
    const zsr::Layout lay = s.o.layout();
    const float cx = 200.5f, cy = lay.waterfall.y + 40.5f;
    ASSERT_EQ(pointer(s.o.r, ZSR_PTR_MOVE, cx, cy), ZSR_OK);
    s.frame();
    const Image img = s.frame();
    // The darkest pixel of the dB labels (left 40 px of the spectrum) is the light-theme text colour.
    int best = 1 << 30, br = 0, bg = 0, bb = 0;
    for (int y = static_cast<int>(lay.spectrum.y); y < static_cast<int>(lay.spectrum.bottom()); ++y)
        for (int x = 0; x < 40; ++x) {
            const uint8_t* p = &img.bgra[(static_cast<size_t>(y) * img.w + x) * 4];
            const int sum = p[0] + p[1] + p[2];
            if (sum < best) {
                best = sum;
                br = p[2];
                bg = p[1];
                bb = p[0];
            }
        }
    EXPECT_NEAR(br, 0x1F, 24);
    EXPECT_NEAR(bg, 0x29, 24);
    EXPECT_NEAR(bb, 0x37, 24);
    // Card padding (no text): white at alpha 0.85 over the dark waterfall -> every channel >= 0.85 * 255.
    const uint8_t* p = &img.bgra[(static_cast<size_t>(cy + 12 + 2) * img.w + static_cast<int>(cx + 12 + 10)) * 4];
    EXPECT_GE(p[0], 210);
    EXPECT_GE(p[1], 210);
    EXPECT_GE(p[2], 210);
}

// Task 12: the band card stays up while the cursor travels from the strip to "Tune here" (anchored where it was), and
// a click on the button sends TUNE for the selected VFO with the band's centre, delivered after the frame.
TEST(Text, HoverCardStaysOnWayToTuneHere) {
    struct Rec {
        std::vector<zsr_request> q;
    } rec;
    zsr_create_desc d = makeDesc(ZSR_TARGET_OFFSCREEN, nullptr, kW, kH);
    d.callback = [](const zsr_request* q, void* u) { static_cast<Rec*>(u)->q.push_back(*q); };
    d.user = &rec;
    zsr_renderer* r = nullptr;
    ASSERT_EQ(zsr_create(&d, &r), ZSR_OK) << zsr_last_error();
    ASSERT_EQ(zsr_set_center_frequency(r, 100e6, 0), ZSR_OK);
    ASSERT_EQ(zsr_set_sample_rate(r, 2.048e6), ZSR_OK);
    ASSERT_EQ(zsr_set_vfos_json(r, R"([{"name":"Radio","offsetHz":0,"bandwidthHz":200000,"selected":true}])"),
              ZSR_OK);
    ASSERT_EQ(zsr_set_band_plan_json(r, R"({"name":"T","bands":[{"name":"Test band","type":"amateur",
        "start":99000000,"end":99600000,"hint":"Hams use FM here"}]})"),
              ZSR_OK);
    setDisplay(r, [](zsr_display_settings& s) { s.features = ZSR_FEAT_BAND_STRIP; });
    zsr::gpu::Renderer* impl = zsr::internalRenderer(r);
    const zsr::Layout lay = impl->currentLayout();
    const float ax = 100.0f, ay = lay.bandStrip.y + lay.bandStrip.h / 2;  // 99.0-99.6 MHz is x 0..187
    int64_t now = 1'000'000'000;
    auto frame = [&] { ASSERT_EQ(zsr_render_frame(r, now += 16'000'000), ZSR_OK) << zsr_last_error(); };
    ASSERT_EQ(pointer(r, ZSR_PTR_MOVE, ax, ay), ZSR_OK);
    frame();
    const zsr::PlacedRects first = impl->placedRects();
    ASSERT_GT(first.hoverCard.w, 60.0f);
    ASSERT_GT(first.tuneButton.w, 20.0f);
    const float bx = first.tuneButton.x + first.tuneButton.w / 2, by = first.tuneButton.y + first.tuneButton.h / 2;
    ASSERT_GT(by, lay.bandStrip.bottom()) << "the button is below the strip: the cursor must leave the strip";
    for (float k : {0.2f, 0.4f, 0.6f, 0.8f, 1.0f}) {
        ASSERT_EQ(pointer(r, ZSR_PTR_MOVE, ax + (bx - ax) * k, ay + (by - ay) * k), ZSR_OK);
        frame();
        const zsr::PlacedRects pr = impl->placedRects();
        EXPECT_GT(pr.hoverCard.w, 60.0f) << "the card disappeared at k = " << k;
        EXPECT_EQ(pr.hoverCard.x, first.hoverCard.x) << "the card moved at k = " << k;
    }
    rec.q.clear();
    ASSERT_EQ(pointer(r, ZSR_PTR_DOWN, bx, by), ZSR_OK);
    ASSERT_EQ(pointer(r, ZSR_PTR_UP, bx, by), ZSR_OK);
    EXPECT_TRUE(rec.q.empty()) << "requests leave only after a frame";
    frame();
    int tunes = 0;
    for (const zsr_request& q : rec.q) {
        if (q.kind != ZSR_REQ_TUNE) continue;
        ++tunes;
        EXPECT_STREQ(q.vfo, "Radio");
        EXPECT_EQ(q.a, 99.3e6);
    }
    EXPECT_EQ(tunes, 1);
    // Leaving the corridor hides the card.
    ASSERT_EQ(pointer(r, ZSR_PTR_MOVE, 600.0f, static_cast<float>(kH) - 10.0f), ZSR_OK);
    frame();
    EXPECT_EQ(impl->placedRects().hoverCard.w, 0.0f);
    zsr_destroy(r);
}

// Fix round 1: the in-plot dB labels sit on a Night backing plate (alpha ~0.75), so the trace, glow and fill under
// them are dimmed. Without the plate, text only ever brightens a pixel (light text on the dark theme).
TEST(Text, DbLabelsOnBackingPlate) {
    Scene s;
    ASSERT_NE(s.o.r, nullptr);
    s.features(ZSR_FEAT_GLOW | ZSR_FEAT_FILL);
    const Image on = s.frame();
    setText(s.o, false);
    const Image off = s.frame();
    const zsr::Rect sp = s.o.layout().spectrum;
    int darker = 0;
    for (int y = static_cast<int>(sp.y); y < static_cast<int>(sp.bottom()); ++y)
        for (int x = 0; x < 40; ++x) darker += lum(on, x, y) + 0.05 < lum(off, x, y) ? 1 : 0;
    EXPECT_GT(darker, 20) << "nothing under the dB labels is dimmed: no backing plate";
    // Nothing but the labels changes in the spectrum.
    EXPECT_EQ(diffIn(on, off, 100, static_cast<int>(sp.y), 600, static_cast<int>(sp.bottom())), 0);
}

// ---- Renderer ABI v2: bookmark label priority and colour -------------------------------------------------------------

namespace {
// True if a pixel on the chip's left edge (its 1 DIP outline, mid-height) leans to the colour: red over blue for an
// amber outline, blue over red for a cyan one.
bool edgeLeans(const Image& img, const zsr::Rect& chip, bool amber) {
    const int y = static_cast<int>(chip.y + chip.h / 2);
    for (int x = static_cast<int>(std::floor(chip.x)); x <= static_cast<int>(std::floor(chip.x)) + 1; ++x) {
        if (x < 0 || x >= img.w) continue;
        const uint8_t* p = &img.bgra[(static_cast<size_t>(y) * img.w + x) * 4];
        const int r = p[2], b = p[0];
        if (amber ? r > b + 40 : b > r + 40) return true;
    }
    return false;
}
}  // namespace

// Three overlapping chips: the priority-9 one takes the first row although it has the highest x, the priority-5 one the
// second, and the priority-0 one hides. Each chip's outline has its bookmark's colour.
TEST(Text, BookmarkChipPriorityWinsRowsAndKeepsColour) {
    Scene s;
    ASSERT_NE(s.o.r, nullptr);
    s.features(ZSR_FEAT_BOOKMARKS);
    ASSERT_EQ(zsr_set_bookmarks_json(s.o.r, R"([{"name":"Alpha","frequency":100100000,"color":"#22D3EE"},
        {"name":"Bravo","frequency":100110000,"priority":5,"color":"#22D3EE"},
        {"name":"Charlie","frequency":100120000,"priority":9,"color":"#F59E0B"}])"),
              ZSR_OK)
        << zsr_last_error();
    const Image img = s.frame();
    const zsr::Rect wf = s.o.layout().waterfall;
    const std::vector<zsr::Rect> chips = s.o.impl()->placedRects().bookmarkChips;
    ASSERT_EQ(chips.size(), 3u);
    ASSERT_GT(chips[2].w, 0.0f) << "the priority-9 chip is hidden";
    ASSERT_GT(chips[1].w, 0.0f) << "the priority-5 chip is hidden";
    EXPECT_EQ(chips[0].w, 0.0f) << "the priority-0 chip should hide";
    EXPECT_NEAR(chips[2].y, wf.y + 4.0f, 0.5f) << "the priority-9 chip takes the first row";
    EXPECT_GT(chips[1].y, chips[2].bottom() - 0.5f) << "the priority-5 chip takes the second row";
    EXPECT_TRUE(edgeLeans(img, chips[2], true)) << "Charlie's outline is not amber";
    EXPECT_TRUE(edgeLeans(img, chips[1], false)) << "Bravo's outline is not cyan";
}

// Renderer ABI v3 (Phase 3c Task 7): resting the pointer on a bookmark chip for 400 ms shows its card below the chip,
// with the name, the hint and "Tune here". A quick pass shows nothing.
TEST(Overlays, ChipHoverCardGolden) {
    Scene s;
    ASSERT_NE(s.o.r, nullptr);
    s.features(ZSR_FEAT_BOOKMARKS);
    ASSERT_EQ(zsr_set_bookmarks_json(s.o.r, R"([{"name":"Station","frequency":100300000,"hint":"Local news and talk, try WFM"}])"),
              ZSR_OK)
        << zsr_last_error();
    s.frame();
    const zsr::Rect chip = s.o.impl()->placedRects().bookmarkChips.at(0);
    ASSERT_GT(chip.w, 0.0f);
    ASSERT_EQ(pointer(s.o.r, ZSR_PTR_MOVE, chip.x + chip.w / 2, chip.y + chip.h / 2), ZSR_OK);
    s.o.frame(s.now() + 100 * kMs);
    EXPECT_EQ(s.o.impl()->placedRects().hoverCard.w, 0.0f) << "not before 400 ms";
    s.o.frame(s.now() + 300 * kMs);
    const Image img = s.o.frame(s.now() + 700 * kMs);
    const zsr::PlacedRects pr = s.o.impl()->placedRects();
    ASSERT_GT(pr.hoverCard.w, 60.0f);
    EXPECT_GE(pr.hoverCard.y, chip.bottom()) << "below the chip";
    EXPECT_NEAR(pr.hoverCard.x, chip.x, 1.0f) << "left-aligned with it";
    EXPECT_TRUE(inside(pr.tuneButton, pr.hoverCard));
    EXPECT_TRUE(inside(pr.hoverCard, zsr::Rect{0, 0, kW, kH}));
    expectMatchesGolden(img, "overlay_chip_card");
}
