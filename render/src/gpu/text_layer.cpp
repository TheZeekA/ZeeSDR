// SPDX-License-Identifier: GPL-3.0-or-later
#include "gpu/text_layer.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <numeric>

namespace zsr::gpu {

using Microsoft::WRL::ComPtr;

namespace {

constexpr float kFontDip = 12.0f;  // labels, numbers, chips and the readout
constexpr uint32_t kDeep = 0x141B33FFu;
constexpr uint32_t kSignalCyan = 0x22D3EEFFu;
constexpr uint32_t kNight = 0x0B1020FFu;
constexpr uint32_t kCardLight = 0xFFFFFFFFu;  // card fill in the light theme (P21)
constexpr float kCardAlpha = 0.85f;           // card and chip fill alpha (bookmark chips: Deep at 0.85)
constexpr float kDbPlateAlpha = 0.75f;        // the backing plate under the in-plot dB labels
constexpr float kCrosshairAlpha = 0.35f;

std::wstring widen(std::string_view s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

std::wstring resolveFamily(IDWriteFactory* f, const wchar_t* preferred, const wchar_t* fallback) {
    ComPtr<IDWriteFontCollection> sys;
    if (FAILED(f->GetSystemFontCollection(&sys, FALSE)) || !sys) return fallback;
    UINT32 index = 0;
    BOOL exists = FALSE;
    if (SUCCEEDED(sys->FindFamilyName(preferred, &index, &exists)) && exists) return preferred;
    return fallback;
}

bool finite(float v) { return std::isfinite(v); }

}  // namespace

D2D1_COLOR_F d2dColor(uint32_t rrggbbaa, float alphaScale) {
    const float a = static_cast<float>(rrggbbaa & 0xFFu) / 255.0f * alphaScale;
    return D2D1::ColorF(rrggbbaa >> 8, a);  // ColorF(UINT32 rgb, FLOAT a): rgb = 0xRRGGBB
}

// ---- Lifetime -----------------------------------------------------------------------------------------------------

HRESULT TextLayer::init(const DeviceBundle& b) {
    release();
    if (!b.d2d || !b.dwrite) return E_INVALIDARG;
    dwrite_ = b.dwrite;
    HRESULT hr = b.d2d->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &dc_);
    if (SUCCEEDED(hr)) hr = dc_->CreateSolidColorBrush(D2D1::ColorF(D2D1::ColorF::White), &brush_);
    if (FAILED(hr)) {
        release();
        return hr;
    }
    dc_->SetDpi(96.0f, 96.0f);  // 1 DIP of D2D = 1 target pixel; the frame's dpiScale scales every metric
    dc_->SetUnitMode(D2D1_UNIT_MODE_PIXELS);
    dc_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);  // premultiplied target; same on every machine (P3)
    uiFamily_ = resolveFamily(dwrite_.Get(), L"Segoe UI Variable Text", L"Segoe UI");
    monoFamily_ = resolveFamily(dwrite_.Get(), L"Cascadia Mono", L"Consolas");
    return S_OK;
}

void TextLayer::release() {
    unbindTarget();
    lru_.clear();
    index_.clear();
    uiEllipsis_.Reset();
    monoEllipsis_.Reset();
    uiFormat_.Reset();
    monoFormat_.Reset();
    formatScale_ = 0;
    brush_.Reset();
    dc_.Reset();
    dwrite_.Reset();
    placed_ = PlacedRects{};
}

HRESULT TextLayer::bindTarget(ID3D11Texture2D* backbuffer) {
    unbindTarget();
    if (!dc_ || !backbuffer) return E_UNEXPECTED;
    ComPtr<IDXGISurface> surface;
    HRESULT hr = backbuffer->QueryInterface(IID_PPV_ARGS(&surface));
    if (FAILED(hr)) return hr;
    const D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(
        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f, 96.0f);
    hr = dc_->CreateBitmapFromDxgiSurface(surface.Get(), &bp, &target_);
    if (FAILED(hr)) return hr;
    dc_->SetTarget(target_.Get());
    const D2D1_SIZE_U s = target_->GetPixelSize();
    targetW_ = static_cast<float>(s.width);
    targetH_ = static_cast<float>(s.height);
    return S_OK;
}

