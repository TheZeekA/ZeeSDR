// SPDX-License-Identifier: GPL-3.0-or-later
// The C ABI (zeesdr_engine.h): a thin, serialised, exception-safe layer over the C++ engine.
//
// Locking:
//  - apiMutex (recursive): held for the whole body of every zse_* call except zse_fft_attach, zse_last_error and
//    zse_set_event_callback. Nothing that runs under it waits for the event dispatcher thread, so a callback
//    blocked on apiMutex can never deadlock with the thread holding it.
//  - shutdownMtx: serialises zse_shutdown calls, including the dispatcher drain, which runs WITHOUT apiMutex (the
//    callback may be blocked on apiMutex at that moment; it then gets ZSE_ERR_NOT_INITIALIZED).
//  - zse_set_event_callback waits for an in-flight callback, so it must not hold apiMutex (that callback may be
//    waiting for it). EventBus has its own lock.
//  - zse_init / zse_shutdown are refused on the dispatcher thread (shutdown joins that thread).
// Events emitted by the engine while apiMutex is held are only queued (EventBus::emit never calls the callback).
#include <zeesdr/abi/zeesdr_engine.h>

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
#include <zeesdr/events/event_bus.h>
#include <zeesdr/fft/fft_ring.h>
#include <zeesdr/settings/registry.h>
#include <zeesdr/view/vfo_registry.h>

using nlohmann::json;
using zeesdr::Engine;

namespace {

enum class AbiState { Never, Running, ShutDown };

std::recursive_mutex apiMutex;
std::mutex shutdownMtx;
std::atomic<AbiState> abiState{AbiState::Never};
thread_local std::string lastError;

struct Subscriptions {
    uint64_t value = 0, schema = 0, vfo = 0, fft = 0;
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

bool validUtf8(const std::string& s) {
    size_t i = 0;
    while (i < s.size()) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        size_t len = c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xE ? 3 : (c >> 3) == 0x1E ? 4 : 0;
        if (len == 0 || i + len > s.size()) return false;
        for (size_t k = 1; k < len; k++)
            if ((static_cast<unsigned char>(s[i + k]) >> 6) != 0x2) return false;
        if (len == 2 && c < 0xC2) return false;  // overlong
        i += len;
    }
    return true;
}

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
        std::lock_guard<std::recursive_mutex> lk(apiMutex);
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

json vfoJson(const zeesdr::VfoState& v, bool selected) {
    return {{"name", v.name},       {"offsetHz", v.offsetHz},         {"bandwidthHz", v.bandwidthHz},
            {"minBw", v.minBw},     {"maxBw", v.maxBw},               {"snapInterval", v.snapInterval},
            {"reference", v.reference}, {"bandwidthLocked", v.bandwidthLocked}, {"selected", selected}};
}

// ---- Engine signals -> EventBus (handlers run on whatever thread emits; emit only queues) ----
void subscribe() {
    if (subs.active) return;
    subs.active = true;
    subs.value = zeesdr::settings().onValueChanged.subscribe([](const std::pair<std::string, std::string>& ok) {
        auto v = zeesdr::settings().get(ok.first, ok.second);
        zeesdr::events().emit(ZSE_EVT_SETTING_CHANGED, ok.first, json{{"key", ok.second}, {"value", v ? *v : json()}}.dump());
    });
    subs.schema = zeesdr::settings().onSchemaChanged.subscribe(
        [](const std::string& owner) { zeesdr::events().emit(ZSE_EVT_SCHEMA_CHANGED, owner, "{}"); });
    subs.vfo = zeesdr::vfos().onChanged.subscribe([](const std::string& name) {
        auto st = zeesdr::vfos().get(name);
        json p = st ? vfoJson(*st, zeesdr::vfos().selected() == name) : json{{"name", name}, {"removed", true}};
        zeesdr::events().emit(ZSE_EVT_VFO_CHANGED, name, p.dump());
    });
    subs.fft = zeesdr::fftRing().onGenerationChanged.subscribe(
        [](const uint32_t& gen) { zeesdr::events().emit(ZSE_EVT_FFT_RING_CHANGED, "core", json{{"generation", gen}}.dump()); });
}

void unsubscribe() {
    if (!subs.active) return;
    zeesdr::settings().onValueChanged.unsubscribe(subs.value);
    zeesdr::settings().onSchemaChanged.unsubscribe(subs.schema);
    zeesdr::vfos().onChanged.unsubscribe(subs.vfo);
    zeesdr::fftRing().onGenerationChanged.unsubscribe(subs.fft);
    subs = Subscriptions{};
}

zse_status mapSet(zeesdr::SetResult r, const std::string& owner, const std::string& key, const std::string& value) {
    const std::string where = quoted(owner) + "/" + quoted(key);
    switch (r) {
        case zeesdr::SetResult::Ok: return ok();
        case zeesdr::SetResult::UnknownOwner: return fail(ZSE_ERR_NOT_FOUND, "unknown settings owner " + quoted(owner));
        case zeesdr::SetResult::UnknownKey: return fail(ZSE_ERR_NOT_FOUND, "owner " + quoted(owner) + " has no setting " + quoted(key));
        case zeesdr::SetResult::TypeMismatch: return fail(ZSE_ERR_TYPE_MISMATCH, "value " + value + " has the wrong type for " + where);
        case zeesdr::SetResult::OutOfRange: return fail(ZSE_ERR_OUT_OF_RANGE, "value " + value + " is out of range for " + where);
        case zeesdr::SetResult::Rejected: return fail(ZSE_ERR_REJECTED, where + " rejected the value " + value);
    }
    return fail(ZSE_ERR_INTERNAL, "unexpected SetResult");
}

// Same as SDR++'s module manager menu: the config mirrors the live instances.
void saveInstances() {
    json instances = json::object();
    for (auto& [name, inst] : core::moduleManager.instances) {
        instances[name]["module"] = inst.module.info->name;
        instances[name]["enabled"] = inst.instance->isEnabled();
    }
    core::configManager.acquire();
    core::configManager.conf["moduleInstances"] = instances;
    core::configManager.release(true);
}

}  // namespace

