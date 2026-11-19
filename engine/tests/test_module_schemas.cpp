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
    if (core::moduleManager.modules.count("rtl_tcp_source")) expectOwner("source.RTL-TCP");
    for (const auto& owner : owners) {
        EXPECT_FALSE(zeesdr::settings().descriptors(owner).empty()) << owner;
        for (const auto& err : zeesdr::lintOwner(owner, zeesdr::settings().descriptors(owner)))
            ADD_FAILURE() << err.owner << "/" << err.key << ": " << err.message;
    }
}

// R6: RTL-TCP lints clean, and every setting a user can change (Simple and Advanced) has the full help.
TEST(ModuleSchemas, RtlTcpHasFullHelp) {
    REQUIRE_ENGINE();
    ASSERT_TRUE(zeesdr::settings().hasOwner("source.RTL-TCP")) << "rtl_tcp_source.dll not loaded from " << ZEESDR_TEST_MODULES_DIR;
    const auto descs = zeesdr::settings().descriptors("source.RTL-TCP");
    for (const auto& err : zeesdr::lintOwner("source.RTL-TCP", descs)) ADD_FAILURE() << err.key << ": " << err.message;
    std::vector<std::string> keys;
    for (const auto& d : descs) {
        keys.push_back(d.key);
        if (d.readOnly) continue;
        EXPECT_FALSE(d.help.shortText.empty()) << d.key;
        EXPECT_FALSE(d.help.detail.empty()) << d.key;
        EXPECT_FALSE(d.help.effect.empty()) << d.key;
        EXPECT_FALSE(d.help.whenToChange.empty()) << d.key;
    }
    EXPECT_EQ(keys, (std::vector<std::string>{"host", "port", "gainMode", "gain", "sampleRate", "directSampling", "ppm",
                                              "biasT", "offsetTuning", "rtlAgc", "overloadFraction"}));
    // host's help says what rtl_tcp is
    for (const auto& d : descs)
        if (d.key == "host") EXPECT_NE(d.help.detail.find("a small program that shares an RTL-SDR over the network"), std::string::npos);
    // The sample rates are RTL-SDR's
    if (zeesdr::settings().hasOwner("source.RTL-SDR")) {
        auto opts = [](const std::string& owner) {
            std::vector<std::pair<std::string, std::string>> o;
            for (const auto& d : zeesdr::settings().descriptors(owner))
                if (d.key == "sampleRate")
                    for (const auto& e : d.options) o.emplace_back(e.value, e.label);
            return o;
        };
        EXPECT_EQ(opts("source.RTL-TCP"), opts("source.RTL-SDR"));
    }
}
