// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <json.hpp>
#include <string>
#include <vector>
#include <zeesdr/api.h>

// The engine's config.json defaults and repair (ported from SDR++ sdrpp_main()). Engine::init runs repair() on the
// loaded config before reading anything from it. Exported for unit tests.
namespace zeesdr::config {

// SDR++'s default config, limited to the Phase 0 modules.
ZEESDR_API nlohmann::json defaultConfig();

// Makes `conf` safe to read with the types of `defConfig`, so a hand-edited or corrupt config can never stop the
// engine from starting:
//  - a root that is not an object is replaced by defConfig;
//  - missing top-level keys are added from defConfig, keys defConfig lacks are removed (as upstream);
//  - a top-level value whose JSON type differs from the default is replaced by the default (any number is
//    accepted where the default is a number);
//  - "moduleInstances": upstream's legacy string entries become {"module": .., "enabled": true}; entries that are
//    not objects with a string "module" are dropped; a missing or non-bool "enabled" becomes true;
//  - "streams": entries that are not objects are dropped (SinkManager type-checks the fields).
//  - "bandColors" / "vfoColors": children that are not "#RRGGBB" / "#RRGGBBAA" strings are removed; missing default
//    bandColors children are restored.
// Returns true if anything changed.
ZEESDR_API bool repair(nlohmann::json& conf, const nlohmann::json& defConfig);

// The IQ front end settings of a config (SDR++'s source menu: "iqCorrection", "invertIQ", "decimation"), the values
// owner "core" shows as iq.dcBlock, iq.invert and iq.decimation. Pure. A flag that is missing or not a bool is off.
// A decimation that is not one SDR++ offers (1, 2, 4 ... 64) becomes 1; a value that is present but invalid adds a
// warning naming "decimation" (Engine::init logs each warning). The config is not changed.
struct IqConfig {
    bool dcBlock = false;
    bool invert = false;
    int decimation = 1;
    std::vector<std::string> warnings;
};
ZEESDR_API IqConfig loadIqConfig(const nlohmann::json& conf);

}  // namespace zeesdr::config