void TextLayer::unbindTarget() {
    if (dc_) dc_->SetTarget(nullptr);
    target_.Reset();
    targetW_ = targetH_ = 0;
}

// ---- Formats and the layout cache ---------------------------------------------------------------------------------

HRESULT TextLayer::ensureFormats(float dpiScale) {
    if (uiFormat_ && monoFormat_ && formatScale_ == dpiScale) return S_OK;
    // New formats invalidate every cached layout (they were built from the old ones).
    lru_.clear();
    index_.clear();
    uiEllipsis_.Reset();
    monoEllipsis_.Reset();
    uiFormat_.Reset();
    monoFormat_.Reset();
    formatScale_ = 0;
    const float size = kFontDip * dpiScale;
    HRESULT hr = dwrite_->CreateTextFormat(uiFamily_.c_str(), nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                           DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"en-us",
                                           &uiFormat_);
    if (SUCCEEDED(hr))
        hr = dwrite_->CreateTextFormat(monoFamily_.c_str(), nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                       DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"en-us",
                                       &monoFormat_);
    if (FAILED(hr)) {
        uiFormat_.Reset();
        monoFormat_.Reset();
        return hr;
    }
    // Ellipsis signs for trimmed one-line layouts (chips, card lines).
    if (FAILED(dwrite_->CreateEllipsisTrimmingSign(uiFormat_.Get(), &uiEllipsis_))) uiEllipsis_.Reset();
    if (FAILED(dwrite_->CreateEllipsisTrimmingSign(monoFormat_.Get(), &monoEllipsis_))) monoEllipsis_.Reset();
    formatScale_ = dpiScale;
    return S_OK;
}

void TextFrame::reset() {
    layout = Layout{};
    dpiScale = 1.0f;
    theme = 0;
    freqTicks.clear();
    dbTicks.clear();
    viewLowHz = viewSpanHz = 0;
    dbLo = dbHi = 0;
    timeLabels.clear();
    vfoChips.clear();
    bookmarkChips.clear();
    primaryVfoChip = -1;
    bandLabels.clear();
    crosshair = false;
    cx = cy = 0;
    readoutLines.clear();
    hoverCard = false;
    cardTitle.clear();
    cardHint.clear();
    cardX = std::numeric_limits<float>::quiet_NaN();
    cardChip = Rect{};
    // vfoTexts keeps its strings: the renderer assigns into them.
}

IDWriteTextLayout* TextLayer::layoutFor(std::string_view utf8, Font font, Fit fit, float maxWidth) {
    if (utf8.empty() || !uiFormat_) return nullptr;
    const float mw = fit != Fit::Line && maxWidth > 0 && finite(maxWidth) ? std::floor(maxWidth) : 0.0f;
    if (fit != Fit::Line && mw < 1.0f) return nullptr;  // no room at all
    // The cache is keyed on the raw string, built in a reused buffer: a hit costs no allocation and no cleaning. The
    // untrusted host string is cleaned only on a miss (below).
    keyScratch_.clear();
    keyScratch_.push_back(font == Font::Ui ? 'u' : 'm');
    keyScratch_.push_back(static_cast<char>('0' + static_cast<int>(fit)));
    keyScratch_.append(reinterpret_cast<const char*>(&mw), sizeof mw);
    keyScratch_.append(utf8);
    if (auto it = index_.find(keyScratch_); it != index_.end()) {
        lru_.splice(lru_.begin(), lru_, it->second);  // most recently used first
        return it->second->layout.Get();
    }
    std::wstring w = widen(utf8);
    if (w.empty()) return nullptr;
    // Line and paragraph breaks become spaces so a name stays one line: the C0 control characters (\n, \r, \t, ...), NEL
    // (U+0085), LINE SEPARATOR (U+2028) and PARAGRAPH SEPARATOR (U+2029), which DirectWrite treats as hard breaks.
    for (wchar_t& ch : w)
        if (ch < 0x20 || ch == 0x0085 || ch == 0x2028 || ch == 0x2029) ch = L' ';
    ComPtr<IDWriteTextLayout> l;
    IDWriteTextFormat* fmt = font == Font::Ui ? uiFormat_.Get() : monoFormat_.Get();
    if (FAILED(dwrite_->CreateTextLayout(w.c_str(), static_cast<UINT32>(w.size()), fmt, mw > 0 ? mw : 100000.0f,
                                         100000.0f, &l)))
        return nullptr;
    if (fit == Fit::Wrap) {
        l->SetWordWrapping(DWRITE_WORD_WRAPPING_EMERGENCY_BREAK);  // a space-free hint still breaks
    } else {
        l->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        if (fit == Fit::Trim) {
            const DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            l->SetTrimming(&trim, font == Font::Ui ? uiEllipsis_.Get() : monoEllipsis_.Get());
        }
    }
    if (lru_.size() >= kTextLayoutCacheSize) {
        index_.erase(lru_.back().key);
        lru_.pop_back();
    }
    lru_.push_front(Entry{keyScratch_, l});
    index_[keyScratch_] = lru_.begin();
    return l.Get();
}

