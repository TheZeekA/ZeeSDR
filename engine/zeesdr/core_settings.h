// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <functional>
#include <string>
#include <vector>
#include <json.hpp>
#include <zeesdr/api.h>

// Settings owned by the core itself (owner "core"), replacing ImGui controls that lived in core files.
// Per audio stream (SinkManager): "stream.<name>.volume" (float 0..1), "stream.<name>.muted" (bool) and
// "stream.<name>.sink" (enum of the registered sink providers, upstream's sink selector; the options follow
// setSinkProviders, the default is "Audio" when that provider exists, otherwise the first provider ("None"),
// as upstream's default config and its fallback in loadStreamConfig).
// Spectrum (SDR++'s display menu), always present, advanced tier:
//   "fft.size"   enum "1024".."524288" (powers of two)  -> Engine::setFFTSize,  config "fftSize"
//   "fft.rate"   float 1..200 frames per second          -> Engine::setFFTRate,  config "fftRate"
//   "fft.window" enum "rectangular"|"blackman"|"nuttall" -> Engine::setFFTWindow, config "fftWindow" (0/1/2)
// A successful change is applied to the engine and written to the config; while the engine is not running the
// FFT handlers reject (SetResult::Rejected).
// IQ front end (SDR++'s source menu), always present, advanced tier, group "Source":
//   "iq.dcBlock"    bool                         -> Engine::setIqDcBlocking, config "iqCorrection"
//   "iq.invert"     bool                         -> Engine::setIqInvert,     config "invertIQ"
//   "iq.decimation" enum "1"|"2"|"4".."64"       -> Engine::setDecimation,   config "decimation" (int)
// Applied and written like the FFT settings; rejected while the engine is not running.
// Tuning, always present, advanced tier: "tuning.mode" enum "normal"|"center" -> tuningMode(), config "centerTuning".
// UI, always present, simple tier: "ui.tier" enum "simple"|"advanced" -> registry context "@tier", config "uiTier".
namespace zeesdr::core_settings {

inline constexpr const char* kOwner = "core";

// Applies a UI change to the stream. field is "volume", "muted" or "sink". Return false to reject.
using StreamApply = std::function<bool(const std::string& field, const nlohmann::json& value)>;

// Called by SinkManager::registerStream/unregisterStream. addStream (re)publishes the owner's schema and
// stores the current values; apply is called from SettingsRegistry::set() for this stream's keys.
ZEESDR_API void addStream(const std::string& stream, float volume, bool muted, const std::string& sink,
                          StreamApply apply);
ZEESDR_API void removeStream(const std::string& stream);

// Reflects the stream's current state into the registry (no apply call), e.g. after loading its config.
ZEESDR_API void streamChanged(const std::string& stream, float volume, bool muted, const std::string& sink);

// Called by SinkManager whenever a sink provider is registered or unregistered (names in registration order).
// Republishes the stream.<name>.sink options if the owner is registered; does not touch the registry otherwise
// (SinkManager's constructor registers "None" during static initialisation).
ZEESDR_API void setSinkProviders(const std::vector<std::string>& providers);

// Registers owner "core" if needed and reflects the FFT values the engine runs with (no handler call).
// window: 0 rectangular, 1 blackman, 2 nuttall. Called by Engine::init after loading the config.
ZEESDR_API void fftChanged(int size, double rate, int window);

// Registers owner "core" if needed and reflects the IQ front end values the engine runs with (no handler call).
// decimation: 1, 2, 4 ... 64 (anything else shows "1"). Called by Engine::init after loading the config.
ZEESDR_API void iqChanged(bool dcBlock, bool invert, int decimation);

// Click-to-tune behaviour (SDR++'s tuning mode, Engine::tuneVfo). Core setting "tuning.mode": Enum "normal"|"center",
// advanced tier, default "normal", persisted as SDR++'s config key "centerTuning" (bool), as upstream's main window.
//   Normal: the VFO moves and the centre only follows when the VFO would leave the band (upstream TUNER_MODE_NORMAL).
//   Center: every tune recentres the band on the target (upstream TUNER_MODE_CENTER).
enum class TuningMode { Normal, Center };
ZEESDR_API TuningMode tuningMode();  // thread-safe
// Registers owner "core" if needed, stores the mode and reflects it in "tuning.mode" (no handler call, config not
// written). Called by Engine::init with the loaded "centerTuning".
ZEESDR_API void tuningModeChanged(TuningMode mode);

// Which settings the shell shows: core setting "ui.tier", Enum "simple"|"advanced", simple tier, default "simple",
// persisted as config key "uiTier". Its value is the registry context variable "@tier" that visibleWhen expressions
// may use (the shell does the tier filtering itself; the engine only evaluates visibleWhen).
// Registers owner "core" if needed, stores the tier and sets "@tier" (no handler call, config not written); any value
// other than "advanced" means "simple". Called by Engine::init with the loaded "uiTier".
ZEESDR_API void uiTierChanged(const std::string& tier);

}  // namespace zeesdr::core_settings
