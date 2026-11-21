// SPDX-License-Identifier: GPL-3.0-or-later
// The C ABI (zeesdr_engine.h): a thin, serialised, exception-safe layer over the C++ engine.
//
// Locking:
//  - apiMutex (recursive): held for the whole body of every zse_* call except zse_fft_attach, zse_last_error, zse_abi_version and
//    zse_set_event_callback. Nothing that runs under it waits for the event dispatcher thread, so a callback
//    blocked on apiMutex can never deadlock with the thread holding it. It is Engine::apiMutex(): the engine task
//    thread (device-lost stop) takes it too, by polling try_lock, and Engine::shutdown joins that thread, so
//    zse_shutdown may call Engine::shutdown with apiMutex held.
//  - shutdownMtx: serialises zse_shutdown calls, including the dispatcher drain, which runs WITHOUT apiMutex (the
//    callback may be blocked on apiMutex at that moment; it then gets ZSE_ERR_NOT_INITIALIZED).
//  - zse_set_event_callback waits for an in-flight callback, so it must not hold apiMutex (that callback may be
//    waiting for it). EventBus has its own lock.
//  - zse_init / zse_shutdown are refused on the dispatcher thread (shutdown joins that thread).
// Events emitted by the engine while apiMutex is held are only queued (EventBus::emit never calls the callback).
#include <zeesdr/abi/zeesdr_engine.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <map>
#include <mutex>
#include <string>
#include <vector>
#include <core.h>
#include <json.hpp>
#include <signal_path/signal_path.h>
#include <utils/flog.h>
#include <zeesdr/engine.h>
#include <zeesdr/engine_internal.h>
#include <zeesdr/events/event_bus.h>
#include <zeesdr/fft/fft_ring.h>
#include <zeesdr/methods/method_registry.h>
#include <zeesdr/settings/registry.h>
#include <zeesdr/telemetry/telemetry.h>
#include <zeesdr/tuning/tuner.h>
#include <zeesdr/view/vfo_registry.h>

using nlohmann::json;
using zeesdr::Engine;

namespace {

enum class AbiState { Never, Running, ShutDown };

// The API mutex is Engine::apiMutex(), so the engine task thread can serialise with these calls.
std::recursive_mutex& apiMutex() { return Engine::apiMutex(); }
std::mutex shutdownMtx;
std::atomic<AbiState> abiState{AbiState::Never};
thread_local std::string lastError;
// ABI v3: the JSON result of this thread's last zse_call ("null" when none or it failed); zse_last_call_result.
thread_local std::string lastCallResult = "null";
constexpr size_t kMaxCallParamsBytes = size_t{1} << 20;

struct Subscriptions {
    uint64_t value = 0, schema = 0, visibility = 0, vfo = 0, fft = 0;
    bool active = false;
};
Subscriptions subs;  // guarded by apiMutex

zse_status fail(zse_status s, std::string msg) {
    lastError = std::move(msg);
    return s;
}
zse_status ok() {
    lastError.clear();
    return ZSE_OK;
}

std::string quoted(const std::string& s) { return "'" + s + "'"; }

// Strict UTF-8 (RFC 3629): rejects overlong forms, surrogates (U+D800..DFFF), code points above U+10FFFF and
// lead bytes C0, C1, F5..FF.
bool validUtf8(const std::string& s) {
    size_t i = 0;
    while (i < s.size()) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        size_t len;
        unsigned char lo = 0x80, hi = 0xBF;  // allowed range of the second byte
        if (c < 0x80) len = 1;
        else if (c >= 0xC2 && c <= 0xDF) len = 2;
        else if (c >= 0xE0 && c <= 0xEF) {
            len = 3;
            if (c == 0xE0) lo = 0xA0;  // overlong
            if (c == 0xED) hi = 0x9F;  // surrogates
        }
        else if (c >= 0xF0 && c <= 0xF4) {
            len = 4;
            if (c == 0xF0) lo = 0x90;  // overlong
            if (c == 0xF4) hi = 0x8F;  // > U+10FFFF
        }
        else return false;
        if (i + len > s.size()) return false;
        for (size_t k = 1; k < len; k++) {
            const unsigned char b = static_cast<unsigned char>(s[i + k]);
            if (k == 1 ? (b < lo || b > hi) : (b >> 6) != 0x2) return false;
        }
        i += len;
    }
    return true;
}

// JSON text for the ABI. Strings that are not valid UTF-8 (e.g. device names a module stored with setFromModule)
// get U+FFFD instead of making dump() throw.
std::string dumpSafe(const json& j) { return j.dump(-1, ' ', false, json::error_handler_t::replace); }

// At most maxBytes of s for error messages, cut at a UTF-8 character boundary.
std::string truncated(const std::string& s, size_t maxBytes = 128) {
    if (s.size() <= maxBytes) return s;
    size_t n = maxBytes;
    while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) n--;
    return s.substr(0, n) + "...";
}

