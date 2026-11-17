// SPDX-License-Identifier: GPL-3.0-or-later
// View maths: the visible frequency window, its pixel mapping and the zoom/pan rules. Pure C++, no D3D.
#pragma once
#include <cstdint>

namespace zsr {

struct View {
    double offsetHz;  // window centre relative to the centre frequency (as zse_set_view)
    double spanHz;
};

// Engine rule (zse_set_view): non-finite or span <= 0 or span >= band -> {0, band}; otherwise
// span = max(span, minSpan) and the offset is clamped so the window lies inside [-band/2, band/2].
View clampView(View v, double bandSpanHz, double minSpan);
double hzToPx(double offsetHz, const View& v, double widthPx);
double pxToHz(double xPx, const View& v, double widthPx);
double minSpanHz(double bandSpanHz, uint32_t bins);  // max(16 * band / bins, 100); bins == 0 -> 100
double wheelZoomFactor(double wheelDelta);           // pow(0.8, wheelDelta / 120)
// factor < 1 zooms in. The frequency under cursorPx stays under it (until clamped by the band edge).
View zoomAround(const View& v, double cursorPx, double widthPx, double factor, double bandSpanHz, double minSpan);
// +dxPx drags the content right, so the offset decreases.
View panByPx(const View& v, double dxPx, double widthPx, double bandSpanHz, double minSpan);

}  // namespace zsr