extern "C" {

zse_status zse_init(const char* config_dir, const char* modules_dir) {
    try {
        if (zeesdr::events().onDispatcherThread())
            return fail(ZSE_ERR_INVALID_ARG, "zse_init cannot be called from the event callback");
        if (argMissing(config_dir) || argMissing(modules_dir))
            return fail(ZSE_ERR_INVALID_ARG, "zse_init: config_dir and modules_dir must not be NULL");
        std::lock_guard<std::recursive_mutex> lk(apiMutex);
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
    }
    catch (const std::exception& e) {
        return fail(ZSE_ERR_INTERNAL, std::string("zse_init: internal error: ") + e.what());
    }
}

zse_status zse_shutdown(void) {
    try {
        if (zeesdr::events().onDispatcherThread())
            return fail(ZSE_ERR_INVALID_ARG, "zse_shutdown cannot be called from the event callback: shutdown waits "
                                             "for the callback thread to finish. Call it from another thread.");
        std::lock_guard<std::mutex> sd(shutdownMtx);
        {
            std::lock_guard<std::recursive_mutex> lk(apiMutex);
            AbiState st = abiState.load();
            if (st == AbiState::Never) return fail(ZSE_ERR_NOT_INITIALIZED, "zse_shutdown: the engine is not initialised");
            if (st == AbiState::ShutDown) return ok();
            Engine::shutdown();  // its events (source stopped, schemas, VFOs) are queued and delivered below
            unsubscribe();
            abiState = AbiState::ShutDown;
        }
        zeesdr::events().stop();  // drain, then join; without apiMutex
        return ok();
    }
    catch (const std::exception& e) {
        return fail(ZSE_ERR_INTERNAL, std::string("zse_shutdown: internal error: ") + e.what());
    }
}

const char* zse_last_error(void) { return lastError.c_str(); }

zse_status zse_set_event_callback(zse_event_cb cb, void* user) {
    try {
        zeesdr::events().setCallback(cb, user);  // not under apiMutex: may wait for an in-flight callback
        return ok();
    }
    catch (const std::exception& e) {
        return fail(ZSE_ERR_INTERNAL, std::string("zse_set_event_callback: internal error: ") + e.what());
    }
}

zse_status zse_list_modules(char* buf, size_t cap, size_t* needed) {
    return call("zse_list_modules", [&] {
        std::map<std::string, json> byName;
        for (auto& [name, mod] : core::moduleManager.modules)
            byName[name] = {{"name", name}, {"loaded", true}, {"instances", json::array()}};
        core::configManager.acquire();
        json configured = core::configManager.conf["modules"];
        core::configManager.release();
        if (configured.is_array()) {
            for (auto& entry : configured) {
                if (!entry.is_string() || !validUtf8(entry.get<std::string>())) continue;
                std::string name = utf8(pathFromUtf8(entry.get<std::string>()).stem());
                if (!name.empty() && !byName.count(name))
                    byName[name] = {{"name", name}, {"loaded", false}, {"instances", json::array()}};
            }
        }
        for (auto& [inst, data] : core::moduleManager.instances) {
            std::string mod = data.module.info->name;
            if (!byName.count(mod)) byName[mod] = {{"name", mod}, {"loaded", true}, {"instances", json::array()}};
            byName[mod]["instances"].push_back(inst);
        }
        json out = json::array();
        for (auto& [name, m] : byName) out.push_back(m);
        return writeOut(out.dump(), buf, cap, needed);
    });
}

zse_status zse_create_instance(const char* module, const char* instance) {
    return call("zse_create_instance", [&] {
        if (argMissing(module) || argMissing(instance) || !*instance)
            return fail(ZSE_ERR_INVALID_ARG, "zse_create_instance: module and a non-empty instance name are required");
        auto mit = core::moduleManager.modules.find(module);
        if (mit == core::moduleManager.modules.end()) return fail(ZSE_ERR_NOT_FOUND, "module " + quoted(module) + " is not loaded");
        if (core::moduleManager.instances.count(instance))
            return fail(ZSE_ERR_INVALID_ARG, "an instance named " + quoted(instance) + " already exists");
        int maxCount = mit->second.info->maxInstances;
        if (maxCount > 0 && core::moduleManager.countModuleInstances(module) >= maxCount)
            return fail(ZSE_ERR_REJECTED, "module " + quoted(module) + " allows at most " + std::to_string(maxCount) + " instance(s)");
        if (core::moduleManager.createInstance(instance, module) != 0)
            return fail(ZSE_ERR_INTERNAL, "could not create instance " + quoted(instance) + " of " + quoted(module));
        core::moduleManager.postInit(instance);
        saveInstances();
        return ok();
    });
}

zse_status zse_delete_instance(const char* instance) {
    return call("zse_delete_instance", [&] {
        if (argMissing(instance)) return fail(ZSE_ERR_INVALID_ARG, "zse_delete_instance: instance must not be NULL");
        if (!core::moduleManager.instances.count(instance)) return fail(ZSE_ERR_NOT_FOUND, "no instance named " + quoted(instance));
        if (core::moduleManager.deleteInstance(instance) != 0)
            return fail(ZSE_ERR_INTERNAL, "could not delete instance " + quoted(instance));
        saveInstances();
        return ok();
    });
}

zse_status zse_list_sources(char* buf, size_t cap, size_t* needed) {
    return call("zse_list_sources", [&] { return writeOut(json(sigpath::sourceManager.getSourceNames()).dump(), buf, cap, needed); });
}

zse_status zse_select_source(const char* name) {
    return call("zse_select_source", [&] {
        if (argMissing(name)) return fail(ZSE_ERR_INVALID_ARG, "zse_select_source: name must not be NULL");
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

zse_status zse_tune(double hz) {
    return call("zse_tune", [&] {
        switch (Engine::tune(hz)) {
            case Engine::OK: return ok();
            case Engine::ERR_INVALID_ARG: return fail(ZSE_ERR_INVALID_ARG, "zse_tune: frequency must be a finite number >= 0 Hz");
            default: return fail(ZSE_ERR_INTERNAL, "zse_tune failed");
        }
    });
}

zse_status zse_list_owners(char* buf, size_t cap, size_t* needed) {
    return call("zse_list_owners", [&] { return writeOut(json(zeesdr::settings().owners()).dump(), buf, cap, needed); });
}

zse_status zse_get_schema(const char* owner, char* buf, size_t cap, size_t* needed) {
    return call("zse_get_schema", [&] {
        if (argMissing(owner)) return fail(ZSE_ERR_INVALID_ARG, "zse_get_schema: owner must not be NULL");
        if (!zeesdr::settings().hasOwner(owner)) return fail(ZSE_ERR_NOT_FOUND, "unknown settings owner " + quoted(owner));
        return writeOut(zeesdr::settings().schema(owner).dump(), buf, cap, needed);
    });
}

zse_status zse_get_value(const char* owner, const char* key, char* buf, size_t cap, size_t* needed) {
    return call("zse_get_value", [&] {
        if (argMissing(owner) || argMissing(key)) return fail(ZSE_ERR_INVALID_ARG, "zse_get_value: owner and key must not be NULL");
        if (!zeesdr::settings().hasOwner(owner)) return fail(ZSE_ERR_NOT_FOUND, "unknown settings owner " + quoted(owner));
        auto v = zeesdr::settings().get(owner, key);
        if (!v) return fail(ZSE_ERR_NOT_FOUND, "owner " + quoted(owner) + " has no setting " + quoted(key));
        return writeOut(v->dump(), buf, cap, needed);
    });
}

zse_status zse_set_value(const char* owner, const char* key, const char* json_value) {
    return call("zse_set_value", [&] {
        if (argMissing(owner) || argMissing(key) || argMissing(json_value))
            return fail(ZSE_ERR_INVALID_ARG, "zse_set_value: owner, key and json_value must not be NULL");
        json v = json::parse(json_value, nullptr, false);
        if (v.is_discarded()) return fail(ZSE_ERR_INVALID_ARG, "zse_set_value: json_value is not valid JSON: " + std::string(json_value));
        return mapSet(zeesdr::settings().set(owner, key, v), owner, key, v.dump());
    });
}

zse_status zse_invoke_action(const char* owner, const char* key) {
    return call("zse_invoke_action", [&] {
        if (argMissing(owner) || argMissing(key)) return fail(ZSE_ERR_INVALID_ARG, "zse_invoke_action: owner and key must not be NULL");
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
        return writeOut(out.dump(), buf, cap, needed);
    });
}

zse_status zse_vfo_set_offset(const char* vfo, double hz) {
    return call("zse_vfo_set_offset", [&] {
        if (argMissing(vfo) || !std::isfinite(hz)) return fail(ZSE_ERR_INVALID_ARG, "zse_vfo_set_offset: a VFO name and a finite offset are required");
        if (!zeesdr::vfos().get(vfo)) return fail(ZSE_ERR_NOT_FOUND, "no VFO named " + quoted(vfo));
        zeesdr::vfos().setOffset(vfo, hz);
        return ok();
    });
}

zse_status zse_vfo_set_bandwidth(const char* vfo, double hz) {
    return call("zse_vfo_set_bandwidth", [&] {
        if (argMissing(vfo) || !std::isfinite(hz) || hz <= 0)
            return fail(ZSE_ERR_INVALID_ARG, "zse_vfo_set_bandwidth: a VFO name and a finite bandwidth > 0 are required");
        auto st = zeesdr::vfos().get(vfo);
        if (!st) return fail(ZSE_ERR_NOT_FOUND, "no VFO named " + quoted(vfo));
        if (st->bandwidthLocked) return fail(ZSE_ERR_REJECTED, "the bandwidth of VFO " + quoted(vfo) + " is fixed by its decoder");
        zeesdr::vfos().setBandwidth(vfo, hz);  // clamped to [minBw, maxBw]
        return ok();
    });
}

zse_status zse_fft_attach(const zse_fft_ring** out) {
    // No apiMutex: the renderer may attach from any thread at any time; the ring is never freed.
    if (out == nullptr) return fail(ZSE_ERR_INVALID_ARG, "zse_fft_attach: out must not be NULL");
    if (abiState.load() != AbiState::Running) return fail(ZSE_ERR_NOT_INITIALIZED, "zse_fft_attach: the engine is not running");
    *out = zeesdr::fftRing().header();
    return ok();
}

}  // extern "C"
