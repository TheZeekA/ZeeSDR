// SPDX-License-Identifier: GPL-3.0-or-later
// The text layer (Task 11): DirectWrite text and Direct2D cards drawn on the BACKBUFFER after the composite, through a
// D2D bitmap on the backbuffer's DXGI surface (P3). Never into the RGBA16F scene: the scene's alpha is the waterfall
// level that keys the bloom, so text there would bloom. The fallback path (no post targets) draws it on the backbuffer
// too.
//
// Coordinates are target (physical) pixels: the D2D context runs at 96 DPI and every DIP metric is multiplied by the
// frame's dpiScale. Colours are 0xRRGGBBAA, converted explicitly for D2D1::ColorF (0xRRGGBB + alpha).
//
// Lifetime: init() on a device (createGpu), bindTarget() after every target (re)creation and resize, unbindTarget()
// before a resize (ResizeBuffers needs every reference to the buffers released), release() with the device.
#pragma once
#include <windows.h>

#include <d2d1_1.h>
#include <d3d11.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <cstdint>
#include <limits>
#include <list>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "core/format.h"
#include "core/layout.h"
#include "gpu/device.h"

namespace zsr::gpu {

// Text colours: #E5E7EB on dark backgrounds, #1F2937 on light ones (P21).
constexpr uint32_t kTextDark = 0xE5E7EBFFu;
constexpr uint32_t kTextLight = 0x1F2937FFu;
constexpr size_t kTextLayoutCacheSize = 512;  // LRU of IDWriteTextLayouts keyed by (text, font, maxWidth)
// Untrusted host strings are bounded (all clamped to the target): VFO chips at most 240 DIP wide (1d: so
// "WFM · 100.000 MHz · 150 kHz" and "USB · 145.012 500 MHz · 2.8 kHz" are never cut), bookmark chips 160 DIP, cards
// 260 DIP.
constexpr float kMaxChipDip = 240.0f;
constexpr float kMaxBookmarkChipDip = 160.0f;
constexpr float kMaxCardDip = 260.0f;

// D2D1::ColorF from 0xRRGGBBAA (D2D1::ColorF takes 0xRRGGBB and a separate alpha).
D2D1_COLOR_F d2dColor(uint32_t rrggbbaa, float alphaScale = 1.0f);

struct TextFrame {
    Layout layout{};
    float dpiScale = 1.0f;
    int theme = 0;  // ZSR_THEME_*: the spectrum's text and the cards follow it; the axis and waterfall stay dark (P21)
    std::vector<Tick> freqTicks, dbTicks;
    // Frequency-tick placement: absolute Hz at layout.freqAxis.x and the span over its width.
    double viewLowHz = 0, viewSpanHz = 0;
    // dB-tick placement: the spectrum's vertical range (P22), dbHi at the top of layout.spectrum.
    double dbLo = 0, dbHi = 0;
    std::vector<std::pair<float, std::string>> timeLabels;  // target y of the tick line, local HH:MM:SS
    struct Chip {
        float x;  // target x the chip is centred on (VFO: the passband centre; bookmark: its frequency)
        std::string_view text;  // not owned: the host snapshot (bookmarks) or vfoTexts, alive for the frame
        uint32_t accent;  // border colour, 0xRRGGBBAA
        int priority = 0;  // bookmark chips (ABI v2): placed highest first, then by x (placeChips)
    };
    std::vector<std::string> vfoTexts;  // backing store of the VFO chip texts (filled before the chips are built)
    // VFO chips sit at the top of the spectrum; bookmark chips in up to 2 rows at the top of the waterfall. An empty
    // text (or a non-finite x) is not drawn but keeps its index in placed().bookmarkChips.
    std::vector<Chip> vfoChips, bookmarkChips;
    int primaryVfoChip = -1;  // the vfoChips index whose rect is placed().vfoChip (the selected VFO, else the first)
    std::vector<std::pair<Rect, std::string_view>> bandLabels;  // visible band-strip segments (names are not owned)
    bool crosshair = false;
    float cx = 0, cy = 0;  // the cursor (crosshair, readout card and hover card position)
    std::vector<std::string> readoutLines;
    bool hoverCard = false;
    std::string cardTitle, cardHint;
    float cardX = std::numeric_limits<float>::quiet_NaN();  // the x the card is anchored to (Task 12); NaN = cx
    Rect cardChip{};  // ABI v3: a bookmark chip's card is placed below (or above) this chip; empty = the band strip
    // Back to a default frame keeping every vector's capacity (and the strings' buffers), so a frame built into a
    // reused TextFrame allocates nothing in steady state.
    void reset();
};

class TextLayer {
public:
    TextLayer() = default;
    TextLayer(const TextLayer&) = delete;
    TextLayer& operator=(const TextLayer&) = delete;

