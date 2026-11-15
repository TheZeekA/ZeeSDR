// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include <json.hpp>
#include <zeesdr/events/signal.h>
#include <zeesdr/settings/descriptor.h>

namespace zeesdr {

enum class SetResult { Ok, UnknownOwner, UnknownKey, TypeMismatch, OutOfRange, Rejected };

class SettingsRegistry {
public:
    using ChangeHandler = std::function<bool(const std::string& key, const nlohmann::json& value)>;  // false = Rejected

    SettingsRegistry() = default;

    void registerOwner(const std::string& owner, std::vector<SettingDescriptor> descs, ChangeHandler onChange);
    void unregisterOwner(const std::string& owner);
    void replaceDescriptors(const std::string& owner, std::vector<SettingDescriptor> descs);  // fires onSchemaChanged
    nlohmann::json schema(const std::string& owner) const;  // {"owner":..,"settings":[...]} incl. current values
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
    };
    mutable std::recursive_mutex mtx_;
    std::map<std::string, Owner> owners_;
};

SettingsRegistry& settings();  // process-wide instance

} // namespace zeesdr