TextLayer::Size TextLayer::sizeOf(IDWriteTextLayout* l) const {
    DWRITE_TEXT_METRICS m{};
    if (!l || FAILED(l->GetMetrics(&m))) return {0, 0};
    // A trimmed or wrapped layout never reports more than its box.
    return {std::min(m.widthIncludingTrailingWhitespace, l->GetMaxWidth()), m.height};
}

void TextLayer::text(IDWriteTextLayout* l, float x, float y, uint32_t rgba) {
    if (!l) return;
    brush_->SetColor(d2dColor(rgba));
    dc_->DrawTextLayout(D2D1::Point2F(std::round(x), std::round(y)), l, brush_.Get(),
                        D2D1_DRAW_TEXT_OPTIONS_NONE);
}

void TextLayer::card(const Rect& r, float radius, uint32_t fill, float fillAlpha, uint32_t border, float borderW) {
    const D2D1_ROUNDED_RECT rr{D2D1::RectF(r.x, r.y, r.right(), r.bottom()), radius, radius};
    brush_->SetColor(d2dColor(fill, fillAlpha));
    dc_->FillRoundedRectangle(rr, brush_.Get());
    if (borderW > 0) {
        // The stroke is centred on the outline: inset by half its width so it stays inside r.
        const float h = borderW / 2;
        const D2D1_ROUNDED_RECT in{D2D1::RectF(r.x + h, r.y + h, r.right() - h, r.bottom() - h), radius, radius};
        brush_->SetColor(d2dColor(border));
        dc_->DrawRoundedRectangle(in, brush_.Get(), borderW);
    }
}

// ---- Drawing ------------------------------------------------------------------------------------------------------

HRESULT TextLayer::draw(const TextFrame& f) {
    // Reset in place: the vectors keep their capacity, so a steady frame allocates nothing.
    placed_.vfoChip = placed_.hoverCard = placed_.tuneButton = Rect{};
    placed_.bookmarkChips.assign(f.bookmarkChips.size(), Rect{});
    placed_.vfoChips.assign(f.vfoChips.size(), Rect{});  // ABI v3: index-aligned with the VFO list
    if (!ready()) return S_OK;
    const float s = f.dpiScale > 0 && finite(f.dpiScale) ? f.dpiScale : 1.0f;
    if (FAILED(ensureFormats(s))) return S_OK;  // nothing drawn this frame; not a device problem
    const bool light = f.theme == 1;
    dc_->BeginDraw();
    dc_->SetTransform(D2D1::Matrix3x2F::Identity());
    // The axis and the time labels sit on Night in both themes (the waterfall is data, P21), so they use dark text.
    drawAxes(dc_.Get(), f.layout.freqAxis, f.freqTicks, f.viewLowHz, f.viewSpanHz, f.layout.waterfall, f.timeLabels,
             0, s);
    drawDbLabels(f, light ? kTextLight : kTextDark);
    drawBandLabels(f);
    drawBookmarkChips(f);
    drawVfoChips(f);
    if (f.crosshair) drawCrosshair(f);
    if (f.hoverCard) drawHoverCard(f);
    return dc_->EndDraw();
}