    // Creates the D2D device context on the bundle's D2D device and resolves the families: "Segoe UI Variable Text",
    // else "Segoe UI"; "Cascadia Mono", else "Consolas".
    HRESULT init(const DeviceBundle&);
    void release();
    // A D2D bitmap target on the backbuffer's DXGI surface (B8G8R8A8, premultiplied); rebound after every resize.
    HRESULT bindTarget(ID3D11Texture2D* backbuffer);
    void unbindTarget();
    bool ready() const { return dc_ && target_; }

    // BeginDraw ... EndDraw of one frame. Returns EndDraw's result: D2DERR_RECREATE_TARGET or a device-loss HRESULT
    // sends the renderer down its device-lost path (P13). Fills placed().
    HRESULT draw(const TextFrame&);
    // The one implementation of the frequency-axis and time labels; draw() uses it and Task 13's snapshot reuses it
    // (R38). Frequency labels are centred on their ticks (tick x = freqAxis.x + (value - lowHz) / spanHz * freqAxis.w),
    // skipped where they would overlap the previous label or leave freqAxis. Time labels sit at the left edge of
    // timeColumn (x + 4 DIP), just above their tick line (below it when there is no room above). Must be called
    // between BeginDraw and EndDraw on `dc`.
    void drawAxes(ID2D1DeviceContext* dc, const Rect& freqAxis, const std::vector<Tick>& freqTicks, double lowHz,
                  double spanHz, const Rect& timeColumn, const std::vector<std::pair<float, std::string>>& timeLabels,
                  int theme, float dpiScale);

    // One line of Cascadia Mono text (dark-background colour) at (x, y), ellipsis-trimmed at maxWidth. For the
    // snapshot's header; same between-BeginDraw/EndDraw rule as drawAxes.
    void drawLabel(ID2D1DeviceContext* dc, const std::string& utf8, float x, float y, float maxWidth,
                   float dpiScale);

    std::wstring monoFamily() const { return monoFamily_; }
    std::wstring uiFamily() const { return uiFamily_; }
    // The rects of the last draw() (hit testing in Task 12). bookmarkChips has one entry per TextFrame::bookmarkChips
    // entry; a hidden chip (outside the view, or past the second row) is an empty rect.
    const PlacedRects& placed() const { return placed_; }
    size_t cachedLayouts() const { return lru_.size(); }
    ID2D1DeviceContext* context() const { return dc_.Get(); }

private:
    enum class Font : uint8_t { Ui, Mono };
    struct Entry {
        std::string key;
        Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
    };
    struct Size {
        float w, h;
    };

    HRESULT ensureFormats(float dpiScale);
    // How a layout fits its width: one unbounded line; one line ellipsis-trimmed (character granularity) at maxWidth;
    // or wrapped at maxWidth with emergency breaks inside words that don't fit.
    enum class Fit : uint8_t { Line, Trim, Wrap };
    // The cached layout of utf8 in `font`, keyed on the raw string. On a miss the C0 control characters, U+0085, U+2028
    // and U+2029 become spaces (untrusted host strings: a break must not add a line). nullptr on failure.
    IDWriteTextLayout* layoutFor(std::string_view utf8, Font font, Fit fit = Fit::Line, float maxWidth = 0);
    Size sizeOf(IDWriteTextLayout* l) const;
    void text(IDWriteTextLayout* l, float x, float y, uint32_t rgba);
    void card(const Rect& r, float radius, uint32_t fill, float fillAlpha, uint32_t border, float borderW);
    void drawDbLabels(const TextFrame& f, uint32_t colour);
    void drawBandLabels(const TextFrame& f);
    void drawVfoChips(const TextFrame& f);
    void drawBookmarkChips(const TextFrame& f);
    void drawCrosshair(const TextFrame& f);
    void drawHoverCard(const TextFrame& f);

    Microsoft::WRL::ComPtr<IDWriteFactory> dwrite_;
    Microsoft::WRL::ComPtr<ID2D1DeviceContext> dc_;
    Microsoft::WRL::ComPtr<ID2D1Bitmap1> target_;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> uiFormat_, monoFormat_;
    Microsoft::WRL::ComPtr<IDWriteInlineObject> uiEllipsis_, monoEllipsis_;  // trimming signs of the two formats
    float formatScale_ = 0;  // the dpiScale the formats (and cached layouts) were made for
    std::wstring uiFamily_, monoFamily_;
    float targetW_ = 0, targetH_ = 0;
    std::list<Entry> lru_;  // most recently used first
    std::unordered_map<std::string, std::list<Entry>::iterator> index_;
    std::string keyScratch_;  // layoutFor's lookup key, reused so a cache hit allocates nothing
    PlacedRects placed_;
    // drawBookmarkChips' and drawCrosshair's working storage, kept so a steady frame allocates nothing.
    std::vector<size_t> chipInView_;
    std::vector<ChipBox> chipBoxes_;
    std::vector<float> chipHeights_;
    std::vector<ChipSlot> chipSlots_;
    ChipPlacerScratch chipScratch_;
    std::vector<IDWriteTextLayout*> readoutLayouts_;
};

}  // namespace zsr::gpu