// True if JSON text nests arrays/objects deeper than maxDepth (brackets inside strings are ignored). Checked before
// parsing so a hostile value cannot exhaust the parser's stack/memory.
bool nestsDeeperThan(const char* text, int maxDepth) {
    int depth = 0;
    bool inString = false, escaped = false;
    for (const char* p = text; *p; p++) {
        const char c = *p;
        if (inString) {
            if (escaped) escaped = false;
            else if (c == '\\') escaped = true;
            else if (c == '"') inString = false;
        }
        else if (c == '"') inString = true;
        else if (c == '[' || c == '{') {
            if (++depth > maxDepth) return true;
        }
        else if (c == ']' || c == '}') depth--;
    }
    return false;
}
constexpr int kMaxJsonDepth = 32;

std::filesystem::path pathFromUtf8(const std::string& s) { return std::filesystem::path(std::u8string(s.begin(), s.end())); }
std::string utf8(const std::filesystem::path& p) {
    std::u8string s = p.u8string();
    return std::string(s.begin(), s.end());
}

// String-out convention (see zeesdr_engine.h).
zse_status writeOut(const std::string& s, char* buf, size_t cap, size_t* needed) {
    if (needed == nullptr) return fail(ZSE_ERR_INVALID_ARG, "needed must not be NULL");
    *needed = s.size() + 1;
    if (buf == nullptr || cap < *needed)
        return fail(ZSE_ERR_BUFFER_TOO_SMALL, "buffer too small: " + std::to_string(*needed) + " bytes needed");
    std::memcpy(buf, s.data(), s.size());
    buf[s.size()] = '\0';
    return ok();
}

// Runs body under apiMutex once the engine is running; converts exceptions to ZSE_ERR_INTERNAL.
template <class F>
zse_status call(const char* fn, F&& body) {
    try {
        std::lock_guard<std::recursive_mutex> lk(apiMutex());
        AbiState st = abiState.load();
        if (st != AbiState::Running)
            return fail(ZSE_ERR_NOT_INITIALIZED, std::string(fn) + ": the engine is " +
                                                     (st == AbiState::Never ? "not initialised (call zse_init first)" : "shut down"));
        return body();
    }
    catch (const std::exception& e) {
        return fail(ZSE_ERR_INTERNAL, std::string(fn) + ": internal error: " + e.what());
    }
    catch (...) {
        return fail(ZSE_ERR_INTERNAL, std::string(fn) + ": internal error");
    }
}

bool argMissing(const char* s) { return s == nullptr; }
// NULL, or not valid UTF-8 (such a name could never be stored in config.json or returned in JSON).
bool argBad(const char* s) { return s == nullptr || !validUtf8(s); }

json vfoJson(const zeesdr::VfoState& v, bool selected) {
    return {{"name", v.name},       {"offsetHz", v.offsetHz},         {"bandwidthHz", v.bandwidthHz},
            {"minBw", v.minBw},     {"maxBw", v.maxBw},               {"snapInterval", v.snapInterval},
            {"reference", v.reference}, {"bandwidthLocked", v.bandwidthLocked}, {"selected", selected},
            {"selectable", v.selectable}};  // Phase 4a ruling I3 (additive field; false for decoder VFOs)
}

// ---- Engine signals -> EventBus (handlers run on whatever thread emits; emit only queues) ----
// The emitting thread may be a module worker thread, so a handler must never throw: failures are logged and the
// event is dropped.
template <class F>
void noThrow(const char* what, F&& f) {
    try {
        f();
    }
    catch (const std::exception& e) {
        flog::error("Dropping {0} event: {1}", what, e.what());
    }
    catch (...) {
        flog::error("Dropping {0} event: unknown error", what);
    }
}

// SETTING_CHANGED and VISIBILITY_CHANGED re-read the current state and queue it as one step under these mutexes, so
// the queue order equals the read order: the last event naming a key carries its final value / visibility even when
// module threads change it concurrently. Leaves: inside, only the registry lock (a leaf) and EventBus::emit (its queue lock,
// and on overflow the log forwarder) are taken, and neither path ever takes these mutexes.
std::mutex settingReReadMtx;
std::mutex visibilityReReadMtx;

