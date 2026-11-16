// SPDX-License-Identifier: GPL-3.0-or-later
// Text layer and crosshair readout (Task 11). Offscreen 640 x 400 with the pixel-test defaults (features 0, auto_levels
// 0) and drawText = true set explicitly (the helper's default is false, R2). Scenes use FakeRing(4096, 120) + feedSceneA
// 120 rows + drain (R1). Fonts and ClearType differ between machines, so text is checked by presence and position
// (bright-pixel coverage in expected rectangles), never by exact glyphs; goldens stay text-free (P18).
#include <gtest/gtest.h>

#include <windows.h>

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
    explicit Scene(int w = kW, int h = kH) : o(w, h, 1.0f), ring(4096, 120) {
        if (!o.r) return;
        setText(o, true);
        EXPECT_EQ(zsr_attach_ring(o.r, ring.header()), ZSR_OK) << zsr_last_error();
        feedSceneA(ring, 120, 4096, 100e6);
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
    EXPECT_NEAR(c.seconds_ago, 40 * 0.05 + (s.now() - sceneTs(119)) / 1e9, 0.1);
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
    const zsr_cursor_readout c = readout(s.o.r);
    EXPECT_EQ(c.region, 1);
    EXPECT_NEAR(c.hz, 100.3e6, kSceneSpanHz / kW);
    EXPECT_NEAR(c.db, -45.0f, 3.0f);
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
    Scene s;
    ASSERT_NE(s.o.r, nullptr);
    s.frame();
    s.o.impl()->debugFailNext(zsr::gpu::Renderer::FailPoint::TextEndDraw, D2DERR_RECREATE_TARGET);
    EXPECT_EQ(zsr_render_frame(s.o.r, s.now()), ZSR_ERR_DEVICE_LOST);
    ASSERT_EQ(zsr_recover(s.o.r), ZSR_OK) << zsr_last_error();
    feedSceneA(s.ring, 120, 4096, 100e6, 120);
    s.o.drain(s.now());
    expectFreqLabels(s.frame(), s.o.layout(), "after recreate-target recovery");
}
