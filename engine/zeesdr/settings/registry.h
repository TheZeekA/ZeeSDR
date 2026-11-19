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

enum class SetResult { Ok, UnknownOwner, UnknownKey, TypeMismatch, OutOfRange, Rejected, ReadOnly };  // ReadOnly appended

// Keys of one owner whose visibility flipped in one registry operation, with their new visibility.
struct VisibilityChange {
    std::string owner;
    std::map<std::string, bool> visible;  // flipped keys only
};

class VisibleWhen;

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
//  - Read-only descriptors (telemetry readouts) are schema only: their value is always null (set() returns ReadOnly
//    without calling the handler, setFromModule and replaceDescriptors leave it null).
// Visibility (engine-evaluated visibleWhen):
//  - Each entry's visibleWhen is parsed once (registerOwner/replaceDescriptors) and evaluated against the owner's
//    own values plus the context variables "@source" (selected source name, "" when none) and "@tier" ("simple" or
//    "advanced"), which start as "" and "simple". An empty expression, or one that does not parse, is visible.
//  - visible() and the schema's "visible" reflect visibleWhen only (tier filtering is the shell's business).
//  - Re-evaluated after set, setFromModule, replaceDescriptors (its owner) and setContext (every owner).
//    registerOwner computes the initial state without an event. onVisibilityChanged carries only the keys whose
//    visibility flipped (keys a replaceDescriptors added or removed are not reported; the schema carries them).
//  - onVisibilityChanged is emitted after the registry lock is released and after the onValueChanged /
//    onSchemaChanged of the operation that caused it. Changes made inside a set() handler on the same thread (e.g.
//    the handler calls setContext) are held back until that set() has emitted its onValueChanged.
//  - The registry lock is a leaf: the registry never calls a handler, a signal or any other component while holding
//    it, so setContext may be called with other locks held (engine, source, config locks).
class ZEESDR_API SettingsRegistry {
public:
    using ChangeHandler = std::function<bool(const std::string& key, nlohmann::json& value)>;  // false = Rejected; may rewrite value (coercion)

    SettingsRegistry() = default;

    // False (nothing changes) if `owner` is already registered.
    bool registerOwner(const std::string& owner, std::vector<SettingDescriptor> descs, ChangeHandler onChange);
    void unregisterOwner(const std::string& owner);
    // Fires onSchemaChanged (no onValueChanged). Each key keeps its current value if that still validates, else gets its
    // default. `values` overrides both for the keys it names (when the value validates): the module's actual state of
    // keys it adds, so the schema never shows a default before the real value. Read-only keys stay null.
    void replaceDescriptors(const std::string& owner, std::vector<SettingDescriptor> descs,
                            const std::map<std::string, nlohmann::json>& values = {});
    nlohmann::json schema(const std::string& owner) const;  // {"owner":..,"settings":[...]} incl. current values
    std::vector<SettingDescriptor> descriptors(const std::string& owner) const;  // empty for an unknown owner
    bool hasOwner(const std::string& owner) const;
    std::optional<nlohmann::json> get(const std::string& owner, const std::string& key) const;
    SetResult set(const std::string& owner, const std::string& key, const nlohmann::json& value);
    void setFromModule(const std::string& owner, const std::string& key, const nlohmann::json& value);  // no handler call
    std::vector<std::string> owners() const;

    // ZeeSDR 1d: a ChangeHandler that returns false may first call rejectReason() with a plain-language sentence
    // saying why ("Stop the radio before changing the server."). The set() that called the handler then returns
    // Rejected, and lastRejectReason() on the same thread returns that sentence until the next set() on this thread
    // ("" when the handler gave none, or set() did not end in the handler's rejection). Thread-local; nested set()
    // calls made by a handler keep their reasons apart. The C ABI uses it as zse_last_error's text.
    static void rejectReason(std::string message);
    static std::string lastRejectReason();

    void setContext(const std::string& var, nlohmann::json value);  // "@source" | "@tier"; re-evaluates every owner
    std::optional<bool> visible(const std::string& owner, const std::string& key) const;  // nullopt: unknown owner/key

    Signal<std::pair<std::string, std::string>> onValueChanged;  // (owner, key)
    Signal<std::string> onSchemaChanged;
    Signal<VisibilityChange> onVisibilityChanged;

private:
    struct Entry {
        SettingDescriptor desc;
        nlohmann::json value;
        std::shared_ptr<const VisibleWhen> expr;  // parsed visibleWhen; null = always visible (empty or unparseable)
        bool visible = true;
    };
    struct Owner {
        std::vector<Entry> entries;
        ChangeHandler handler;
        std::shared_ptr<std::recursive_mutex> applyMutex;  // outlives unregisterOwner
    };
    static Entry makeEntry(SettingDescriptor d, nlohmann::json value);
    // set() without its emissions; fills `flips` with the keys of `owner` whose visibility flipped.
    SetResult setImpl(const std::string& owner, const std::string& key, const nlohmann::json& value,
                      std::map<std::string, bool>& flips);
    // Under mtx_: re-evaluates every entry of `o`; returns the keys that flipped (new visibility) and updates them.
    std::map<std::string, bool> evaluateLocked(Owner& o) const;
    // Emits the changes now, or after the outermost set() on this thread has emitted its onValueChanged.
    void emitVisibility(std::vector<VisibilityChange> changes);

    mutable std::recursive_mutex mtx_;
    std::map<std::string, Owner> owners_;
    std::map<std::string, nlohmann::json> context_{{"@source", ""}, {"@tier", "simple"}};  // guarded by mtx_
};

ZEESDR_API SettingsRegistry& settings();  // process-wide instance

// ABI v3, SettingType::Folder: why `path` is not an acceptable folder value, or "" if it is. The full rule list is in
// docs/module-porting.md ("Folder settings"); the shell mirrors it. "" is accepted and means "unset" (the module uses
// its default folder). The registry refuses any other failing string with SetResult::OutOfRange, and lint checks a
// folder setting's default with it. Pure; does not touch the file system.
inline constexpr size_t kMaxFolderPathBytes = 1024;
ZEESDR_API std::string folderPathProblem(const std::string& path);

} // namespace zeesdr
