// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <functional>
#include <string>
#include <json.hpp>
#include <zeesdr/api.h>

// Settings owned by the core itself (owner "core"), replacing ImGui controls that lived in core files.
// Per audio stream (SinkManager): "stream.<name>.volume" (float 0..1) and "stream.<name>.muted" (bool).
namespace zeesdr::core_settings {

inline constexpr const char* kOwner = "core";

// Applies a UI change to the stream. field is "volume" or "muted". Return false to reject.
using StreamApply = std::function<bool(const std::string& field, const nlohmann::json& value)>;

// Called by SinkManager::registerStream/unregisterStream. addStream (re)publishes the owner's schema and
// stores the current values; apply is called from SettingsRegistry::set() for this stream's keys.
ZEESDR_API void addStream(const std::string& stream, float volume, bool muted, StreamApply apply);
ZEESDR_API void removeStream(const std::string& stream);

// Reflects the stream's current state into the registry (no apply call), e.g. after loading its config.
ZEESDR_API void streamChanged(const std::string& stream, float volume, bool muted);

}  // namespace zeesdr::core_settings