void TextLayer::drawAxes(ID2D1DeviceContext* dc, const Rect& freqAxis, const std::vector<Tick>& freqTicks,
                         double lowHz, double spanHz, const Rect& timeColumn,
                         const std::vector<std::pair<float, std::string>>& timeLabels, int theme, float dpiScale) {
    if (!dc || dc != dc_.Get()) return;  // layouts and the brush belong to this layer's context
    const float s = dpiScale > 0 && finite(dpiScale) ? dpiScale : 1.0f;
    if (FAILED(ensureFormats(s))) return;
    const uint32_t colour = theme == 1 ? kTextLight : kTextDark;
    // Frequency labels, centred on their ticks.
    if (spanHz > 0 && std::isfinite(lowHz) && freqAxis.w >= 1 && freqAxis.h >= 1) {
        float lastRight = -1e30f;
        const float gap = 6.0f * s;
        for (const Tick& t : freqTicks) {
            IDWriteTextLayout* l = layoutFor(t.label, Font::Mono);
            const Size sz = sizeOf(l);
            if (!l || sz.w <= 0) continue;
            const double x = freqAxis.x + (t.value - lowHz) / spanHz * freqAxis.w;
            const float left = static_cast<float>(x) - sz.w / 2;
            if (!(left >= freqAxis.x) || left + sz.w > freqAxis.right() || left < lastRight + gap) continue;
            text(l, left, freqAxis.y + (freqAxis.h - sz.h) / 2, colour);
            lastRight = left + sz.w;
        }
    }
    // Time labels at the left edge of their tick lines.
    if (timeColumn.w >= 1 && timeColumn.h >= 1) {
        for (const auto& [y, label] : timeLabels) {
            IDWriteTextLayout* l = layoutFor(label, Font::Mono);
            const Size sz = sizeOf(l);
            if (!l || !finite(y) || sz.w > timeColumn.w + 2.0f * s) continue;  // 2 DIP of slack: edge bearing
            float top = y - 1.0f * s - sz.h;  // above the line
            if (top < timeColumn.y) top = y + 2.0f * s;  // no room above: below it
            if (top < timeColumn.y || top + sz.h > timeColumn.bottom()) continue;
            // 4 DIP in from the left edge; a column too narrow for that (the snapshot's 56 DIP margin) centres it.
            const float pad = timeColumn.w - sz.w >= 4.0f * s ? 4.0f * s : (timeColumn.w - sz.w) / 2;  // may be slightly negative
            text(l, timeColumn.x + pad, top, colour);
        }
    }
}

void TextLayer::drawLabel(ID2D1DeviceContext* dc, const std::string& utf8, float x, float y, float maxWidth,
                          float dpiScale) {
    if (!dc || dc != dc_.Get()) return;
    const float s = dpiScale > 0 && finite(dpiScale) ? dpiScale : 1.0f;
    if (FAILED(ensureFormats(s))) return;
    IDWriteTextLayout* l = layoutFor(utf8, Font::Mono, Fit::Trim, maxWidth);
    text(l, x, y, kTextDark);
}

