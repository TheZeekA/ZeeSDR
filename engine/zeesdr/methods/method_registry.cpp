// SPDX-License-Identifier: GPL-3.0-or-later
#include <zeesdr/methods/method_registry.h>

// Holds the methods() singleton: compiled only into zeesdr_core.dll (see engine/zeesdr/CMakeLists.txt).
#ifndef ZEESDR_BUILDING_CORE
#error "zeesdr_support must only be built into zeesdr_core (ZEESDR_BUILDING_CORE not defined)"
#endif

#include <exception>
#include <zeesdr/engine.h>

namespace zeesdr {

namespace {
thread_local std::string tlsReason;
}

void MethodRegistry::rejectReason(std::string message) { tlsReason = std::move(message); }
std::string MethodRegistry::lastRejectReason() { return tlsReason; }

bool MethodRegistry::registerMethod(const std::string& owner, const std::string& method, MethodHandler h) {
    if (owner.empty() || method.empty() || !h) return false;
    std::lock_guard<std::mutex> lk(mtx_);
    Owner& o = owners_[owner];
    if (!o.callMutex) o.callMutex = std::make_shared<std::recursive_mutex>();
    return o.methods.emplace(method, std::move(h)).second;
}

void MethodRegistry::unregisterOwner(const std::string& owner) {
    cancelEngineTasks(owner);
    std::shared_ptr<std::recursive_mutex> callMtx;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        auto it = owners_.find(owner);
        if (it == owners_.end()) return;
        callMtx = it->second.callMutex;
    }
    std::lock_guard<std::recursive_mutex> wait(*callMtx);  // an in-flight call of this owner finishes first
    std::lock_guard<std::mutex> lk(mtx_);
    auto it = owners_.find(owner);
    if (it != owners_.end() && it->second.callMutex == callMtx) owners_.erase(it);
}

bool MethodRegistry::hasOwner(const std::string& owner) const {
    std::lock_guard<std::mutex> lk(mtx_);
    return owners_.count(owner) != 0;
}

zse_status MethodRegistry::call(const std::string& owner, const std::string& method, const nlohmann::json& params,
                                nlohmann::json& result) {
    tlsReason.clear();
    result = nullptr;
    std::shared_ptr<std::recursive_mutex> callMtx;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        auto it = owners_.find(owner);
        if (it == owners_.end()) {
            tlsReason = "no module or owner named '" + owner + "' has methods";
            return ZSE_ERR_NOT_FOUND;
        }
        callMtx = it->second.callMutex;
    }
    std::lock_guard<std::recursive_mutex> serial(*callMtx);
    MethodHandler h;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        auto it = owners_.find(owner);
        if (it == owners_.end() || it->second.callMutex != callMtx) {
            tlsReason = "no module or owner named '" + owner + "' has methods";
            return ZSE_ERR_NOT_FOUND;
        }
        auto m = it->second.methods.find(method);
        if (m == it->second.methods.end()) {
            tlsReason = "'" + owner + "' has no method '" + method + "'";
            return ZSE_ERR_NOT_FOUND;
        }
        h = m->second;  // a copy: the handler may unregister its own owner
    }
    try {
        const zse_status s = h(params, result);
        if (s != ZSE_OK) result = nullptr;
        if (s == ZSE_OK) tlsReason.clear();
        return s;
    }
    catch (const std::exception& e) {
        result = nullptr;
        tlsReason = "'" + owner + "'/'" + method + "' failed: " + e.what();
        return ZSE_ERR_INTERNAL;
    }
    catch (...) {
        result = nullptr;
        tlsReason = "'" + owner + "'/'" + method + "' failed";
        return ZSE_ERR_INTERNAL;
    }
}

MethodRegistry& methods() {
    static MethodRegistry instance;
    return instance;
}

}  // namespace zeesdr
