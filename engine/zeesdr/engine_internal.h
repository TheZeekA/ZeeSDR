// SPDX-License-Identifier: GPL-3.0-or-later
// Engine internals shared by engine.cpp and engine_vfo.cpp. Not part of the engine's API: do not include from modules.
#pragma once
#include <core.h>
#include <json.hpp>

namespace zeesdr::detail {

// Holds core::configManager for a scope: no return or exception leaves it acquired.
class ConfigLock {
public:
    ConfigLock() { core::configManager.acquire(); }
    ~ConfigLock() { core::configManager.release(modified); }
    ConfigLock(const ConfigLock&) = delete;
    ConfigLock& operator=(const ConfigLock&) = delete;
    nlohmann::json& conf() { return core::configManager.conf; }
    bool modified = false;
};

// Engine::init succeeded and Engine::shutdown has not run (takes engineMtx briefly).
bool engineRunning();

// Stores the centre frequency (vfos().viewCenterHz) and emits ZSE_EVT_FREQUENCY_CHANGED {"hz","locked"}.
void setCenterFrequency(double hz);

// ZSE_EVT_FREQUENCY_CHANGED with the current centre frequency and lock flag.
void emitFrequencyChanged();

// After a module instance was created, deleted, enabled or disabled: writes conf["moduleInstances"] from the live
// instances ({"module", "enabled"} each, as SDR++'s module manager menu) and emits ZSE_EVT_MODULES_CHANGED (owner
// "core", {}). Caller holds Engine::apiMutex() (core::moduleManager is not thread-safe); takes the config lock, then
// queues the event (EventBus::emit only queues).
void instancesChanged();

// VFO offset persistence (conf["vfoOffsets"], engine_vfo.cpp): bindVfoOffsets subscribes the restore handler
// (sigpath::vfoManager.onVfoCreated) and the persist subscriber (vfos().onChanged); unbindVfoOffsets removes both.
// Called by Engine::init (before modules load) and Engine::shutdown (after module instances are deleted).
void bindVfoOffsets();
void unbindVfoOffsets();

// core::setInputSampleRate, after vfos().viewBandwidthHz was changed from `previousSr` to `effectiveSr`: clamps every
// VFO into the band on every call, a restored VFO from its saved offset (applied live, not saved to conf["vfoOffsets"],
// so a VFO clamped by a rate drop returns when the rate rises); only if the rate actually changed,
// resets the view to the full band and emits ZSE_EVT_VIEW_CHANGED (an unchanged rate keeps the user's zoom). Runs on
// the thread that set the rate, the API thread (source select/setting handlers; Engine::init with engineMtx held), so
// it takes neither engineMtx nor the API mutex, and holds at most one of the config lock / VfoRegistry locks at a time.
void onSampleRateChanged(double previousSr, double effectiveSr);

}  // namespace zeesdr::detail