void TextLayer::drawDbLabels(const TextFrame& f, uint32_t colour) {
    const bool light = f.theme == 1;
    const Rect& sp = f.layout.spectrum;
    const double range = f.dbHi - f.dbLo;
    if (sp.w < 1 || sp.h < 1 || !(range > 0)) return;
    const float s = formatScale_;
    for (const Tick& t : f.dbTicks) {
        IDWriteTextLayout* l = layoutFor(t.label, Font::Mono);
        const Size sz = sizeOf(l);
        if (!l) continue;
        const float y = static_cast<float>(sp.y + (f.dbHi - t.value) / range * sp.h);
        const float top = y - sz.h / 2;
        if (top < sp.y || top + sz.h > sp.bottom() || sz.w + 4 * s > sp.w) continue;
        // A backing plate keeps the label readable over the trace, glow and fill: Night in the dark theme, white in
        // the light one (whose text is dark, P21).
        const Rect plate{sp.x + 2.0f * s, top, sz.w + 4.0f * s, sz.h};
        card(plate, 2.0f * s, light ? kCardLight : kNight, kDbPlateAlpha, 0, 0);
        text(l, sp.x + 4.0f * s, top, colour);
    }
}

void TextLayer::drawBandLabels(const TextFrame& f) {
    const float pad = 4.0f * formatScale_;
    for (const auto& [r, name] : f.bandLabels) {
        if (!(r.w > 2 * pad) || !(r.h >= 1)) continue;
        IDWriteTextLayout* l = layoutFor(name, Font::Ui);
        const Size sz = sizeOf(l);
        if (!l || sz.w + 2 * pad > r.w || sz.h > r.h + 2.0f * formatScale_) continue;  // only names that fit
        text(l, r.x + (r.w - sz.w) / 2, r.y + (r.h - sz.h) / 2, kTextDark);  // the strip is on Night (P21)
    }
}

void TextLayer::drawVfoChips(const TextFrame& f) {
    const Rect& sp = f.layout.spectrum;
    const float s = formatScale_;
    const bool light = f.theme == 1;
    for (size_t i = 0; i < f.vfoChips.size(); ++i) {
        const TextFrame::Chip& c = f.vfoChips[i];
        if (!finite(c.x)) continue;
        // At most kMaxChipDip (and the spectrum width): longer text is ellipsis-trimmed.
        const float maxText = std::min(kMaxChipDip * s, sp.w) - 16.0f * s;
        IDWriteTextLayout* l = layoutFor(c.text, Font::Mono, Fit::Trim, maxText);
        const Size sz = sizeOf(l);
        if (!l) continue;
        const float w = sz.w + 16.0f * s, h = sz.h + 6.0f * s;
        if (w > sp.w || h + 4.0f * s > sp.h) continue;  // no room in the spectrum
        // Centred on the passband, clamped inside the spectrum rect.
        const float x = std::clamp(c.x - w / 2, sp.x, sp.right() - w);
        const Rect r{x, sp.y + 4.0f * s, w, h};
        card(r, 6.0f * s, light ? kCardLight : kDeep, kCardAlpha, c.accent, 1.0f * s);
        text(l, r.x + 8.0f * s, r.y + 3.0f * s, light ? kTextLight : kTextDark);
        if (static_cast<int>(i) == f.primaryVfoChip) placed_.vfoChip = r;
        placed_.vfoChips[i] = r;
    }
}

