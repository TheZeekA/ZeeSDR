// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/passband.h"

#include <algorithm>
#include <cmath>

namespace zsr {

namespace {
double clampBw(const VfoGeom& g, double raw) {
    raw = std::max(raw, 0.0);
    if (g.maxBw > 0) return std::clamp(raw, std::min(g.minBw, g.maxBw), g.maxBw);
    return raw;
}
}  // namespace

Passband passbandOf(const VfoGeom& g) {
    const double bw = std::max(g.bandwidthHz, 0.0);
    switch (g.reference) {
        case 0: return {g.offsetHz, g.offsetHz + bw};
        case 2: return {g.offsetHz - bw, g.offsetHz};
        default: return {g.offsetHz - bw / 2, g.offsetHz + bw / 2};
    }
}

double centerOffsetOf(const VfoGeom& g) {
    const Passband p = passbandOf(g);
    return (p.lowHz + p.highHz) / 2;
}

EdgeDrag dragEdge(const VfoGeom& g, Edge edge, double edgeHz) {
    if (!std::isfinite(edgeHz)) return {g.offsetHz, g.bandwidthHz};
    const Passband p = passbandOf(g);
    if (g.reference == 0) {
        if (edge == Edge::High) return {g.offsetHz, clampBw(g, edgeHz - g.offsetHz)};
        const double bw = clampBw(g, p.highHz - edgeHz);
        return {p.highHz - bw, bw};
    }
    if (g.reference == 2) {
        if (edge == Edge::Low) return {g.offsetHz, clampBw(g, g.offsetHz - edgeHz)};
        const double bw = clampBw(g, edgeHz - p.lowHz);
        return {p.lowHz + bw, bw};
    }
    return {g.offsetHz, clampBw(g, 2 * std::fabs(edgeHz - g.offsetHz))};
}

VfoHit hitTestVfo(const VfoGeom& g, double xPx, const View& v, double widthPx, double dpiScale) {
    const double s = dpiScale > 0 ? dpiScale : 1.0;
    const double zone = 6.0 * s;
    const Passband p = passbandOf(g);
    const double xl = hzToPx(p.lowHz, v, widthPx);
    const double xh = hzToPx(p.highHz, v, widthPx);
    const bool edges = !g.bandwidthLocked && g.bandwidthHz > 0 && (xh - xl) >= 18.0 * s;
    if (edges) {
        if (std::fabs(xPx - xl) <= zone) return VfoHit::LowEdge;
        if (std::fabs(xPx - xh) <= zone) return VfoHit::HighEdge;
        return (xPx > xl && xPx < xh) ? VfoHit::Body : VfoHit::None;
    }
    return (xPx >= xl - zone && xPx <= xh + zone) ? VfoHit::Body : VfoHit::None;
}

}  // namespace zsr
