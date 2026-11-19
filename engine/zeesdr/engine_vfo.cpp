// SPDX-License-Identifier: GPL-3.0-or-later
// Tuning and the view window: Engine::centerFrequency / setView / view / tuneVfo and the ZSE_EVT_FREQUENCY_CHANGED /
// ZSE_EVT_VIEW_CHANGED events. Replaces SDR++'s tuner::tune callers (main window frequency box, waterfall clicks) and
// the view state of gui::waterfall. The planning itself is in zeesdr/tuning/tuner.h (pure functions).
// Also VFO offset persistence (conf["vfoOffsets"], upstream MainWindow::vfoAddedHandler and the waterfall's offset
// saves) and the re-clamp after a sample rate change.
#include <zeesdr/engine.h>

#include <cmath>
#include <mutex>
#include <optional>
#include <map>
#include <string>
#include <signal_path/signal_path.h>
#include <utils/flog.h>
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

// ---- VFO offset persistence ----
// Only user/ABI moves are saved: conf["vfoOffsets"] holds the position the user chose. Clamps made by the engine (the
// restore clamp and the re-clamp after a sample rate change) are applied live but not saved, so a saved position
// survives a temporary rate drop; the next restore clamps it again if it still does not fit.
//
// Locks: restoredMtx, the config lock (ConfigLock) and the VfoRegistry/Signal locks are never nested here: each is
// taken and released on its own, and no VFO call (which emits vfos().onChanged) is made while one is held.
//
// Restored VFOs (handled by onVfoCreated, whether or not an offset was stored) -> the last offset the persist subscriber
// saw. Only these names are persisted: a VFO's constructor publishes its creation offset before onVfoCreated fires,
// which must not overwrite the stored one. A change is saved only when the offset moved since it was last seen (so a
// bandwidth or selection change does not save an engine-clamped offset). Erased when the VFO is removed.
std::mutex restoredMtx;
std::map<std::string, double> restored;
uint64_t vfoOffsetsSub = 0;  // vfos().onChanged persist subscription, 0 = not subscribed

// > 0 while the engine itself moves VFOs on this thread (restore clamp, re-clamp): their onChanged is not persisted.
// onChanged runs synchronously on the thread that made the change, so a thread-local flag covers exactly those moves.
thread_local int enginePlacing = 0;
struct EnginePlacement {
    EnginePlacement() { ++enginePlacing; }
    ~EnginePlacement() { --enginePlacing; }
    EnginePlacement(const EnginePlacement&) = delete;
    EnginePlacement& operator=(const EnginePlacement&) = delete;
};

// conf["vfoOffsets"][name] if it is a finite number.
std::optional<double> storedVfoOffset(const std::string& name) {
    detail::ConfigLock cfg;
    const nlohmann::json& conf = cfg.conf();
    auto all = conf.find("vfoOffsets");
    if (all == conf.end() || !all->is_object()) return std::nullopt;
    auto v = all->find(name);
    if (v == all->end() || !v->is_number()) return std::nullopt;
    const double hz = v->get<double>();
    if (!std::isfinite(hz)) return std::nullopt;
    return hz;
}

// sigpath::vfoManager.onVfoCreated: runs on the thread creating the VFO (a module's constructor or settings handler,
// the API thread), after the VFO was published to vfos(). Restores the stored offset, always clamped into the band
// (upstream only clamped after start-up; ZeeSDR never restores a VFO outside the band). The clamp is not saved.
void onVfoCreated(VFOManager::VFO* vfo, void*) {
    if (vfo == nullptr) return;
    try {
        const std::string name = vfo->getName();
        const std::optional<double> stored = storedVfoOffset(name);
        const std::optional<VfoState> st = vfos().get(name);
        if (!st) return;
        {
            std::lock_guard<std::mutex> lk(restoredMtx);
            restored[name] = st->offsetHz;
        }
        if (!stored) return;
        EnginePlacement placing;
        vfo->setOffset(tuning::clampOffsetIntoBand(*st, *stored, bandSpan()));
    }
    catch (const std::exception& e) {
        flog::error("Could not restore the offset of VFO '{0}': {1}", vfo->getName(), e.what());
    }
}
EventHandler<VFOManager::VFO*> vfoCreatedHandler(onVfoCreated, nullptr);

// vfos().onChanged: conf["vfoOffsets"][name] = offset when a restored VFO was moved by anything but the engine's own
// placement; a removal forgets the name (the stored offset stays for the next VFO of that name). Runs on the thread
// that changed the VFO.
void persistVfoOffset(const std::string& name) {
    try {
        const std::optional<VfoState> st = vfos().get(name);
        {
            std::lock_guard<std::mutex> lk(restoredMtx);
            if (!st) {
                restored.erase(name);
                return;
            }
            auto r = restored.find(name);
            if (r == restored.end() || r->second == st->offsetHz) return;  // not restored, or the offset did not move
            r->second = st->offsetHz;
            if (enginePlacing > 0) return;  // engine clamp: applied live, not saved
        }
        if (!std::isfinite(st->offsetHz)) return;
        detail::ConfigLock cfg;
        nlohmann::json& all = cfg.conf()["vfoOffsets"];
        if (!all.is_object()) all = nlohmann::json::object();  // config::repair guarantees an object
        auto it = all.find(name);
        if (it != all.end() && it->is_number() && it->get<double>() == st->offsetHz) return;
        all[name] = st->offsetHz;
        cfg.modified = true;
    }
    catch (const std::exception& e) {
        flog::error("Could not save the offset of VFO '{0}': {1}", name, e.what());
    }
}

}  // namespace