void TextLayer::drawBookmarkChips(const TextFrame& f) {
    const Rect& wf = f.layout.waterfall;
    const float s = formatScale_;
    if (wf.w < 1 || wf.h < 1) return;
    // In-view chips by priority (highest first), then by x; each takes the first of 2 rows where it overlaps no chip
    // placed before it; the rest hide (placeChips, renderer ABI v2). Two passes: measure every in-view chip, then lay
    // out again only the placed ones to draw them (the layout cache is an LRU, so its pointers are not kept).
    const float maxText = std::min(kMaxBookmarkChipDip * s, wf.w) - 12.0f * s;  // at most 160 DIP, trimmed
    const float gap = 2.0f * s;
    std::vector<size_t>& inView = chipInView_;
    std::vector<ChipBox>& boxes = chipBoxes_;
    std::vector<float>& heights = chipHeights_;
    inView.clear();
    boxes.clear();
    heights.clear();
    for (size_t i = 0; i < f.bookmarkChips.size(); ++i) {
        const TextFrame::Chip& c = f.bookmarkChips[i];
        if (c.text.empty() || !finite(c.x) || c.x < wf.x || c.x > wf.right()) continue;
        IDWriteTextLayout* l = layoutFor(c.text, Font::Ui, Fit::Trim, maxText);
        if (!l) continue;
        const Size sz = sizeOf(l);
        inView.push_back(i);
        boxes.push_back({c.x, sz.w + 12.0f * s, c.priority});
        heights.push_back(sz.h + 4.0f * s);
    }
    // Two rows when both fit in the waterfall below its 4 DIP top margin, else one, else none (review M8), so a chip is
    // never given a row that is then cut off. Each placed chip still checks its own bottom below.
    const float rowH = heights.empty() ? 0.0f : *std::max_element(heights.begin(), heights.end());
    const float room = wf.h - 4.0f * s;
    const int rows = room >= 2 * rowH + gap ? 2 : (room >= rowH ? 1 : 0);
    std::vector<ChipSlot>& slots = chipSlots_;
    placeChips(boxes, wf.x, wf.right(), gap, rows, chipScratch_, slots);
    for (size_t k = 0; k < inView.size(); ++k) {
        if (slots[k].row < 0) continue;
        const TextFrame::Chip& c = f.bookmarkChips[inView[k]];
        const float h = heights[k];
        const Rect r{slots[k].x, wf.y + 4.0f * s + static_cast<float>(slots[k].row) * (h + gap), boxes[k].width, h};
        if (r.bottom() > wf.bottom()) continue;
        IDWriteTextLayout* l = layoutFor(c.text, Font::Ui, Fit::Trim, maxText);
        if (!l) continue;
        card(r, 6.0f * s, kDeep, kCardAlpha, c.accent, 1.0f * s);
        text(l, r.x + 6.0f * s, r.y + 2.0f * s, kTextDark);
        placed_.bookmarkChips[inView[k]] = r;
    }
}

void TextLayer::drawCrosshair(const TextFrame& f) {
    const float s = formatScale_;
    if (!finite(f.cx) || !finite(f.cy)) return;
    // 1 px lines on pixel centres, white at alpha 0.35.
    const float x = std::floor(f.cx) + 0.5f, y = std::floor(f.cy) + 0.5f;
    dc_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_ALIASED);
    brush_->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, kCrosshairAlpha));
    dc_->DrawLine(D2D1::Point2F(x, 0), D2D1::Point2F(x, targetH_), brush_.Get(), 1.0f);
    dc_->DrawLine(D2D1::Point2F(0, y), D2D1::Point2F(targetW_, y), brush_.Get(), 1.0f);
    dc_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    // The readout card: 12 DIP right of and below the cursor, flipped to stay inside the target.
    const float padX = 8.0f * s, padY = 5.0f * s, off = 12.0f * s;
    const float maxCard = std::min(kMaxCardDip * s, targetW_);  // at most 260 DIP, lines trimmed
    std::vector<IDWriteTextLayout*>& ls = readoutLayouts_;
    ls.clear();
    float w = 0, h = 0;
    for (const std::string& line : f.readoutLines) {
        IDWriteTextLayout* l = layoutFor(line, Font::Mono, Fit::Trim, maxCard - 2 * padX);
        if (!l) continue;
        const Size sz = sizeOf(l);
        ls.push_back(l);
        w = std::max(w, sz.w);
        h += sz.h;
    }
    if (ls.empty()) return;
    w += 2 * padX;
    h += 2 * padY;
    float cx = f.cx + off, cy = f.cy + off;
    if (cx + w > targetW_) cx = f.cx - off - w;
    if (cy + h > targetH_) cy = f.cy - off - h;
    cx = std::max(cx, 0.0f);
    cy = std::max(cy, 0.0f);
    const bool light = f.theme == 1;
    card(Rect{cx, cy, w, h}, 6.0f * s, light ? kCardLight : kDeep, kCardAlpha, light ? kTextLight : kSignalCyan,
         0.0f);
    float ty = cy + padY;
    for (IDWriteTextLayout* l : ls) {
        text(l, cx + padX, ty, light ? kTextLight : kTextDark);
        ty += sizeOf(l).h;
    }
}