void subscribe() {
    if (subs.active) return;
    subs.active = true;
    subs.value = zeesdr::settings().onValueChanged.subscribe([](const std::pair<std::string, std::string>& ownerKey) {
        noThrow("SETTING_CHANGED", [&] {
            std::lock_guard<std::mutex> lk(settingReReadMtx);
            auto v = zeesdr::settings().get(ownerKey.first, ownerKey.second);
            zeesdr::events().emit(ZSE_EVT_SETTING_CHANGED, ownerKey.first,
                                  dumpSafe(json{{"key", ownerKey.second}, {"value", v ? *v : json()}}));
        });
    });
    subs.schema = zeesdr::settings().onSchemaChanged.subscribe([](const std::string& owner) {
        noThrow("SCHEMA_CHANGED", [&] { zeesdr::events().emit(ZSE_EVT_SCHEMA_CHANGED, owner, "{}"); });
    });
    // Like SETTING_CHANGED, each key carries its visibility when the event is queued (re-read and queued as one step
    // under visibilityReReadMtx), so the last event naming a key carries its final visibility.
    // Keys removed meanwhile are left out; nothing is queued if none is left.
    subs.visibility = zeesdr::settings().onVisibilityChanged.subscribe([](const zeesdr::VisibilityChange& c) {
        noThrow("VISIBILITY_CHANGED", [&] {
            std::lock_guard<std::mutex> lk(visibilityReReadMtx);
            json visible = json::object();
            for (const auto& [key, flipped] : c.visible) {
                (void)flipped;
                if (auto now = zeesdr::settings().visible(c.owner, key)) visible[key] = *now;
            }
            if (visible.empty()) return;
            zeesdr::events().emit(ZSE_EVT_VISIBILITY_CHANGED, c.owner, dumpSafe(json{{"visible", visible}}));
        });
    });
    subs.vfo = zeesdr::vfos().onChanged.subscribe([](const std::string& name) {
        noThrow("VFO_CHANGED", [&] {
            auto st = zeesdr::vfos().get(name);
            json p = st ? vfoJson(*st, zeesdr::vfos().selected() == name) : json{{"name", name}, {"removed", true}};
            zeesdr::events().emit(ZSE_EVT_VFO_CHANGED, name, dumpSafe(p));
        });
    });
    subs.fft = zeesdr::fftRing().onGenerationChanged.subscribe([](const uint32_t& gen) {
        noThrow("FFT_RING_CHANGED", [&] { zeesdr::events().emit(ZSE_EVT_FFT_RING_CHANGED, "core", dumpSafe(json{{"generation", gen}})); });
    });
}

void unsubscribe() {
    if (!subs.active) return;
    zeesdr::settings().onValueChanged.unsubscribe(subs.value);
    zeesdr::settings().onSchemaChanged.unsubscribe(subs.schema);
    zeesdr::settings().onVisibilityChanged.unsubscribe(subs.visibility);
    zeesdr::vfos().onChanged.unsubscribe(subs.vfo);
    zeesdr::fftRing().onGenerationChanged.unsubscribe(subs.fft);
    subs = Subscriptions{};
}

zse_status mapSet(zeesdr::SetResult r, const std::string& owner, const std::string& key, const std::string& fullValue) {
    const std::string value = truncated(fullValue);
    const std::string where = quoted(owner) + "/" + quoted(key);
    switch (r) {
        case zeesdr::SetResult::Ok: return ok();
        case zeesdr::SetResult::UnknownOwner: return fail(ZSE_ERR_NOT_FOUND, "unknown settings owner " + quoted(owner));
        case zeesdr::SetResult::UnknownKey: return fail(ZSE_ERR_NOT_FOUND, "owner " + quoted(owner) + " has no setting " + quoted(key));
        case zeesdr::SetResult::TypeMismatch: return fail(ZSE_ERR_TYPE_MISMATCH, "value " + value + " has the wrong type for " + where);
        case zeesdr::SetResult::OutOfRange: return fail(ZSE_ERR_OUT_OF_RANGE, "value " + value + " is out of range for " + where);
        case zeesdr::SetResult::Rejected: {
            // The module's own sentence when it gave one (SettingsRegistry::rejectReason)
            const std::string reason = zeesdr::SettingsRegistry::lastRejectReason();
            return fail(ZSE_ERR_REJECTED, reason.empty() ? where + " rejected the value " + value : reason);
        }
        case zeesdr::SetResult::ReadOnly: return fail(ZSE_ERR_REJECTED, where + " is read-only");
    }
    return fail(ZSE_ERR_INTERNAL, "unexpected SetResult");
}

// Exception barrier for the calls that do not go through call() (no apiMutex / state check).
template <class F>
zse_status guarded(const char* fn, F&& body) {
    try {
        return body();
    }
    catch (const std::exception& e) {
        return fail(ZSE_ERR_INTERNAL, std::string(fn) + ": internal error: " + e.what());
    }
    catch (...) {
        return fail(ZSE_ERR_INTERNAL, std::string(fn) + ": internal error");
    }
}

}  // namespace

