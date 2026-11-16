// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <optional>
#include <zeesdr/api.h>
#include <zeesdr/view/vfo_registry.h>

// Headless port of SDR++'s GUI tuner (core/src/gui/tuner.cpp: normalTuning, centerTuning) and the view-offset clamp
// of ImGui::WaterFall::setViewOffset, as pure functions: they compute a Plan and change nothing. Engine::tuneVfo
// (engine_vfo.cpp) applies plans.
//
// Frequencies relative to the tuned centre ("offsets") use SDR++'s two notions:
//  - general offset: the VFO's reference point (VfoState::offsetHz; lower edge for REF_LOWER, upper edge for
//    REF_UPPER, centre for REF_CENTER). This is what the user tunes: "the VFO is on 145.500 MHz".
//  - centre offset: the middle of the passband (centerOffsetOf). Band/view fitting is done on the passband.
// Port rule: upstream applies its results with setOffset in some branches and setCenterOffset in others, which only
// agree for centre-referenced VFOs. Here the fitting is done in centre-offset terms and every Plan carries a GENERAL
// offset, so after any plan  centerHz + vfoGeneralOffsetHz == target  for every reference (USB/LSB included).
namespace zeesdr::tuning {

struct Geometry {
    double centerHz;            // tuned centre frequency
    double spanHz;              // received band (effective sample rate), centred on centerHz
    double viewOffsetHz;        // renderer zoom window: centre offset of the window ...
    double viewSpanHz;          // ... and its width (<= 0 or > spanHz: the full band)
    double vfoGeneralOffsetHz;  // VFO reference point (VfoState::offsetHz)
    double vfoCenterOffsetHz;   // VFO passband centre (centerOffsetOf)
    double vfoBandwidthHz;
};

struct Plan {
    double centerHz;            // centre frequency to tune (== Geometry::centerHz when !retune)
    double vfoGeneralOffsetHz;  // VFO reference point offset to apply (setOffset)
    double viewOffsetHz;        // view window offset to apply (inside the band)
    bool retune;                // the centre frequency changes
};

// Port of tuner::normalTuning: moves the VFO when it still fits the band, shifting the view to keep the VFO inside it;
// otherwise retunes the centre so the VFO lands a tenth of the view inside the band edge it came from.
ZEESDR_API Plan planNormal(const Geometry& g, double targetHz);

// Port of tuner::centerTuning: centre = target, VFO general offset 0, view offset 0.
ZEESDR_API Plan planCenter(const Geometry& g, double targetHz);

// Fixed-centre source (file source, VfoRegistry::centerFrequencyLocked): the centre cannot move. A target outside the
// band [centre - span/2, centre + span/2] gives nullopt. Otherwise the VFO moves there (its passband pulled back inside
// the band by clampCenterOffsetIntoBand) and the view follows it as in planNormal; never retunes.
ZEESDR_API std::optional<Plan> planLocked(const Geometry& g, double targetHz);

// interval <= 0 (or not finite) -> hz; else roundl(hz / interval) * interval.
ZEESDR_API double snap(double hz, double interval);

// Lower: offset + bw/2, Upper: offset - bw/2, Center (and anything else): offset.
ZEESDR_API double centerOffsetOf(const VfoState& v);

// THE clamp shared by tuning, offset restore and re-clamp after a sample rate change (one rule everywhere): the
// passband [c - bw/2, c + bw/2] is kept inside the band [-span/2, span/2]; a passband wider than the band is centred
// (c = 0). spanHz <= 0 (unknown) leaves c unchanged.
ZEESDR_API double clampCenterOffsetIntoBand(double centerOffsetHz, double bandwidthHz, double spanHz);

// clampCenterOffsetIntoBand for VFO `v` placed at general offset `generalOffsetHz` (its reference and bandwidth are
// taken from v, its own offsetHz is ignored). Returns the clamped GENERAL offset.
ZEESDR_API double clampOffsetIntoBand(const VfoState& v, double generalOffsetHz, double spanHz);

// ImGui::WaterFall::setViewOffset's clamp: the window [off - view/2, off + view/2] stays inside the band. A window as
// wide as the band or wider (or viewSpanHz <= 0) has offset 0.
ZEESDR_API double clampViewOffset(double offsetHz, double viewSpanHz, double spanHz);

}  // namespace zeesdr::tuning