void TextLayer::drawHoverCard(const TextFrame& f) {
    const float s = formatScale_;
    const float ax = finite(f.cardX) ? f.cardX : f.cx;  // the anchor (Task 12: fixed on the way to the button)
    if (f.cardTitle.empty() || !finite(ax)) return;
    const float pad = 8.0f * s, gap = 4.0f * s;
    // At most 260 DIP wide (and the target): the title is trimmed, the hint wraps with emergency breaks.
    const float maxCard = std::min(kMaxCardDip * s, targetW_);
    const float inner = maxCard - 2 * pad;
    IDWriteTextLayout* title = layoutFor(f.cardTitle, Font::Ui, Fit::Trim, inner);
    IDWriteTextLayout* hint = f.cardHint.empty() ? nullptr : layoutFor(f.cardHint, Font::Ui, Fit::Wrap, inner);
    IDWriteTextLayout* tune = layoutFor("Tune here", Font::Ui, Fit::Trim, inner - 16.0f * s);
    if (!title || !tune) return;
    const Size ts = sizeOf(title), hs = sizeOf(hint), bs = sizeOf(tune);
    const float btnW = bs.w + 16.0f * s, btnH = bs.h + 6.0f * s;
    const float w = std::min(std::max({ts.w, hs.w, btnW}) + 2 * pad, maxCard);
    const float fixedH = pad + ts.h + gap * 2 + btnH + pad;
    if (fixedH > targetH_) return;  // no room for even the title and the button
    // The hint shows as many lines as the target height allows (clipped).
    const float hintH = hint ? std::min(hs.h, std::max(0.0f, targetH_ - fixedH - gap)) : 0.0f;
    const float h = fixedH + (hintH > 0 ? gap + hintH : 0.0f);
    // Below the band strip, 12 DIP right of the cursor; flipped / clamped to stay inside the target.
    const Rect& strip = f.layout.bandStrip;
    float x = ax + 12.0f * s, y = strip.bottom() + 4.0f * s;
    if (x + w > targetW_) x = ax - 12.0f * s - w;
    if (y + h > targetH_) y = strip.y - 4.0f * s - h;
    if (f.cardChip.w > 0 && f.cardChip.h > 0) {
        // ABI v3: a bookmark chip's card sits below the chip, left-aligned with it; above it when there is no room
        x = f.cardChip.x;
        y = f.cardChip.bottom() + 4.0f * s;
        if (y + h > targetH_) y = f.cardChip.y - 4.0f * s - h;
    }
    x = std::clamp(x, 0.0f, std::max(0.0f, targetW_ - w));
    y = std::clamp(y, 0.0f, std::max(0.0f, targetH_ - h));
    const bool light = f.theme == 1;
    const uint32_t fg = light ? kTextLight : kTextDark;
    const Rect r{x, y, w, h};
    card(r, 6.0f * s, light ? kCardLight : kDeep, 0.95f, kSignalCyan, 1.0f * s);
    float ty = y + pad;
    text(title, x + pad, ty, fg);
    ty += ts.h;
    if (hintH > 0) {
        ty += gap;
        dc_->PushAxisAlignedClip(D2D1::RectF(x + pad, ty, x + w - pad, ty + hintH), D2D1_ANTIALIAS_MODE_ALIASED);
        text(hint, x + pad, ty, fg);
        dc_->PopAxisAlignedClip();
        ty += hintH;
    }
    ty += gap * 2;
    const Rect btn{x + pad, ty, btnW, btnH};
    card(btn, 4.0f * s, kSignalCyan, 1.0f, kSignalCyan, 0.0f);
    text(tune, btn.x + 8.0f * s, btn.y + 3.0f * s, kNight);
    placed_.hoverCard = r;
    placed_.tuneButton = btn;
}

}  // namespace zsr::gpu
