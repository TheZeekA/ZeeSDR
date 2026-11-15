// SPDX-License-Identifier: GPL-3.0-or-later
// Port of SDR++ core/src/gui/tuner.cpp (normalTuning, centerTuning) and ImGui::WaterFall::setViewOffset's clamp
// (core/src/gui/widgets/waterfall.cpp) at the pinned commit. Comments name the upstream branches. See tuner.h for the
// one deliberate change (fitting on the passband, every result a general offset).
#include <zeesdr/tuning/tuner.h>

#include <algorithm>
#include <cmath>

namespace zeesdr::tuning {

namespace {

// gui::waterfall.getViewBandwidth(): the zoom window, or the full band when none is set.
double viewSpanOf(const Geometry& g) { return (g.viewSpanHz > 0 && g.viewSpanHz < g.spanHz) ? g.viewSpanHz : g.spanHz; }

// newCenterOffset is a passband centre offset (upstream's arithmetic); the plan carries the matching general offset.
Plan makePlan(const Geometry& g, double targetHz, double newCenterOffset, double viewOffset, bool retune) {
    const double general = newCenterOffset + (g.vfoGeneralOffsetHz - g.vfoCenterOffsetHz);
    Plan p;
    p.retune = retune;
    p.vfoGeneralOffsetHz = general;
    p.centerHz = retune ? targetHz - general : g.centerHz;
    p.viewOffsetHz = clampViewOffset(viewOffset, viewSpanOf(g), g.spanHz);
    return p;
}

// normalTuning's "VFO is still within the SDR's bandwidth" view shift: with the passband [vfoBottom, vfoTop] outside the
// view, the view moves so the VFO sits a tenth of the view inside the edge it is moving towards.
double followView(double viewBW, double vfoBottom, double vfoTop, double delta) {
    if (delta < 0) return vfoTop - (viewBW / 2.0) + (viewBW / 10.0);
    return vfoBottom + (viewBW / 2.0) - (viewBW / 10.0);
}

}  // namespace

Plan planNormal(const Geometry& g, double targetHz) {
    const double viewBW = viewSpanOf(g);
    const double BW = g.spanHz;
    const double vfoBW = g.vfoBandwidthHz;

    const double currentTune = g.centerHz + g.vfoGeneralOffsetHz;
    const double delta = targetHz - currentTune;
    const double newVFO = g.vfoCenterOffsetHz + delta;  // new passband centre offset
    const double vfoBottom = newVFO - (vfoBW / 2.0);
    const double vfoTop = newVFO + (vfoBW / 2.0);

    const double view = g.viewOffsetHz;
    const double viewBottom = view - (viewBW / 2.0);
    const double viewTop = view + (viewBW / 2.0);

    const double bottom = -(BW / 2.0);
    const double top = (BW / 2.0);

    // Upstream "VFO too low": retune so the VFO sits a tenth of the view below the top of the new band, view at the top
    auto retuneLow = [&] {
        const double newVFOOffset = (BW / 2.0) - (vfoBW / 2.0) - (viewBW / 10.0);
        return makePlan(g, targetHz, newVFOOffset, (BW / 2.0) - (viewBW / 2.0), true);
    };
    // Upstream "VFO too high": the mirror image (VFO near the bottom of the new band, view at the bottom)
    auto retuneHigh = [&] {
        const double newVFOOffset = (vfoBW / 2.0) - (BW / 2.0) + (viewBW / 10.0);
        return makePlan(g, targetHz, newVFOOffset, (viewBW / 2.0) - (BW / 2.0), true);
    };

    // VFO still fits in the view
    if (vfoBottom > viewBottom && vfoTop < viewTop) return makePlan(g, targetHz, newVFO, view, false);

    // VFO too low / too high for current SDR tuning
    if (vfoBottom < bottom) return retuneLow();
    if (vfoTop > top) return retuneHigh();

    // VFO is still within the SDR's bandwidth: move the view along, or retune when the view cannot follow
    const double newViewOff = followView(viewBW, vfoBottom, vfoTop, delta);
    if (delta < 0) {
        if (newViewOff - (viewBW / 2.0) > bottom) return makePlan(g, targetHz, newVFO, newViewOff, false);
        return retuneLow();
    }
    if (newViewOff + (viewBW / 2.0) < top) return makePlan(g, targetHz, newVFO, newViewOff, false);
    return retuneHigh();
}

Plan planCenter(const Geometry&, double targetHz) {
    Plan p;
    p.retune = true;
    p.centerHz = targetHz;
    p.vfoGeneralOffsetHz = 0;
    p.viewOffsetHz = 0;
    return p;
}

std::optional<Plan> planLocked(const Geometry& g, double targetHz) {
    const double half = g.spanHz / 2.0;
    const double offset = targetHz - g.centerHz;  // reference point offset
    if (!(offset >= -half && offset <= half)) return std::nullopt;

    const double shift = g.vfoGeneralOffsetHz - g.vfoCenterOffsetHz;
    const double newVFO = clampCenterOffsetIntoBand(offset - shift, g.vfoBandwidthHz, g.spanHz);
    const double vfoBottom = newVFO - (g.vfoBandwidthHz / 2.0);
    const double vfoTop = newVFO + (g.vfoBandwidthHz / 2.0);

    const double viewBW = viewSpanOf(g);
    double view = g.viewOffsetHz;
    if (!(vfoBottom > view - (viewBW / 2.0) && vfoTop < view + (viewBW / 2.0))) {
        view = followView(viewBW, vfoBottom, vfoTop, newVFO - g.vfoCenterOffsetHz);  // makePlan clamps it into the band
    }
    return makePlan(g, targetHz, newVFO, view, false);
}

double snap(double hz, double interval) {
    if (!(interval > 0) || !std::isfinite(interval)) return hz;
    return static_cast<double>(roundl(hz / interval) * interval);
}

double centerOffsetOf(const VfoState& v) {
    if (v.reference == VfoRef::Lower) return v.offsetHz + (v.bandwidthHz / 2.0);
    if (v.reference == VfoRef::Upper) return v.offsetHz - (v.bandwidthHz / 2.0);
    return v.offsetHz;
}

double clampCenterOffsetIntoBand(double centerOffsetHz, double bandwidthHz, double spanHz) {
    if (!(spanHz > 0)) return centerOffsetHz;
    const double bw = bandwidthHz > 0 ? bandwidthHz : 0;
    if (bw >= spanHz) return 0;
    const double limit = (spanHz - bw) / 2.0;
    return std::clamp(centerOffsetHz, -limit, limit);
}

double clampOffsetIntoBand(const VfoState& v, double generalOffsetHz, double spanHz) {
    VfoState placed = v;
    placed.offsetHz = generalOffsetHz;
    const double c = centerOffsetOf(placed);
    return generalOffsetHz + (clampCenterOffsetIntoBand(c, v.bandwidthHz, spanHz) - c);
}

double clampViewOffset(double offsetHz, double viewSpanHz, double spanHz) {
    if (!(viewSpanHz > 0) || viewSpanHz >= spanHz) return 0;
    // ImGui::WaterFall::setViewOffset
    if (offsetHz - (viewSpanHz / 2.0) < -(spanHz / 2.0)) offsetHz = (viewSpanHz / 2.0) - (spanHz / 2.0);
    if (offsetHz + (viewSpanHz / 2.0) > (spanHz / 2.0)) offsetHz = (spanHz / 2.0) - (viewSpanHz / 2.0);
    return offsetHz;
}

}  // namespace zeesdr::tuning
