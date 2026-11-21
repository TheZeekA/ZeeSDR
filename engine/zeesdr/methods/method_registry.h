// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <json.hpp>
#include <zeesdr/abi/zeesdr_engine.h>
#include <zeesdr/api.h>

namespace zeesdr {

// ABI v3 module methods (zse_call): JSON calls on a settings owner for structured data that is not a setting (a
// scanner's channel list, a recorder's station label). See docs/module-porting.md, "Module methods (ABI v3)".
//
// A handler gets the parsed params (null when the caller passed none) and fills `result` (null when it leaves it).
// It returns ZSE_OK or an error status; for ZSE_ERR_REJECTED it first calls rejectReason() with a plain sentence,
// which becomes zse_last_error's text. It must return within 100 ms: it signals a worker, it never waits for DSP.
// zse_call runs it with Engine::apiMutex() held.
using MethodHandler = std::function<zse_status(const nlohmann::json& params, nlohmann::json& result)>;

// Threading:
//  - call() is serialised per owner by a recursive mutex, which unregisterOwner() also takes: when unregisterOwner
//    returns, no handler of that owner is running (on another thread), so state the handlers capture may be destroyed.
//    A handler may unregister its own owner. Never call unregisterOwner while holding a lock that the owner's handler
//    takes. The map lock is never held while a handler runs.
//  - unregisterOwner also cancels the owner's pending engine tasks (cancelEngineTasks, ruling B1), so module
//    destructors call it next to settings().unregisterOwner even when they have no methods but post tasks.
class ZEESDR_API MethodRegistry {
public:
    bool registerMethod(const std::string& owner, const std::string& method, MethodHandler h);  // false if taken
    void unregisterOwner(const std::string& owner);                                            // all its methods
    // ZSE_ERR_NOT_FOUND when the owner or method is unknown (lastRejectReason() then says which); a handler that
    // throws gives ZSE_ERR_INTERNAL (lastRejectReason() carries the exception's message). A handler may return only
    // ZSE_OK, ZSE_ERR_REJECTED, ZSE_ERR_OUT_OF_RANGE, ZSE_ERR_TYPE_MISMATCH, ZSE_ERR_DEVICE or ZSE_ERR_INTERNAL; any
    // other status becomes ZSE_ERR_INTERNAL with a reason. `result` is reset to null first, and to null on an error.
    zse_status call(const std::string& owner, const std::string& method, const nlohmann::json& params,
                    nlohmann::json& result);
    bool hasOwner(const std::string& owner) const;

    // As SettingsRegistry::rejectReason: a handler's sentence for its ZSE_ERR_REJECTED. Thread-local; call() clears it
    // first and lastRejectReason() returns what the last call() on this thread left ("" when none).
    static void rejectReason(std::string message);
    static std::string lastRejectReason();

private:
    struct Owner {
        std::map<std::string, MethodHandler> methods;
        std::shared_ptr<std::recursive_mutex> callMutex;  // outlives unregisterOwner
    };
    mutable std::mutex mtx_;
    std::map<std::string, Owner> owners_;
};

ZEESDR_API MethodRegistry& methods();  // process-wide instance (lives in zeesdr_core.dll)

}  // namespace zeesdr
