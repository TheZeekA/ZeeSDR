// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <filesystem>
#include <zeesdr/api.h>

namespace zeesdr {

// Headless replacement for SDR++'s sdrpp_main(): config defaults/migration, IQ front end, module loading.
//
// Engine lifecycle (one-shot per process):
//   init() -> 0 ... shutdown()   Exactly one successful init() per process. shutdown() is idempotent.
//   Any later init() -- while running or after shutdown() -- returns ERR_ALREADY_USED (-2) and does nothing,
//   because SDR++ modules cannot be unloaded and the IQ front end cannot be re-initialised.
//   A failed init() with ERR_CONFIG_DIR (-1) leaves the engine unused, so init() may be retried.
//   To restart the engine, restart the process.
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
