// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <filesystem>
#include <zeesdr/api.h>

namespace zeesdr {

// Headless replacement for SDR++'s sdrpp_main(): config defaults/migration, IQ front end, module loading.
class ZEESDR_API Engine {
public:
    enum Result : int {
        OK = 0,
        ERR_CONFIG_DIR = -1,       // configDir missing and could not be created, or not a directory
        ERR_ALREADY_USED = -2,     // init() already called in this process (see below)
    };

    // configDir: holds config.json (created if missing). modulesDir: relative entries of the "modules" config
    // list are resolved against it; missing module files are skipped with a warning.
    // One init per process: SDR++ cannot unload modules or re-initialise the IQ front end, so a second
    // init() (also after shutdown()) returns ERR_ALREADY_USED.
    static int init(const std::filesystem::path& configDir, const std::filesystem::path& modulesDir);

    // Deletes module instances, ends modules, stops the IQ front end and saves the config. Idempotent.
    static void shutdown();
};

}  // namespace zeesdr
