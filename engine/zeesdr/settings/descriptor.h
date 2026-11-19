// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <string>
#include <vector>
#include <json.hpp>

namespace zeesdr {

enum class SettingType { Bool, Int, Float, Enum, Frequency, String, File, Action, Color, Folder };  // Folder: ABI v3
enum class Tier { Simple, Advanced };

struct Help {
    std::string shortText, detail, effect, whenToChange;
};

struct EnumOption {
    std::string value, label, help;
};

struct SettingDescriptor {
    std::string key;  // local to owner, e.g. "gain"
    std::string group, label, unit;
    SettingType type = SettingType::Float;
    double min = 0, max = 0, step = 0;  // numeric types; step 0 = continuous
    std::vector<EnumOption> options;    // Enum
    nlohmann::json defaultValue;
    Tier tier = Tier::Advanced;
    std::string visibleWhen;  // "" = always
    Help help;
    std::vector<std::string> related;
    bool readOnly = false;                    // telemetry readout: schema only, value via zse_get_telemetry; any type but Action
    std::vector<std::string> fileExtensions;  // File type: e.g. {".wav"}; empty = any file
};

} // namespace zeesdr