extern "C" {

zse_status zse_init(const char* config_dir, const char* modules_dir) {
    zse_status s = guarded("zse_init", [&]() -> zse_status {
        if (zeesdr::events().onDispatcherThread())
            return fail(ZSE_ERR_INVALID_ARG, "zse_init cannot be called from the event callback");
        if (argMissing(config_dir) || argMissing(modules_dir))
            return fail(ZSE_ERR_INVALID_ARG, "zse_init: config_dir and modules_dir must not be NULL");
        std::lock_guard<std::recursive_mutex> lk(apiMutex());
        if (abiState.load() != AbiState::Never)
            return fail(ZSE_ERR_ALREADY_INITIALIZED, "zse_init: the engine was already initialised in this process "
                                                     "(one init per process; restart the process to restart the engine)");
        const std::string cfg = config_dir, mods = modules_dir;
        if (!validUtf8(cfg) || !validUtf8(mods)) return fail(ZSE_ERR_INVALID_ARG, "zse_init: paths must be UTF-8");
        if (cfg.empty()) return fail(ZSE_ERR_INVALID_ARG, "zse_init: config_dir must not be empty");

        // Subscribe and start the dispatcher first so events raised during init (schemas of module instances,
        // sample rate) are delivered. On failure the dispatcher stays up idle: stopping it here could deadlock
        // with a callback waiting for apiMutex, and a later zse_init reuses it.
        zeesdr::events().start();
        subscribe();
        int r = Engine::init(pathFromUtf8(cfg), pathFromUtf8(mods));
        if (r != Engine::OK) {
            unsubscribe();
            if (r == Engine::ERR_ALREADY_USED)
                return fail(ZSE_ERR_ALREADY_INITIALIZED, "zse_init: the engine was already initialised in this process");
            return fail(ZSE_ERR_INVALID_ARG, "zse_init: config directory " + quoted(cfg) +
                                                 " does not exist and could not be created, or is not a directory");
        }
        abiState = AbiState::Running;
        return ok();
    });
    if (s == ZSE_ERR_INTERNAL) {
        // An exception escaped (e.g. from Engine::init): drop the engine signal subscriptions again
        try {
            std::lock_guard<std::recursive_mutex> lk(apiMutex());
            if (abiState.load() != AbiState::Running) unsubscribe();
        }
        catch (...) {
        }
    }
    return s;
}

zse_status zse_shutdown(void) {
    return guarded("zse_shutdown", [&]() -> zse_status {
        if (zeesdr::events().onDispatcherThread())
            return fail(ZSE_ERR_INVALID_ARG, "zse_shutdown cannot be called from the event callback: shutdown waits "
                                             "for the callback thread to finish. Call it from another thread.");
        std::lock_guard<std::mutex> sd(shutdownMtx);
        {
            std::lock_guard<std::recursive_mutex> lk(apiMutex());
            AbiState st = abiState.load();
            if (st == AbiState::Never) return fail(ZSE_ERR_NOT_INITIALIZED, "zse_shutdown: the engine is not initialised");
            if (st == AbiState::ShutDown) return ok();
            Engine::shutdown();  // its events (source stopped, schemas, VFOs) are queued and delivered below
            unsubscribe();
            abiState = AbiState::ShutDown;
        }
        zeesdr::events().stop();  // drain, then join; without apiMutex
        return ok();
    });
}

const char* zse_last_error(void) { return lastError.c_str(); }

// Pure constant: no state check, no API mutex, last error untouched (see the header).
uint32_t zse_abi_version(void) { return ZSE_ABI_VERSION; }

zse_status zse_set_event_callback(zse_event_cb cb, void* user) {
    return guarded("zse_set_event_callback", [&]() -> zse_status {
        zeesdr::events().setCallback(cb, user);  // not under apiMutex: may wait for an in-flight callback
        return ok();
    });
}

zse_status zse_list_modules(char* buf, size_t cap, size_t* needed) {
    return call("zse_list_modules", [&] {
        // "instances" (names) and, since ABI v2, "instanceInfo" ({"name","enabled"}) list the same instances
        std::map<std::string, json> byName;
        auto moduleEntry = [](const std::string& name, bool loaded) {
            return json{{"name", name}, {"loaded", loaded}, {"instances", json::array()}, {"instanceInfo", json::array()}};
        };
        for (auto& [name, mod] : core::moduleManager.modules) byName[name] = moduleEntry(name, true);
        core::configManager.acquire();
        json configured = core::configManager.conf["modules"];
        core::configManager.release();
        if (configured.is_array()) {
            for (auto& entry : configured) {
                if (!entry.is_string() || !validUtf8(entry.get<std::string>())) continue;
                std::string name = utf8(pathFromUtf8(entry.get<std::string>()).stem());
                if (!name.empty() && !byName.count(name)) byName[name] = moduleEntry(name, false);
            }
        }
        for (auto& [inst, data] : core::moduleManager.instances) {
            std::string mod = data.module.info->name;
            if (!byName.count(mod)) byName[mod] = moduleEntry(mod, true);
            byName[mod]["instances"].push_back(inst);
            byName[mod]["instanceInfo"].push_back(json{{"name", inst}, {"enabled", data.instance->isEnabled()}});
        }
        json out = json::array();
        for (auto& [name, m] : byName) out.push_back(m);
        return writeOut(dumpSafe(out), buf, cap, needed);
    });
}

zse_status zse_create_instance(const char* module, const char* instance) {
    return call("zse_create_instance", [&] {
        if (argBad(module) || argBad(instance) || !*instance)
            return fail(ZSE_ERR_INVALID_ARG, "zse_create_instance: module and a non-empty instance name are required (UTF-8)");
        const std::string problem = zeesdr::instanceNameProblem(instance);
        if (!problem.empty()) return fail(ZSE_ERR_INVALID_ARG, "zse_create_instance: cannot use " + quoted(instance) + " as an instance name: " + problem);
        auto mit = core::moduleManager.modules.find(module);
        if (mit == core::moduleManager.modules.end()) return fail(ZSE_ERR_NOT_FOUND, "module " + quoted(module) + " is not loaded");
        if (core::moduleManager.instances.count(instance))
            return fail(ZSE_ERR_INVALID_ARG, "an instance named " + quoted(instance) + " already exists");
        // Phase 3c: receivers are limited (disabled ones count: they can be turned back on)
        if (std::string(module) == "radio" && core::moduleManager.countModuleInstances(module) >= Engine::kMaxReceivers)
            return fail(ZSE_ERR_REJECTED, "Up to " + std::to_string(Engine::kMaxReceivers) + " receivers at once. Remove one first.");
        int maxCount = mit->second.info->maxInstances;
        if (maxCount > 0 && core::moduleManager.countModuleInstances(module) >= maxCount)
            return fail(ZSE_ERR_REJECTED, "module " + quoted(module) + " allows at most " + std::to_string(maxCount) + " instance(s)");
        if (core::moduleManager.createInstance(instance, module) != 0)
            return fail(ZSE_ERR_INTERNAL, "could not create instance " + quoted(instance) + " of " + quoted(module));
        core::moduleManager.postInit(instance);
        zeesdr::detail::instancesChanged();
        return ok();
    });
}

zse_status zse_delete_instance(const char* instance) {
    return call("zse_delete_instance", [&] {
        if (argBad(instance)) return fail(ZSE_ERR_INVALID_ARG, "zse_delete_instance: instance must be a UTF-8 string");
        if (!core::moduleManager.instances.count(instance)) return fail(ZSE_ERR_NOT_FOUND, "no instance named " + quoted(instance));
        if (core::moduleManager.deleteInstance(instance) != 0)
            return fail(ZSE_ERR_INTERNAL, "could not delete instance " + quoted(instance));
        zeesdr::detail::instancesChanged();
        return ok();
    });
}

zse_status zse_list_sources(char* buf, size_t cap, size_t* needed) {
    return call("zse_list_sources", [&] { return writeOut(dumpSafe(json(sigpath::sourceManager.getSourceNames())), buf, cap, needed); });
}

zse_status zse_select_source(const char* name) {
    return call("zse_select_source", [&] {
        if (argBad(name)) return fail(ZSE_ERR_INVALID_ARG, "zse_select_source: name must be a UTF-8 string");
        switch (Engine::selectSource(name)) {
            case Engine::OK: return ok();
            case Engine::ERR_UNKNOWN_SOURCE: return fail(ZSE_ERR_NOT_FOUND, "no source named " + quoted(name));
            case Engine::ERR_SOURCE_RUNNING: return fail(ZSE_ERR_REJECTED, "stop the running source before selecting another one");
            default: return fail(ZSE_ERR_INTERNAL, "zse_select_source failed");
        }
    });
}

zse_status zse_start(void) {
    return call("zse_start", [&] {
        std::string err;
        switch (Engine::startSource(err)) {
            case Engine::OK: return ok();
            case Engine::ERR_NO_SOURCE:
                return fail(ZSE_ERR_DEVICE, "no source selected (select one with zse_select_source; zse_list_sources "
                                            "is empty when no source module is loaded)");
            case Engine::ERR_SOURCE_FAILED: return fail(ZSE_ERR_DEVICE, "the source failed to start: " + err);
            default: return fail(ZSE_ERR_INTERNAL, "zse_start failed");
        }
    });
}

zse_status zse_stop(void) {
    return call("zse_stop", [&] { return Engine::stopSource() == Engine::OK ? ok() : fail(ZSE_ERR_INTERNAL, "zse_stop failed"); });
}

zse_status zse_get_selected_source(char* buf, size_t cap, size_t* needed) {
    return call("zse_get_selected_source", [&] {
        const std::string name = Engine::selectedSource();
        return writeOut(dumpSafe(name.empty() ? json() : json(name)), buf, cap, needed);
    });
}

zse_status zse_is_running(int* running) {
    return call("zse_is_running", [&] {
        if (running == nullptr) return fail(ZSE_ERR_INVALID_ARG, "zse_is_running: running must not be NULL");
        *running = Engine::isSourceRunning() ? 1 : 0;
        return ok();
    });
}

zse_status zse_tune(double hz) {
    return call("zse_tune", [&] {
        switch (Engine::tune(hz)) {
            case Engine::OK: return ok();
            case Engine::ERR_INVALID_ARG: return fail(ZSE_ERR_INVALID_ARG, "zse_tune: frequency must be a finite number from 0 to 1e12 Hz");
            case Engine::ERR_CENTER_LOCKED:
                return fail(ZSE_ERR_REJECTED, "the selected source plays at a fixed centre frequency (" + quoted(Engine::selectedSource()) + "); select another source to tune");
            default: return fail(ZSE_ERR_INTERNAL, "zse_tune failed");
        }
    });
}

zse_status zse_list_owners(char* buf, size_t cap, size_t* needed) {
    return call("zse_list_owners", [&] { return writeOut(dumpSafe(json(zeesdr::settings().owners())), buf, cap, needed); });
}

zse_status zse_get_schema(const char* owner, char* buf, size_t cap, size_t* needed) {
    return call("zse_get_schema", [&] {
        if (argBad(owner)) return fail(ZSE_ERR_INVALID_ARG, "zse_get_schema: owner must be a UTF-8 string");
        if (!zeesdr::settings().hasOwner(owner)) return fail(ZSE_ERR_NOT_FOUND, "unknown settings owner " + quoted(owner));
        return writeOut(dumpSafe(zeesdr::settings().schema(owner)), buf, cap, needed);
    });
}

zse_status zse_get_value(const char* owner, const char* key, char* buf, size_t cap, size_t* needed) {
    return call("zse_get_value", [&] {
        if (argBad(owner) || argBad(key)) return fail(ZSE_ERR_INVALID_ARG, "zse_get_value: owner and key must be UTF-8 strings");
        if (!zeesdr::settings().hasOwner(owner)) return fail(ZSE_ERR_NOT_FOUND, "unknown settings owner " + quoted(owner));
        auto v = zeesdr::settings().get(owner, key);
        if (!v) return fail(ZSE_ERR_NOT_FOUND, "owner " + quoted(owner) + " has no setting " + quoted(key));
        return writeOut(dumpSafe(*v), buf, cap, needed);
    });
}

zse_status zse_set_value(const char* owner, const char* key, const char* json_value) {
    return call("zse_set_value", [&] {
        if (argBad(owner) || argBad(key) || argMissing(json_value))
            return fail(ZSE_ERR_INVALID_ARG, "zse_set_value: owner and key must be UTF-8 strings and json_value must not be NULL");
        if (!validUtf8(json_value)) return fail(ZSE_ERR_INVALID_ARG, "zse_set_value: json_value must be UTF-8 text");
        if (nestsDeeperThan(json_value, kMaxJsonDepth))
            return fail(ZSE_ERR_INVALID_ARG, "zse_set_value: json_value nests deeper than " + std::to_string(kMaxJsonDepth) + " levels");
        json v = json::parse(json_value, nullptr, false);
        if (v.is_discarded())
            return fail(ZSE_ERR_INVALID_ARG, "zse_set_value: json_value is not valid JSON: " + truncated(json_value));
        return mapSet(zeesdr::settings().set(owner, key, v), owner, key, dumpSafe(v));
    });
}

zse_status zse_invoke_action(const char* owner, const char* key) {
    return call("zse_invoke_action", [&] {
        if (argBad(owner) || argBad(key)) return fail(ZSE_ERR_INVALID_ARG, "zse_invoke_action: owner and key must be UTF-8 strings");
        if (!zeesdr::settings().hasOwner(owner)) return fail(ZSE_ERR_NOT_FOUND, "unknown settings owner " + quoted(owner));
        for (const auto& d : zeesdr::settings().descriptors(owner)) {
            if (d.key != key) continue;
            if (d.type != zeesdr::SettingType::Action)
                return fail(ZSE_ERR_TYPE_MISMATCH, quoted(owner) + "/" + quoted(key) + " is not an action");
            return mapSet(zeesdr::settings().set(owner, key, json()), owner, key, "null");
        }
        return fail(ZSE_ERR_NOT_FOUND, "owner " + quoted(owner) + " has no setting " + quoted(key));
    });
}

zse_status zse_list_vfos(char* buf, size_t cap, size_t* needed) {
    return call("zse_list_vfos", [&] {
        auto selected = zeesdr::vfos().selected();
        json out = json::array();
        for (const auto& v : zeesdr::vfos().list()) out.push_back(vfoJson(v, selected == v.name));
        return writeOut(dumpSafe(out), buf, cap, needed);
    });
}

zse_status zse_vfo_set_offset(const char* vfo, double hz) {
    return call("zse_vfo_set_offset", [&] {
        if (argBad(vfo) || !std::isfinite(hz)) return fail(ZSE_ERR_INVALID_ARG, "zse_vfo_set_offset: a VFO name (UTF-8) and a finite offset are required");
        const std::optional<zeesdr::VfoState> st = zeesdr::vfos().get(vfo);
        if (!st) return fail(ZSE_ERR_NOT_FOUND, "no VFO named " + quoted(vfo));
        // A VFO cannot leave the received band: the same clamp as tuning, offset restore and the re-clamp after a
        // sample rate change (its whole passband inside the band; the band span is the effective sample rate)
        hz = zeesdr::tuning::clampOffsetIntoBand(*st, hz, zeesdr::vfos().viewBandwidthHz.load());
        zeesdr::vfos().setOffset(vfo, hz);
        return ok();
    });
}

zse_status zse_vfo_set_bandwidth(const char* vfo, double hz) {
    return call("zse_vfo_set_bandwidth", [&] {
        if (argBad(vfo) || !std::isfinite(hz) || hz <= 0)
            return fail(ZSE_ERR_INVALID_ARG, "zse_vfo_set_bandwidth: a VFO name (UTF-8) and a finite bandwidth > 0 are required");
        auto st = zeesdr::vfos().get(vfo);
        if (!st) return fail(ZSE_ERR_NOT_FOUND, "no VFO named " + quoted(vfo));
        if (st->bandwidthLocked) return fail(ZSE_ERR_REJECTED, "the bandwidth of VFO " + quoted(vfo) + " is fixed by its decoder");
        zeesdr::vfos().setBandwidth(vfo, hz);  // clamped to [minBw, maxBw]
        return ok();
    });
}

zse_status zse_get_center_frequency(double* hz, int* locked) {
    return call("zse_get_center_frequency", [&] {
        if (hz == nullptr) return fail(ZSE_ERR_INVALID_ARG, "zse_get_center_frequency: hz must not be NULL");
        *hz = Engine::centerFrequency();
        if (locked != nullptr) *locked = zeesdr::vfos().centerFrequencyLocked.load() ? 1 : 0;
        return ok();
    });
}

namespace {
// zse_tune_vfo and (beta.6) zse_tune_vfo_exact: the same checks and messages; exact skips the snap
zse_status tuneVfoAbi(const char* vfo, double hz, bool exact) {
    return call(exact ? "zse_tune_vfo_exact" : "zse_tune_vfo", [&] {
        if (vfo != nullptr && !validUtf8(vfo)) return fail(ZSE_ERR_INVALID_ARG, "zse_tune_vfo: vfo must be a UTF-8 string or NULL");
        const std::string name = vfo ? vfo : "";
        switch (exact ? Engine::tuneVfoExact(name, hz) : Engine::tuneVfo(name, hz)) {
            case Engine::OK: return ok();
            case Engine::ERR_INVALID_ARG:
                return fail(ZSE_ERR_INVALID_ARG, std::isfinite(hz) && hz >= 0 && hz <= Engine::kMaxFrequencyHz
                                                     ? "zse_tune_vfo: tuning there would move the centre frequency below 0 Hz or above 1e12 Hz"
                                                     : "zse_tune_vfo: frequency must be a finite number from 0 to 1e12 Hz");
            case Engine::ERR_UNKNOWN_VFO: return fail(ZSE_ERR_NOT_FOUND, "no VFO named " + quoted(name));
            case Engine::ERR_CENTER_LOCKED:
                return fail(ZSE_ERR_REJECTED, name.empty()
                    ? "the selected source plays at a fixed centre frequency (" + quoted(Engine::selectedSource()) + "); select another source to tune"
                    : "the frequency is outside what the selected source (" + quoted(Engine::selectedSource()) +
                          ") covers, and its centre frequency is fixed");
            default: return fail(ZSE_ERR_INTERNAL, "zse_tune_vfo failed");
        }
    });
}
}  // namespace

zse_status zse_tune_vfo(const char* vfo, double hz) { return tuneVfoAbi(vfo, hz, false); }

zse_status zse_tune_vfo_exact(const char* vfo, double hz) { return tuneVfoAbi(vfo, hz, true); }

zse_status zse_set_view(double offset_hz, double span_hz) {
    return call("zse_set_view", [&] {
        if (Engine::setView(offset_hz, span_hz) != Engine::OK)
            return fail(ZSE_ERR_INVALID_ARG, "zse_set_view: offset and span must be finite and the span > 0 Hz");
        return ok();
    });
}

zse_status zse_get_view(double* offset_hz, double* span_hz) {
    return call("zse_get_view", [&] {
        if (offset_hz == nullptr || span_hz == nullptr) return fail(ZSE_ERR_INVALID_ARG, "zse_get_view: offset_hz and span_hz must not be NULL");
        const Engine::View v = Engine::view();
        *offset_hz = v.offsetHz;
        *span_hz = v.spanHz;
        return ok();
    });
}

zse_status zse_get_telemetry(const char* owner, char* buf, size_t cap, size_t* needed) {
    return call("zse_get_telemetry", [&] {
        if (argBad(owner)) return fail(ZSE_ERR_INVALID_ARG, "zse_get_telemetry: owner must be a UTF-8 string");
        if (needed == nullptr) return fail(ZSE_ERR_INVALID_ARG, "needed must not be NULL");
        if (!zeesdr::settings().hasOwner(owner) && !zeesdr::vfos().get(owner) && !zeesdr::telemetry().hasOwner(owner))
            return fail(ZSE_ERR_NOT_FOUND, "unknown owner " + quoted(owner) + " (no settings, VFO or telemetry)");
        return writeOut(dumpSafe(zeesdr::telemetry().snapshot(owner)), buf, cap, needed);
    });
}

zse_status zse_fft_attach(const zse_fft_ring** out) {
    // No apiMutex: the renderer may attach from any thread at any time; the ring is never freed.
    return guarded("zse_fft_attach", [&]() -> zse_status {
        if (out == nullptr) return fail(ZSE_ERR_INVALID_ARG, "zse_fft_attach: out must not be NULL");
        if (abiState.load() != AbiState::Running) return fail(ZSE_ERR_NOT_INITIALIZED, "zse_fft_attach: the engine is not running");
        *out = zeesdr::fftRing().header();
        return ok();
    });
}

zse_status zse_call(const char* owner, const char* method, const char* params_json, char* buf, size_t cap, size_t* needed) {
    lastCallResult = "null";  // also when the call fails before running
    return call("zse_call", [&] {
        if (needed == nullptr) return fail(ZSE_ERR_INVALID_ARG, "needed must not be NULL");
        if (argBad(owner) || argBad(method)) return fail(ZSE_ERR_INVALID_ARG, "zse_call: owner and method must be UTF-8 strings");
        json params;  // NULL params_json = null
        if (params_json != nullptr) {
            const size_t len = std::strlen(params_json);
            if (len > kMaxCallParamsBytes)
                return fail(ZSE_ERR_INVALID_ARG, "zse_call: params_json is larger than 1 MiB (" + std::to_string(len) + " bytes)");
            if (!validUtf8(params_json)) return fail(ZSE_ERR_INVALID_ARG, "zse_call: params_json must be UTF-8 text");
            if (nestsDeeperThan(params_json, kMaxJsonDepth))
                return fail(ZSE_ERR_INVALID_ARG, "zse_call: params_json nests deeper than " + std::to_string(kMaxJsonDepth) + " levels");
            params = json::parse(params_json, nullptr, false);
            if (params.is_discarded()) return fail(ZSE_ERR_INVALID_ARG, "zse_call: params_json is not valid JSON: " + truncated(params_json));
        }
        json result;
        const zse_status s = zeesdr::methods().call(owner, method, params, result);
        if (s != ZSE_OK) {
            const std::string reason = zeesdr::MethodRegistry::lastRejectReason();
            if (!reason.empty()) return fail(s, reason);
            return fail(s, quoted(owner) + "/" + quoted(method) + " failed (status " + std::to_string(static_cast<int>(s)) + ")");
        }
        lastCallResult = dumpSafe(result);
        return writeOut(lastCallResult, buf, cap, needed);  // BUFFER_TOO_SMALL: it ran; the result stays kept
    });
}

zse_status zse_last_call_result(char* buf, size_t cap, size_t* needed) {
    return call("zse_last_call_result", [&] { return writeOut(lastCallResult, buf, cap, needed); });
}

zse_status zse_select_vfo(const char* vfo) {
    return call("zse_select_vfo", [&] {
        if (argBad(vfo)) return fail(ZSE_ERR_INVALID_ARG, "zse_select_vfo: vfo must be a UTF-8 string");
        switch (Engine::selectVfo(vfo)) {
            case Engine::OK: return ok();
            case Engine::ERR_UNKNOWN_VFO: return fail(ZSE_ERR_NOT_FOUND, "no VFO named " + quoted(vfo));
            case Engine::ERR_NOT_SELECTABLE:
                return fail(ZSE_ERR_REJECTED, quoted(vfo) + " belongs to a decoder, not a receiver, so it can't be selected.");
            case Engine::ERR_NOT_RUNNING: return fail(ZSE_ERR_NOT_INITIALIZED, "zse_select_vfo: the engine is not running");
        }
        return fail(ZSE_ERR_INTERNAL, "zse_select_vfo: unexpected result");
    });
}

zse_status zse_enable_instance(const char* instance, int enabled) {
    return call("zse_enable_instance", [&] {
        if (argBad(instance)) return fail(ZSE_ERR_INVALID_ARG, "zse_enable_instance: instance must be a UTF-8 string");
        switch (Engine::enableInstance(instance, enabled != 0)) {
            case Engine::OK: return ok();
            case Engine::ERR_UNKNOWN_INSTANCE: return fail(ZSE_ERR_NOT_FOUND, "no instance named " + quoted(instance));
            case Engine::ERR_NOT_RUNNING: return fail(ZSE_ERR_NOT_INITIALIZED, "zse_enable_instance: the engine is not running");
        }
        return fail(ZSE_ERR_INTERNAL, "zse_enable_instance: unexpected result");
    });
}

}  // extern "C"
