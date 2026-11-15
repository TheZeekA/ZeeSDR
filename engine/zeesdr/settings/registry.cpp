// SPDX-License-Identifier: GPL-3.0-or-later
#include <zeesdr/settings/registry.h>

// zeesdr_support (this TU holds the settings() singleton) must only be compiled into zeesdr_core.dll; a second
// copy in another binary would give it its own registry. See engine/zeesdr/CMakeLists.txt.
#ifndef ZEESDR_BUILDING_CORE
#error "zeesdr_support must only be built into zeesdr_core (ZEESDR_BUILDING_CORE not defined)"
#endif

#include <cctype>
#include <utils/flog.h>
#include <cmath>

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
    }
    return "unknown";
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
        case SettingType::Action:
            return SetResult::Ok;
    }
    return SetResult::TypeMismatch;
}

nlohmann::json describe(const SettingDescriptor& d, const nlohmann::json& value) {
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
    o["value"] = value;
    o["tier"] = d.tier == Tier::Simple ? "simple" : "advanced";
    o["visibleWhen"] = d.visibleWhen;
    o["help"] = {{"short", d.help.shortText},
                 {"detail", d.help.detail},
                 {"effect", d.help.effect},
                 {"whenToChange", d.help.whenToChange}};
    o["related"] = d.related;
    return o;
}

}  // namespace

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
            o.entries.push_back({std::move(d), std::move(def)});
        }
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

void SettingsRegistry::replaceDescriptors(const std::string& owner, std::vector<SettingDescriptor> descs) {
    {
        std::lock_guard<std::recursive_mutex> lk(mtx_);
        auto it = owners_.find(owner);
        if (it == owners_.end()) return;
        std::vector<Entry> fresh;
        for (auto& d : descs) {
            nlohmann::json val = d.defaultValue;
            for (auto& old : it->second.entries) {  // keep current value if still valid
                if (old.desc.key == d.key && validate(d, old.value) == SetResult::Ok) {
                    val = old.value;
                    break;
                }
            }
            fresh.push_back({std::move(d), std::move(val)});
        }
        it->second.entries = std::move(fresh);
    }
    onSchemaChanged.emit(owner);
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
    for (auto& e : it->second.entries) out["settings"].push_back(describe(e.desc, e.value));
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

SetResult SettingsRegistry::set(const std::string& owner, const std::string& key, const nlohmann::json& value) {
    std::shared_ptr<std::recursive_mutex> apply;
    {
        std::lock_guard<std::recursive_mutex> lk(mtx_);
        auto it = owners_.find(owner);
        if (it == owners_.end()) return SetResult::UnknownOwner;
        apply = it->second.applyMutex;
    }
    {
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
            SetResult v = validate(found->desc, value);
            if (v != SetResult::Ok) return v;
            handler = it->second.handler;
        }
        nlohmann::json coerced = value;  // the handler may rewrite it
        if (handler && !handler(key, coerced)) return SetResult::Rejected;
        const bool wasCoerced = coerced != value;
        {
            std::lock_guard<std::recursive_mutex> lk(mtx_);
            auto it = owners_.find(owner);
            if (it == owners_.end() || it->second.applyMutex != apply) return SetResult::UnknownOwner;  // unregistered (and maybe re-registered) by the handler
            bool stored = false;
            for (auto& e : it->second.entries)
                if (e.desc.key == key) {
                    if (wasCoerced && validate(e.desc, coerced) != SetResult::Ok) return SetResult::Rejected;  // bad coercion
                    e.value = coerced;
                    stored = true;
                    break;
                }
            if (!stored) return SetResult::UnknownKey;
        }
    }
    onValueChanged.emit({owner, key});
    return SetResult::Ok;
}

void SettingsRegistry::setFromModule(const std::string& owner, const std::string& key, const nlohmann::json& value) {
    {
        std::lock_guard<std::recursive_mutex> lk(mtx_);
        auto it = owners_.find(owner);
        if (it == owners_.end()) return;
        bool stored = false;
        for (auto& e : it->second.entries)
            if (e.desc.key == key) { e.value = value; stored = true; break; }
        if (!stored) return;
    }
    onValueChanged.emit({owner, key});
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
