// SPDX-License-Identifier: GPL-3.0-or-later
#include <zeesdr/settings/lint.h>

#include <set>
#include <variant>
#include <zeesdr/settings/registry.h>
#include <zeesdr/settings/visible_when.h>

namespace zeesdr {

std::vector<LintError> lintOwner(const std::string& owner, const std::vector<SettingDescriptor>& descs) {
    std::vector<LintError> errs;
    auto add = [&](const std::string& key, std::string msg) { errs.push_back({owner, key, std::move(msg)}); };

    std::set<std::string> keys;
    for (const auto& d : descs) {
        if (!keys.insert(d.key).second) add(d.key, "duplicate key '" + d.key + "'");
    }

    for (const auto& d : descs) {
        if (d.help.shortText.empty()) add(d.key, "missing help.shortText");
        if (d.tier == Tier::Simple && !d.readOnly) {  // a read-only readout needs only help.shortText
            if (d.help.detail.empty()) add(d.key, "simple-tier setting is missing help.detail");
            if (d.help.effect.empty()) add(d.key, "simple-tier setting is missing help.effect");
            if (d.help.whenToChange.empty()) add(d.key, "simple-tier setting is missing help.whenToChange");
        }

        if (d.readOnly && d.type == SettingType::Action) add(d.key, "an action cannot be read-only");
        if (d.readOnly && d.type == SettingType::Folder) add(d.key, "a folder setting cannot be read-only");
        if (d.type == SettingType::Folder) {
            // "" (unset: the module's default folder) is allowed, as in the setter
            if (!d.defaultValue.is_string()) add(d.key, "a folder default must be a string (\"\" for unset)");
            else if (const std::string p = folderPathProblem(d.defaultValue.get<std::string>()); !p.empty())
                add(d.key, "folder default is not a valid folder path: " + p);
        }
        if (!d.fileExtensions.empty() && d.type != SettingType::File)
            add(d.key, "fileExtensions is only allowed on File settings");
        for (const auto& ext : d.fileExtensions) {
            if (ext.empty() || ext[0] != '.') add(d.key, "file extension '" + ext + "' must start with '.'");
        }

        if (!d.visibleWhen.empty()) {
            auto parsed = VisibleWhen::parse(d.visibleWhen);
            if (auto* err = std::get_if<std::string>(&parsed)) {
                add(d.key, "visibleWhen does not parse: " + *err);
            } else {
                for (const auto& id : std::get<VisibleWhen>(parsed).identifiers()) {
                    if (!id.empty() && id[0] == '@') {
                        if (id != "@source" && id != "@tier")
                            add(d.key, "visibleWhen uses unknown context variable '" + id + "' (allowed: @source, @tier)");
                    } else if (!keys.count(id)) {
                        add(d.key, "visibleWhen refers to unknown setting '" + id + "'");
                    }
                }
            }
        }

        for (const auto& r : d.related) {
            if (!keys.count(r)) add(d.key, "related setting '" + r + "' does not exist in this owner");
        }

        if (d.type == SettingType::Enum) {
            if (d.options.empty()) {
                add(d.key, "enum setting needs at least one option");
            } else {
                std::set<std::string> seen;
                bool defaultFound = false;
                for (const auto& o : d.options) {
                    if (!seen.insert(o.value).second) add(d.key, "duplicate enum option value '" + o.value + "'");
                    if (d.defaultValue.is_string() && d.defaultValue.get<std::string>() == o.value) defaultFound = true;
                }
                if (!defaultFound)
                    add(d.key, "enum default " + d.defaultValue.dump() + " is not one of the options");
            }
        }

        const bool numeric = d.type == SettingType::Int || d.type == SettingType::Float ||
                             d.type == SettingType::Frequency;
        if (numeric && d.max > d.min && d.defaultValue.is_number()) {
            double v = d.defaultValue.get<double>();
            if (v < d.min || v > d.max)
                add(d.key, "default " + d.defaultValue.dump() + " is outside [" + std::to_string(d.min) + ", " +
                               std::to_string(d.max) + "]");
        }
    }
    return errs;
}

}  // namespace zeesdr
