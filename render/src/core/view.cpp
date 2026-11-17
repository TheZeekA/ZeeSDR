// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/view.h"

#include <algorithm>
#include <cmath>

namespace zsr {

View clampView(View v, double band, double minSpan) {
    if (!std::isfinite(v.offsetHz) || !std::isfinite(v.spanHz) || !std::isfinite(band) || band <= 0.0 ||
        v.spanHz <= 0.0 || v.spanHz >= band) {
        return {0.0, band};
    }
    const double span = std::max(v.spanHz, minSpan);
    if (span >= band) { return {0.0, band}; }
    const double limit = (band - span) / 2.0;
    return {std::clamp(v.offsetHz, -limit, limit), span};
}

double hzToPx(double offsetHz, const View& v, double widthPx) {
    return (offsetHz - (v.offsetHz - v.spanHz / 2.0)) / v.spanHz * widthPx;
}

double pxToHz(double xPx, const View& v, double widthPx) {
    return (v.offsetHz - v.spanHz / 2.0) + xPx / widthPx * v.spanHz;
}

double minSpanHz(double band, uint32_t bins) {
    if (bins == 0) { return 100.0; }
    return std::max(16.0 * band / static_cast<double>(bins), 100.0);
}

double wheelZoomFactor(double wheelDelta) { return std::pow(0.8, wheelDelta / 120.0); }

View zoomAround(const View& v, double cursorPx, double widthPx, double factor, double band, double minSpan) {
    if (!(widthPx > 0.0) || !std::isfinite(factor) || factor <= 0.0) { return clampView(v, band, minSpan); }
    const double frac = std::clamp(cursorPx / widthPx, 0.0, 1.0);
    const double anchorHz = pxToHz(frac * widthPx, v, widthPx);
    const View sized = clampView({0.0, v.spanHz * factor}, band, minSpan);  // resolves the new span first
    return clampView({anchorHz - (frac - 0.5) * sized.spanHz, sized.spanHz}, band, minSpan);
}

View panByPx(const View& v, double dxPx, double widthPx, double band, double minSpan) {
    if (!(widthPx > 0.0)) { return clampView(v, band, minSpan); }
    return clampView({v.offsetHz - dxPx / widthPx * v.spanHz, v.spanHz}, band, minSpan);
}

}  // namespace zsr
