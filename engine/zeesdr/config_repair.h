// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <json.hpp>
#include <optional>
#include <string>
#include <vector>
#include <zeesdr/api.h>

// The engine's config.json defaults and repair (ported from SDR++ sdrpp_main()). Engine::init runs repair() on the
// loaded config before reading anything from it. Exported for unit tests.
namespace zeesdr::config {

// A module ZeeSDR bundles: its file, module name, default instance and whether that instance starts enabled
// (Phase 4a ruling M1: decoders are bundled with enabledByDefault = false).
struct BundledModule {
    std::string file, module, instance;
    bool enabledByDefault = true;
};
ZEESDR_API std::vector<BundledModule> bundledModules();

// SDR++'s default config, with one instance per bundled module (bundledModules()).
ZEESDR_API nlohmann::json defaultConfig();
// defaultConfig / ensureBundledModules for another bundled list (a test seam: a fake decoder row).
ZEESDR_API nlohmann::json defaultConfigWith(const std::vector<BundledModule>& bundled);
ZEESDR_API bool ensureBundledModulesWith(nlohmann::json& conf, const std::vector<BundledModule>& bundled);

// Phase 4a ruling B2: every instance of a decoder module (pager_decoder, meteor_demodulator, vor_receiver) gets
// "enabled": false, so a decoder never starts by itself at launch. Engine::init runs it after ensureBundledModules.
// Pure; returns true if anything changed.
ZEESDR_API bool decodersStartOff(nlohmann::json& conf);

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

// Adds the modules ZeeSDR bundles to a config written by an older version (a 1c config gains rtl_tcp_source.dll),
// run by Engine::init right after repair(). Pure; expects a repaired config ("modules" an array, "moduleInstances"
// an object of {"module", "enabled"} objects) and changes nothing else.
//  - Every bundled module file missing from "modules" is appended.
//  - A module appended this way that has no instance gets its default instance ("RTL-TCP Source" for
//    rtl_tcp_source), enabled as its BundledModule::enabledByDefault says (decoders: off), unless an instance of that
//    name already exists (of any module: it is left alone and no second instance is added). A module the config already listed is never given an instance, so an instance
//    the user deleted stays deleted, and an existing instance keeps its "enabled" (a disabled one stays disabled).
// Idempotent. Returns true if anything changed.
ZEESDR_API bool ensureBundledModules(nlohmann::json& conf);

// ABI v3: the VFO Engine::init selects again, from conf["selectedVfo"] (saved by zse_select_vfo): that name when it is
// a non-empty string naming one of `vfoNames` (the VFOs that exist after the modules loaded), else nullopt (the
// default selection, the first VFO, stays). Pure.
ZEESDR_API std::optional<std::string> selectedVfoToRestore(const nlohmann::json& conf, const std::vector<std::string>& vfoNames);

}  // namespace zeesdr::config
