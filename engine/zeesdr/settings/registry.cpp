// SPDX-License-Identifier: GPL-3.0-or-later
#include <zeesdr/settings/registry.h>

// zeesdr_support (this TU holds the settings() singleton) must only be compiled into zeesdr_core.dll; a second
// copy in another binary would give it its own registry. See engine/zeesdr/CMakeLists.txt.
#ifndef ZEESDR_BUILDING_CORE
#error "zeesdr_support must only be built into zeesdr_core (ZEESDR_BUILDING_CORE not defined)"
#endif

#include <cctype>
#include <cstring>
#include <utils/flog.h>
#include <cmath>
#include <map>
#include <variant>
#include <zeesdr/settings/visible_when.h>

namespace zeesdr {

namespace {

const char* typeName(SettingType t) {
    switch (t) {
        case SettingType::Bool: return "bool";
        case SettingType::Int: return "int";
        case SettingType::Float: return "float";
        case SettingType::Enum: return "enum";
        case SettingType::Frequency: return "frequency";
        case SettingType::String: return "string";
        case SettingType::File: return "file";
        case SettingType::Action: return "action";
        case SettingType::Color: return "color";
        case SettingType::Folder: return "folder";
    }
    return "unknown";
}

// Strict UTF-8 (RFC 3629), as the C ABI checks its string arguments.
bool validUtf8(const std::string& s) {
    size_t i = 0;
    while (i < s.size()) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        size_t len;
        unsigned char lo = 0x80, hi = 0xBF;
        if (c < 0x80) len = 1;
        else if (c >= 0xC2 && c <= 0xDF) len = 2;
        else if (c >= 0xE0 && c <= 0xEF) {
            len = 3;
            if (c == 0xE0) lo = 0xA0;
            if (c == 0xED) hi = 0x9F;
        }
        else if (c >= 0xF0 && c <= 0xF4) {
            len = 4;
            if (c == 0xF0) lo = 0x90;
            if (c == 0xF4) hi = 0x8F;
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

bool isIntegral(const nlohmann::json& v) {
    if (v.is_number_integer()) return true;
    if (v.is_number_float()) {
        double d = v.get<double>();
        return std::isfinite(d) && d == std::floor(d);
    }
    return false;
}

bool isHexColor(const std::string& s) {
    if (s.size() != 7 || s[0] != '#') return false;
    for (size_t i = 1; i < 7; i++)
        if (!std::isxdigit(static_cast<unsigned char>(s[i]))) return false;
    return true;
}

// Returns Ok, TypeMismatch or OutOfRange.
SetResult validate(const SettingDescriptor& d, const nlohmann::json& v) {
    switch (d.type) {
        case SettingType::Bool:
            return v.is_boolean() ? SetResult::Ok : SetResult::TypeMismatch;
        case SettingType::Int:
        case SettingType::Frequency:
        case SettingType::Float: {
            if (!v.is_number()) return SetResult::TypeMismatch;
            if (d.type != SettingType::Float && !isIntegral(v)) return SetResult::TypeMismatch;
            double x = v.get<double>();
            if (!std::isfinite(x)) return SetResult::OutOfRange;
            if (d.min != d.max && (x < d.min || x > d.max)) return SetResult::OutOfRange;
            return SetResult::Ok;
        }
        case SettingType::Enum: {
            if (!v.is_string()) return SetResult::TypeMismatch;
            for (auto& o : d.options)
                if (o.value == v.get<std::string>()) return SetResult::Ok;
            return SetResult::OutOfRange;
        }
        case SettingType::String:
        case SettingType::File:
            return v.is_string() ? SetResult::Ok : SetResult::TypeMismatch;
        case SettingType::Color:
            if (!v.is_string()) return SetResult::TypeMismatch;
            return isHexColor(v.get<std::string>()) ? SetResult::Ok : SetResult::OutOfRange;
        case SettingType::Folder:
            if (!v.is_string()) return SetResult::TypeMismatch;
            return folderPathProblem(v.get<std::string>()).empty() ? SetResult::Ok : SetResult::OutOfRange;
        case SettingType::Action:
            return SetResult::Ok;
    }
    return SetResult::TypeMismatch;
}

nlohmann::json describe(const SettingDescriptor& d, const nlohmann::json& value, bool visible) {
    nlohmann::json o;
    o["key"] = d.key;
    o["group"] = d.group;
    o["label"] = d.label;
    o["unit"] = d.unit;
    o["type"] = typeName(d.type);
    o["min"] = d.min;
    o["max"] = d.max;
    o["step"] = d.step;
    nlohmann::json opts = nlohmann::json::array();
    for (auto& e : d.options) opts.push_back({{"value", e.value}, {"label", e.label}, {"help", e.help}});
    o["options"] = opts;
    o["default"] = d.defaultValue;
    o["value"] = d.readOnly ? nlohmann::json() : value;
    o["tier"] = d.tier == Tier::Simple ? "simple" : "advanced";
    o["visibleWhen"] = d.visibleWhen;
    o["visible"] = visible;
    o["readOnly"] = d.readOnly;
    if (d.type == SettingType::File) o["fileExtensions"] = d.fileExtensions;
    o["help"] = {{"short", d.help.shortText},
                 {"detail", d.help.detail},
                 {"effect", d.help.effect},
                 {"whenToChange", d.help.whenToChange}};
    o["related"] = d.related;
    return o;
}

// Visibility changes made on this thread while one of its set() calls is in progress (per registry), held back until
// the outermost set() has emitted its onValueChanged.
struct DeferredVisibility {
    int depth = 0;
    std::vector<VisibilityChange> pending;
};
thread_local std::map<const SettingsRegistry*, DeferredVisibility> tlsDeferred;

// rejectReason(): the reason given by the handler running on this thread, and the reason of this thread's last set().
thread_local std::string tlsHandlerReason;
thread_local std::string tlsLastReject;

}  // namespace

std::string folderPathProblem(const std::string& path) {
    if (path.empty()) return "";  // unset: the module uses its default folder
    if (path.size() > kMaxFolderPathBytes) return "it is longer than 1024 bytes";
    if (!validUtf8(path)) return "it is not valid UTF-8";
    for (size_t i = 0; i < path.size(); i++) {
        const unsigned char c = static_cast<unsigned char>(path[i]);
        if (c < 0x20) return c == 0 ? "it contains a NUL character" : "it contains a control character";
        if (std::strchr("<>\"|?*", static_cast<int>(c)) != nullptr) return std::string("it contains the character ") + path[i];
        if (c == ':' && i != 1) return "it contains ':' after the drive letter";
    }
    // ^[A-Za-z]:\ -- a local drive path. UNC (\\server\share) and \\?\ paths are refused in 3a (ruling I3).
    if (path.size() < 3 || !std::isalpha(static_cast<unsigned char>(path[0])) || static_cast<unsigned char>(path[0]) > 0x7F ||
        path[1] != ':' || path[2] != '\\')
        return "it is not a full path on a drive, such as C:\\Recordings";
    size_t start = 3;
    while (start < path.size()) {
        size_t end = path.find_first_of("\\/", start);
        if (end == std::string::npos) end = path.size();
        const std::string seg = path.substr(start, end - start);
        start = end + 1;
        if (seg.empty()) continue;  // "C:\a\\b" and a trailing separator: Windows ignores them
        if (seg == "..") return "it contains a \"..\" segment";
        if (seg.back() == ' ' || seg.back() == '.') return "a folder name in it ends with a space or a dot";
        // Reserved device names, also with an extension ("NUL.txt"), compared without case
        std::string base = seg.substr(0, seg.find('.'));
        // Windows trims spaces before the extension, so "NUL .txt" is NUL too (shell review)
        while (!base.empty() && base.back() == ' ') base.pop_back();
        // Case folded for ASCII letters only, as the shell does (review M6)
        std::string upper = base;
        for (char& ch : upper)
            if (ch >= 'a' && ch <= 'z') ch = static_cast<char>(ch - 'a' + 'A');
        // COM1-9 / LPT1-9, and with the superscript digits Windows also reserves: U+00B9, U+00B2, U+00B3 (review M6)
        const bool comLpt = upper.compare(0, 3, "COM") == 0 || upper.compare(0, 3, "LPT") == 0;
        const std::string digit = upper.size() > 3 ? upper.substr(3) : std::string();
        const bool numbered = comLpt && ((digit.size() == 1 && digit[0] >= '1' && digit[0] <= '9') || digit == "\xC2\xB9" ||
                                         digit == "\xC2\xB2" || digit == "\xC2\xB3");
        if (upper == "CON" || upper == "PRN" || upper == "AUX" || upper == "NUL" || upper == "CONIN$" || upper == "CONOUT$" ||
            numbered)
            return "it contains the reserved Windows name " + base;  // the trimmed name, as typed (review M6)
    }
    return "";
}

void SettingsRegistry::rejectReason(std::string message) { tlsHandlerReason = std::move(message); }
std::string SettingsRegistry::lastRejectReason() { return tlsLastReject; }

SettingsRegistry::Entry SettingsRegistry::makeEntry(SettingDescriptor d, nlohmann::json value) {
    Entry e;
    if (!d.visibleWhen.empty()) {
        auto parsed = VisibleWhen::parse(d.visibleWhen);
        // An expression that does not parse stays visible (lint fails the build for it; never hide by accident)
        if (auto* vw = std::get_if<VisibleWhen>(&parsed)) e.expr = std::make_shared<const VisibleWhen>(std::move(*vw));
    }
    e.value = d.readOnly ? nlohmann::json() : std::move(value);
    e.desc = std::move(d);
    return e;
}

std::map<std::string, bool> SettingsRegistry::evaluateLocked(Owner& o) const {
    std::map<std::string, bool> flips;
    VisibleWhenContext ctx;
    ctx.lookup = [&](std::string_view id) -> std::optional<nlohmann::json> {
        if (!id.empty() && id[0] == '@') {
            auto it = context_.find(std::string(id));
            if (it == context_.end()) return std::nullopt;
            return it->second;
        }
        for (const auto& e : o.entries)
            if (e.desc.key == id) return e.value;
        return std::nullopt;
    };
    for (auto& e : o.entries) {
        const bool now = e.expr ? e.expr->evaluate(ctx) : true;
        if (now != e.visible) {
            e.visible = now;
            flips[e.desc.key] = now;
        }
    }
    return flips;
}

void SettingsRegistry::emitVisibility(std::vector<VisibilityChange> changes) {
    if (changes.empty()) return;
    auto it = tlsDeferred.find(this);
    if (it != tlsDeferred.end() && it->second.depth > 0) {
        for (auto& c : changes) it->second.pending.push_back(std::move(c));
        return;
    }
    for (const auto& c : changes) onVisibilityChanged.emit(c);
}

bool SettingsRegistry::registerOwner(const std::string& owner, std::vector<SettingDescriptor> descs,
                                     ChangeHandler onChange) {
    {
        std::lock_guard<std::recursive_mutex> lk(mtx_);
        if (owners_.count(owner)) {
            flog::error("Settings owner '{0}' is already registered; refusing a second registration", owner);
            return false;
        }
        Owner o;
        o.handler = std::move(onChange);
        o.applyMutex = std::make_shared<std::recursive_mutex>();
        for (auto& d : descs) {
            nlohmann::json def = d.defaultValue;
            o.entries.push_back(makeEntry(std::move(d), std::move(def)));
        }
        evaluateLocked(o);  // initial state: no event, the schema carries it
        owners_[owner] = std::move(o);
    }
    onSchemaChanged.emit(owner);
    return true;
}

void SettingsRegistry::unregisterOwner(const std::string& owner) {
    std::shared_ptr<std::recursive_mutex> apply;
    {
        std::lock_guard<std::recursive_mutex> lk(mtx_);
        auto it = owners_.find(owner);
        if (it == owners_.end()) return;
        apply = it->second.applyMutex;
    }
    // Wait for an in-flight handler of this owner (it may capture state the caller is about to destroy). The map
    // lock is not held while waiting. Recursive, so a handler may unregister its own owner.
    std::lock_guard<std::recursive_mutex> applyLk(*apply);
    std::lock_guard<std::recursive_mutex> lk(mtx_);
    auto it = owners_.find(owner);
    if (it != owners_.end() && it->second.applyMutex == apply) owners_.erase(it);
}

void SettingsRegistry::replaceDescriptors(const std::string& owner, std::vector<SettingDescriptor> descs,
                                          const std::map<std::string, nlohmann::json>& values) {
    std::map<std::string, bool> flips;
    {
        std::lock_guard<std::recursive_mutex> lk(mtx_);
        auto it = owners_.find(owner);
        if (it == owners_.end()) return;
        std::vector<Entry> fresh;
        std::map<std::string, bool> before;  // visibility of the keys that existed before
        for (const auto& old : it->second.entries) before[old.desc.key] = old.visible;
        for (auto& d : descs) {
            nlohmann::json val = d.defaultValue;
            auto given = values.find(d.key);
            if (given != values.end() && validate(d, given->second) == SetResult::Ok) {
                val = given->second;  // the caller's actual value
            }
            else {
                for (auto& old : it->second.entries) {  // keep current value if still valid
                    if (old.desc.key == d.key && validate(d, old.value) == SetResult::Ok) {
                        val = old.value;
                        break;
                    }
                }
            }
            fresh.push_back(makeEntry(std::move(d), std::move(val)));
        }
        it->second.entries = std::move(fresh);
        evaluateLocked(it->second);
        // Report only keys that still exist and whose visibility differs from before (new keys: the schema has them)
        for (const auto& e : it->second.entries) {
            auto b = before.find(e.desc.key);
            if (b != before.end() && b->second != e.visible) flips[e.desc.key] = e.visible;
        }
    }
    onSchemaChanged.emit(owner);
    if (!flips.empty()) emitVisibility({VisibilityChange{owner, std::move(flips)}});
}

std::vector<SettingDescriptor> SettingsRegistry::descriptors(const std::string& owner) const {
    std::lock_guard<std::recursive_mutex> lk(mtx_);
    std::vector<SettingDescriptor> out;
    auto it = owners_.find(owner);
    if (it == owners_.end()) return out;
    for (auto& e : it->second.entries) out.push_back(e.desc);
    return out;
}

bool SettingsRegistry::hasOwner(const std::string& owner) const {
    std::lock_guard<std::recursive_mutex> lk(mtx_);
    return owners_.count(owner) != 0;
}

nlohmann::json SettingsRegistry::schema(const std::string& owner) const {
    std::lock_guard<std::recursive_mutex> lk(mtx_);
    nlohmann::json out;
    out["owner"] = owner;
    out["settings"] = nlohmann::json::array();
    auto it = owners_.find(owner);
    if (it == owners_.end()) return out;
    for (auto& e : it->second.entries) out["settings"].push_back(describe(e.desc, e.value, e.visible));
    return out;
}

std::optional<nlohmann::json> SettingsRegistry::get(const std::string& owner, const std::string& key) const {
    std::lock_guard<std::recursive_mutex> lk(mtx_);
    auto it = owners_.find(owner);
    if (it == owners_.end()) return std::nullopt;
    for (auto& e : it->second.entries)
        if (e.desc.key == key) return e.value;
    return std::nullopt;
}

std::optional<bool> SettingsRegistry::visible(const std::string& owner, const std::string& key) const {
    std::lock_guard<std::recursive_mutex> lk(mtx_);
    auto it = owners_.find(owner);
    if (it == owners_.end()) return std::nullopt;
    for (auto& e : it->second.entries)
        if (e.desc.key == key) return e.visible;
    return std::nullopt;
}

SetResult SettingsRegistry::set(const std::string& owner, const std::string& key, const nlohmann::json& value) {
    // While this set() runs, visibility changes on this thread (the handler calling setContext or setFromModule) are
    // held back, so none of them overtakes this set's onValueChanged. The outermost set() on the thread delivers
    // them when it returns, also when it fails or a handler throws.
    struct DeferScope {
        SettingsRegistry* reg;
        explicit DeferScope(SettingsRegistry* r) : reg(r) { tlsDeferred[reg].depth++; }
        ~DeferScope() {
            auto it = tlsDeferred.find(reg);
            if (it == tlsDeferred.end() || --it->second.depth > 0) return;
            std::vector<VisibilityChange> pending = std::move(it->second.pending);
            tlsDeferred.erase(it);
            for (const auto& c : pending) {
                try {
                    reg->onVisibilityChanged.emit(c);
                }
                catch (...) {
                    flog::error("Settings: a visibility observer threw for owner '{0}'", c.owner);
                }
            }
        }
    } scope(this);

    std::map<std::string, bool> flips;
    const SetResult r = setImpl(owner, key, value, flips);
    if (r == SetResult::Ok) onValueChanged.emit({owner, key});
    if (!flips.empty()) emitVisibility({VisibilityChange{owner, std::move(flips)}});  // deferred: scope delivers it
    return r;
}

SetResult SettingsRegistry::setImpl(const std::string& owner, const std::string& key, const nlohmann::json& value,
                                    std::map<std::string, bool>& flips) {
    tlsLastReject.clear();
    std::shared_ptr<std::recursive_mutex> apply;
    {
        std::lock_guard<std::recursive_mutex> lk(mtx_);
        auto it = owners_.find(owner);
        if (it == owners_.end()) return SetResult::UnknownOwner;
        apply = it->second.applyMutex;
    }
    // Serialise validate -> handler -> store per owner. The map lock is never held while waiting here.
    std::lock_guard<std::recursive_mutex> applyLk(*apply);
    ChangeHandler handler;
    {
        std::lock_guard<std::recursive_mutex> lk(mtx_);
        auto it = owners_.find(owner);
        if (it == owners_.end() || it->second.applyMutex != apply) return SetResult::UnknownOwner;  // unregistered/replaced while waiting
        const Entry* found = nullptr;
        for (auto& e : it->second.entries)
            if (e.desc.key == key) { found = &e; break; }
        if (!found) return SetResult::UnknownKey;
        if (found->desc.readOnly) return SetResult::ReadOnly;
        SetResult v = validate(found->desc, value);
        if (v != SetResult::Ok) return v;
        handler = it->second.handler;
    }
    nlohmann::json coerced = value;  // the handler may rewrite it
    if (handler) {
        // A handler may call set() itself: keep the reason of an enclosing handler apart from this one's
        std::string enclosing = std::exchange(tlsHandlerReason, std::string());
        const bool accepted = handler(key, coerced);
        std::string mine = std::exchange(tlsHandlerReason, std::move(enclosing));
        tlsLastReject = accepted ? std::string() : std::move(mine);
        if (!accepted) return SetResult::Rejected;
    }
    const bool wasCoerced = coerced != value;
    {
        std::lock_guard<std::recursive_mutex> lk(mtx_);
        auto it = owners_.find(owner);
        if (it == owners_.end() || it->second.applyMutex != apply) return SetResult::UnknownOwner;  // unregistered (and maybe re-registered) by the handler
        bool stored = false;
        for (auto& e : it->second.entries)
            if (e.desc.key == key) {
                if (e.desc.readOnly) return SetResult::ReadOnly;  // the handler replaced the descriptors
                if (wasCoerced && validate(e.desc, coerced) != SetResult::Ok) return SetResult::Rejected;  // bad coercion
                e.value = coerced;
                stored = true;
                break;
            }
        if (!stored) return SetResult::UnknownKey;
        flips = evaluateLocked(it->second);
    }
    return SetResult::Ok;
}

void SettingsRegistry::setFromModule(const std::string& owner, const std::string& key, const nlohmann::json& value) {
    std::map<std::string, bool> flips;
    {
        std::lock_guard<std::recursive_mutex> lk(mtx_);
        auto it = owners_.find(owner);
        if (it == owners_.end()) return;
        bool stored = false;
        for (auto& e : it->second.entries)
            if (e.desc.key == key) {
                if (e.desc.readOnly) return;  // a readout's value travels as telemetry, never in the registry
                e.value = value;
                stored = true;
                break;
            }
        if (!stored) return;
        flips = evaluateLocked(it->second);
    }
    onValueChanged.emit({owner, key});
    if (!flips.empty()) emitVisibility({VisibilityChange{owner, std::move(flips)}});
}

void SettingsRegistry::setContext(const std::string& var, nlohmann::json value) {
    std::vector<VisibilityChange> changes;
    {
        std::lock_guard<std::recursive_mutex> lk(mtx_);
        nlohmann::json& slot = context_[var];
        if (slot == value) return;
        slot = std::move(value);
        for (auto& [name, o] : owners_) {
            auto flips = evaluateLocked(o);
            if (!flips.empty()) changes.push_back({name, std::move(flips)});
        }
    }
    emitVisibility(std::move(changes));
}

std::vector<std::string> SettingsRegistry::owners() const {
    std::lock_guard<std::recursive_mutex> lk(mtx_);
    std::vector<std::string> out;
    for (auto& [name, o] : owners_) out.push_back(name);
    return out;
}

SettingsRegistry& settings() {
    static SettingsRegistry instance;
    return instance;
}

}  // namespace zeesdr
