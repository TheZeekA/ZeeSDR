// SPDX-License-Identifier: GPL-3.0-or-later
// VFO passband geometry for the three engine reference points, edge dragging and hit testing. Pure C++.
#pragma once
#include "core/view.h"

namespace zsr {

// Mirrors the engine's VFO list entry: offsetHz is the offset of the reference point
// (reference 0 = lower edge, 1 = centre, 2 = upper edge). bandwidthHz >= 0; maxBw == 0 means unbounded.
struct VfoGeom {
    double offsetHz, bandwidthHz;
    int reference;
    double minBw, maxBw;
    bool bandwidthLocked;
};
struct Passband {
    double lowHz, highHz;  // relative to the centre frequency
};
Passband passbandOf(const VfoGeom&);
double centerOffsetOf(const VfoGeom&);

enum class Edge { Low, High };
struct EdgeDrag {
    double offsetHz, bandwidthHz;
};
// New offset and bandwidth when `edge` is dragged to edgeHz (relative to the centre frequency); follows
// VfoRegistry::setBandwidth. The opposite edge stays fixed for lower/upper references.
EdgeDrag dragEdge(const VfoGeom& start, Edge edge, double edgeHz);

enum class VfoHit { None, Body, LowEdge, HighEdge };
// Edge zones are +-6 DIP; a locked, zero-width or narrower-than-18-DIP VFO has a body zone only
// (extended by 6 DIP on both sides).
VfoHit hitTestVfo(const VfoGeom&, double xPx, const View&, double widthPx, double dpiScale);

}  // namespace zsr
