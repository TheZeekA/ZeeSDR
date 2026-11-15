// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include <json.hpp>
#include <zeesdr/api.h>
#include <zeesdr/events/signal.h>
#include <zeesdr/settings/descriptor.h>

namespace zeesdr {

enum class SetResult { Ok, UnknownOwner, UnknownKey, TypeMismatch, OutOfRange, Rejected };

// Threading and semantics:
//  - set() is serialised per owner (validate -> handler -> store) by a per-owner recursive applyMutex, so concurrent
//    set() calls cannot interleave handler/store order; a handler may call set() on the same owner from its thread.
//    The registry map lock is never held while the handler runs or while waiting for applyMutex.
//  - During the handler, get() still returns the OLD value; the value is stored only if the handler returns true.
//  - The handler receives `value` by non-const reference and may rewrite it (snap to a device table, clamp, round).
//    set() then re-validates the rewritten value against the descriptor: if it no longer validates, set() returns
//    Rejected and nothing is stored. The coerced value is what is stored and what onValueChanged observers read.
//  - onValueChanged is emitted after all locks are released.
//  - unregisterOwner blocks until in-flight handlers of that owner return; never call it while holding a lock that
//    the owner's handler takes. A handler may unregister its own owner (recursive mutex). The in-flight set() then
//    returns UnknownOwner (value not stored); a set() that was waiting or starts later also returns UnknownOwner
//    without calling the handler. So handler-captured state may be destroyed right after unregisterOwner returns.
//  - setFromModule() represents the module's own authoritative state: it does NOT take applyMutex (module worker
//    threads must never block on a UI handler), does NOT validate, and does not call the handler. Unknown owner/key
//    is silently ignored. It stores under the map lock only, then emits onValueChanged.
//  - Numeric types: min == max means unbounded.
//  - registerOwner registers an owner name once: while the name is registered, a second registerOwner is refused
//    (returns false, logs, changes nothing, emits nothing), so a module instance can never take over another
//    owner's settings. Only a caller whose registerOwner returned true may unregisterOwner that name (a module whose
//    registration was refused must not unregister the other owner's). A successful registerOwner emits
//    onSchemaChanged.
//  - A handler must not set() on a DIFFERENT owner: per-owner locks could then deadlock (ABBA). Same-owner is fine.
//  - If a handler unregisters its own owner and registers the name again, its set() returns UnknownOwner and stores
//    nothing in the new registration (outside a handler, unregisterOwner waits for in-flight sets anyway).
class ZEESDR_API SettingsRegistry {
public:
    using ChangeHandler = std::function<bool(const std::string& key, nlohmann::json& value)>;  // false = Rejected; may rewrite value (coercion)

    SettingsRegistry() = default;

    // False (nothing changes) if `owner` is already registered.
    bool registerOwner(const std::string& owner, std::vector<SettingDescriptor> descs, ChangeHandler onChange);
    void unregisterOwner(const std::string& owner);
    void replaceDescriptors(const std::string& owner, std::vector<SettingDescriptor> descs);  // fires onSchemaChanged
    nlohmann::json schema(const std::string& owner) const;  // {"owner":..,"settings":[...]} incl. current values
    std::vector<SettingDescriptor> descriptors(const std::string& owner) const;  // empty for an unknown owner
    bool hasOwner(const std::string& owner) const;
    std::optional<nlohmann::json> get(const std::string& owner, const std::string& key) const;
    SetResult set(const std::string& owner, const std::string& key, const nlohmann::json& value);
    void setFromModule(const std::string& owner, const std::string& key, const nlohmann::json& value);  // no handler call
    std::vector<std::string> owners() const;

    Signal<std::pair<std::string, std::string>> onValueChanged;  // (owner, key)
    Signal<std::string> onSchemaChanged;

private:
    struct Entry {
        SettingDescriptor desc;
        nlohmann::json value;
    };
    struct Owner {
        std::vector<Entry> entries;
        ChangeHandler handler;
        std::shared_ptr<std::recursive_mutex> applyMutex;  // outlives unregisterOwner
    };
    mutable std::recursive_mutex mtx_;
    std::map<std::string, Owner> owners_;
};

ZEESDR_API SettingsRegistry& settings();  // process-wide instance

} // namespace zeesdr
