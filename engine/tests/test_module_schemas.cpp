// SPDX-License-Identifier: GPL-3.0-or-later
// Every settings owner of the live engine with all Phase 0 modules loaded lints clean (moved here from
// zeesdr_abi_tests, whose engine runs without modules).
#include "module_env.h"
#include <core.h>
#include <signal_path/signal_path.h>
#include <zeesdr/settings/lint.h>
#include <zeesdr/settings/registry.h>
#include <algorithm>

TEST(ModuleSchemas, AllLoadedModulesLintClean) {
    REQUIRE_ENGINE();
    ASSERT_FALSE(core::moduleManager.modules.empty()) << "no modules were loaded from " << ZEESDR_TEST_MODULES_DIR;
    // One instance of every loaded module
    for (auto& [name, mod] : core::moduleManager.modules) {
        if (core::moduleManager.countModuleInstances(name) == 0)
            EXPECT_EQ(zse_create_instance(name.c_str(), (name + " lint").c_str()), ZSE_OK) << zse_last_error();
    }
    // The audio sink owner (sink.<stream>.Audio) exists only while a stream plays through it
    const bool haveAudio = core::moduleManager.modules.count("audio_sink") != 0;
    for (const auto& stream : sigpath::sinkManager.getStreamNames()) {
        if (!haveAudio) break;
        const std::string key = "stream." + stream + ".sink";
        EXPECT_EQ(zse_set_value("core", key.c_str(), "\"Audio\""), ZSE_OK) << zse_last_error();
        EXPECT_TRUE(zeesdr::settings().hasOwner("sink." + stream + ".Audio")) << stream;
    }

    auto owners = zeesdr::settings().owners();
    auto expectOwner = [&](const std::string& o) { EXPECT_NE(std::find(owners.begin(), owners.end(), o), owners.end()) << o; };
    expectOwner("core");
    if (core::moduleManager.modules.count("file_source")) expectOwner("source.File");
    if (core::moduleManager.modules.count("rtl_sdr_source")) expectOwner("source.RTL-SDR");
    for (const auto& owner : owners) {
        EXPECT_FALSE(zeesdr::settings().descriptors(owner).empty()) << owner;
        for (const auto& err : zeesdr::lintOwner(owner, zeesdr::settings().descriptors(owner)))
            ADD_FAILURE() << err.owner << "/" << err.key << ": " << err.message;
    }
}
