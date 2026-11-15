// SPDX-License-Identifier: GPL-3.0-or-later
// Tuning and the view window: Engine::centerFrequency / setView / view / tuneVfo and the ZSE_EVT_FREQUENCY_CHANGED /
// ZSE_EVT_VIEW_CHANGED events. Replaces SDR++'s tuner::tune callers (main window frequency box, waterfall clicks) and
// the view state of gui::waterfall. The planning itself is in zeesdr/tuning/tuner.h (pure functions).
#include <zeesdr/engine.h>

#include <cmath>
#include <signal_path/signal_path.h>
#include <zeesdr/core_settings.h>
#include <zeesdr/engine_internal.h>
#include <zeesdr/events/event_bus.h>
#include <zeesdr/tuning/tuner.h>
#include <zeesdr/view/vfo_registry.h>

namespace zeesdr {

namespace {

double bandSpan() { return vfos().viewBandwidthHz.load(); }

void emitViewChanged() {
    const Engine::View v = Engine::view();
    events().emit(ZSE_EVT_VIEW_CHANGED, "core", nlohmann::json{{"offsetHz", v.offsetHz}, {"spanHz", v.spanHz}});
}

// Stores the window clamped into the band (a span >= the band is stored as 0 = the full band, which then follows band
// changes). Returns true if the effective window changed. Callers hold Engine::apiMutex(), the only writer.
bool storeView(double offsetHz, double spanHz) {
    const Engine::View before = Engine::view();
    const double band = bandSpan();
    if (!(spanHz > 0) || !(spanHz < band)) {
        spanHz = 0;
        offsetHz = 0;
    }
    else {
        offsetHz = tuning::clampViewOffset(offsetHz, spanHz, band);
    }
    vfos().viewSpanHz.store(spanHz);
    vfos().viewOffsetHz.store(offsetHz);
    const Engine::View after = Engine::view();
    return before.offsetHz != after.offsetHz || before.spanHz != after.spanHz;
}

// General (reference point) offset, as upstream's VFOManager::setOffset. VFOs created through sigpath::vfoManager
// (all module VFOs) publish the result to vfos() themselves; the registry call then is a no-op. It covers VFOs that
// exist only in the registry.
void applyVfoOffset(const std::string& name, double generalOffsetHz) {
    sigpath::vfoManager.setOffset(name, generalOffsetHz);
    vfos().setOffset(name, generalOffsetHz);
}

}  // namespace

void detail::emitFrequencyChanged() {
    events().emit(ZSE_EVT_FREQUENCY_CHANGED, "core",
                  nlohmann::json{{"hz", vfos().viewCenterHz.load()}, {"locked", vfos().centerFrequencyLocked.load()}});
}

void detail::setCenterFrequency(double hz) {
    vfos().viewCenterHz.store(hz);
    emitFrequencyChanged();
}

double Engine::centerFrequency() { return vfos().viewCenterHz.load(); }

Engine::View Engine::view() {
    const double band = bandSpan();
    const double span = vfos().viewSpanHz.load();
    if (!(span > 0) || !(span < band)) return {0, band};
    return {tuning::clampViewOffset(vfos().viewOffsetHz.load(), span, band), span};
}

int Engine::setView(double offsetHz, double spanHz) {
    if (!detail::engineRunning()) return ERR_NOT_RUNNING;
    if (!std::isfinite(offsetHz) || !std::isfinite(spanHz) || !(spanHz > 0)) return ERR_INVALID_ARG;
    storeView(offsetHz, spanHz);  // the renderer asked for it: no VIEW_CHANGED echo
    return OK;
}

int Engine::tuneVfo(const std::string& name, double hz) {
    if (!detail::engineRunning()) return ERR_NOT_RUNNING;
    if (!std::isfinite(hz) || hz < 0) return ERR_INVALID_ARG;
    const View v = view();

    // Centre tuning (upstream tuner::centerTuning with no VFO): the band moves, the view goes back to its middle
    if (name.empty()) {
        const int r = tune(hz);
        if (r == OK && storeView(0, v.spanHz)) emitViewChanged();
        return r;
    }

    const std::optional<VfoState> st = vfos().get(name);
    if (!st) return ERR_UNKNOWN_VFO;
    const double target = tuning::snap(hz, st->snapInterval);
    const tuning::Geometry g{centerFrequency(), bandSpan(),    v.offsetHz,        v.spanHz,
                             st->offsetHz,      tuning::centerOffsetOf(*st), st->bandwidthHz};

    tuning::Plan plan;
    if (vfos().centerFrequencyLocked.load()) {
        const std::optional<tuning::Plan> locked = tuning::planLocked(g, target);
        if (!locked) return ERR_CENTER_LOCKED;  // outside the recording: nothing changes
        plan = *locked;
    }
    else if (core_settings::tuningMode() == core_settings::TuningMode::Center) {
        plan = tuning::planCenter(g, target);
    }
    else {
        plan = tuning::planNormal(g, target);
    }

    if (plan.retune) {
        if (!std::isfinite(plan.centerHz) || plan.centerHz < 0) return ERR_INVALID_ARG;
        const int r = tune(plan.centerHz);  // writes conf["frequency"]; onRetune emits FREQUENCY_CHANGED
        if (r != OK) return r;
    }
    applyVfoOffset(name, plan.vfoGeneralOffsetHz);
    if (storeView(plan.viewOffsetHz, v.spanHz)) emitViewChanged();
    return OK;
}

}  // namespace zeesdr
