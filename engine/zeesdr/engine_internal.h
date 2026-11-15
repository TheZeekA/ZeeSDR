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

}  // namespace zeesdr::detail