void detail::bindVfoOffsets() {
    sigpath::vfoManager.onVfoCreated.bindHandler(&vfoCreatedHandler);
    vfoOffsetsSub = vfos().onChanged.subscribe([](const std::string& name) { persistVfoOffset(name); });
}

void detail::unbindVfoOffsets() {
    sigpath::vfoManager.onVfoCreated.unbindHandler(&vfoCreatedHandler);
    vfos().onChanged.unsubscribe(vfoOffsetsSub);
    vfoOffsetsSub = 0;
    std::lock_guard<std::mutex> lk(restoredMtx);
    restored.clear();
}

void detail::onSampleRateChanged(double previousSr, double effectiveSr) {
    // Every VFO placed inside the band, on every call (a no-op when nothing moves), with the same clamp as tuning and
    // restore. A restored VFO with a saved offset is placed from the SAVED offset (user and ABI moves are always saved,
    // so it is the intended position): after a rate drop and rise it returns to its spot. Others clamp their live
    // offset. VFO_CHANGED follows through vfos().onChanged; the placement is not saved (EnginePlacement). list()
    // returns a copy; restoredMtx, the config lock and the registry lock are each taken and released on their own, and
    // none is held while offsets are applied.
    {
        EnginePlacement placing;
        for (const VfoState& st : vfos().list()) {
            bool isRestored;
            {
                std::lock_guard<std::mutex> lk(restoredMtx);
                isRestored = restored.count(st.name) != 0;
            }
            const std::optional<double> saved = isRestored ? storedVfoOffset(st.name) : std::nullopt;
            if (!saved && !std::isfinite(st.offsetHz)) continue;
            const double target = tuning::clampOffsetIntoBand(st, saved ? *saved : st.offsetHz, effectiveSr);
            if (target != st.offsetHz) applyVfoOffset(st.name, target);
        }
    }
    // Upstream reset the waterfall zoom on a sample rate change. Only on an actual change: a source re-selected or
    // refreshed at the same rate keeps the user's zoom (and emits no VIEW_CHANGED).
    if (previousSr == effectiveSr) return;
    vfos().viewSpanHz.store(0);
    vfos().viewOffsetHz.store(0);
    emitViewChanged();
}

// Two separate atomic loads, not a snapshot: centre and lock flag are written on the API thread (onRetune from
// sourceManager.tune, setCenterLocked from source select/deselect; production callers hold apiMutex, tests call
// setInputSampleRate directly), so a caller on another thread may see a centre and lock flag from different moments.
// The event that follows the second write is correct.
void detail::emitFrequencyChanged() {
    events().emit(ZSE_EVT_FREQUENCY_CHANGED, "core",
                  nlohmann::json{{"hz", vfos().viewCenterHz.load()}, {"locked", vfos().centerFrequencyLocked.load()}});
}

void detail::setCenterFrequency(double hz) {
    vfos().viewCenterHz.store(hz);
    emitFrequencyChanged();
}

double Engine::centerFrequency() { return vfos().viewCenterHz.load(); }

// viewOffsetHz and viewSpanHz (and the band) are separate atomic loads, not a snapshot. Every writer (storeView from
// Engine::setView / tuneVfo, onSampleRateChanged from core::setInputSampleRate) runs on the API thread (production
// callers hold apiMutex; tests call setInputSampleRate directly), so a reader on the API thread sees a consistent pair;
// a reader elsewhere must accept a mixed pair (the result is still clamped into the band).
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

int Engine::tuneVfo(const std::string& name, double hz) { return tuneVfoImpl(name, hz, true); }

int Engine::tuneVfoExact(const std::string& name, double hz) { return tuneVfoImpl(name, hz, false); }

int Engine::tuneVfoImpl(const std::string& name, double hz, bool snap) {
    if (!detail::engineRunning()) return ERR_NOT_RUNNING;
    if (!std::isfinite(hz) || hz < 0 || hz > kMaxFrequencyHz) return ERR_INVALID_ARG;
    const View v = view();

    // Centre tuning (upstream tuner::centerTuning with no VFO): the band moves, the view goes back to its middle
    if (name.empty()) {
        const int r = tune(hz);
        if (r == OK && storeView(0, v.spanHz)) emitViewChanged();
        return r;
    }

    const std::optional<VfoState> st = vfos().get(name);
    if (!st) return ERR_UNKNOWN_VFO;
    const double target = snap ? tuning::snap(hz, st->snapInterval) : hz;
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
        if (!std::isfinite(plan.centerHz) || plan.centerHz < 0 || plan.centerHz > kMaxFrequencyHz) return ERR_INVALID_ARG;
        const int r = tune(plan.centerHz);  // writes conf["frequency"]; onRetune emits FREQUENCY_CHANGED
        if (r != OK) return r;
    }
    applyVfoOffset(name, plan.vfoGeneralOffsetHz);
    if (storeView(plan.viewOffsetHz, v.spanHz)) emitViewChanged();
    return OK;
}

}  // namespace zeesdr
