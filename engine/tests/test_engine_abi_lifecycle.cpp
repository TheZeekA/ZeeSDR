// SPDX-License-Identifier: GPL-3.0-or-later
// Engine lifecycle through the C ABI. The engine can be initialised once per process, so each test here needs a
// fresh process: ctest runs every test in its own process (gtest_discover_tests). Run directly, only the first test
// of the process runs and the rest skip.
#include "abi_test_util.h"
#include <core.h>
#include <fstream>
#include <set>

using namespace abitest;

namespace {
bool g_engineUsed = false;  // engine is one-shot per process
#define REQUIRE_FRESH_PROCESS()                                                                    \
    if (g_engineUsed) GTEST_SKIP() << "the engine was already initialised in this process; run " \
                                      "each lifecycle test in its own process (ctest does)";       \
    g_engineUsed = true
}  // namespace

TEST(AbiLifecycle, InitShutdown) {
    REQUIRE_FRESH_PROCESS();
    const fs::path root = unicodeTempDir("lifecycle");
    fs::create_directories(root / "modules");
    const std::string cfg = u8(root / "config"), mods = u8(root / "modules");

    // Before init: NOT_INITIALIZED with a message
    size_t needed = 0;
    EXPECT_EQ(zse_list_sources(nullptr, 0, &needed), ZSE_ERR_NOT_INITIALIZED);
    EXPECT_NE(std::string(zse_last_error()), "");
    EXPECT_EQ(zse_start(), ZSE_ERR_NOT_INITIALIZED);
    EXPECT_EQ(zse_set_value("core", "fft.size", "\"4096\""), ZSE_ERR_NOT_INITIALIZED);
    const zse_fft_ring* ring = nullptr;
    EXPECT_EQ(zse_fft_attach(&ring), ZSE_ERR_NOT_INITIALIZED);
    EXPECT_EQ(zse_shutdown(), ZSE_ERR_NOT_INITIALIZED);
    EXPECT_EQ(zse_set_event_callback(nullptr, nullptr), ZSE_OK);  // allowed before init

    // Bad arguments leave the engine unused (init may be retried)
    EXPECT_EQ(zse_init(nullptr, mods.c_str()), ZSE_ERR_INVALID_ARG);
    EXPECT_EQ(zse_init(cfg.c_str(), nullptr), ZSE_ERR_INVALID_ARG);
    EXPECT_EQ(zse_init("\xFF\xFE not utf-8", mods.c_str()), ZSE_ERR_INVALID_ARG);
    EXPECT_EQ(zse_init("surrogate \xED\xA0\x80", mods.c_str()), ZSE_ERR_INVALID_ARG);
    EXPECT_EQ(zse_init("overlong \xE0\x80\xAF", mods.c_str()), ZSE_ERR_INVALID_ARG);
    EXPECT_EQ(zse_init(cfg.c_str(), "lead F5 \xF5\x80\x80\x80"), ZSE_ERR_INVALID_ARG);
    {
        const fs::path file = root / "file.txt";
        std::ofstream(file) << "x";
        EXPECT_EQ(zse_init(u8(file).c_str(), mods.c_str()), ZSE_ERR_INVALID_ARG);
        EXPECT_NE(std::string(zse_last_error()), "");
    }

    ASSERT_EQ(zse_init(cfg.c_str(), mods.c_str()), ZSE_OK) << zse_last_error();
    EXPECT_STREQ(zse_last_error(), "");
    EXPECT_EQ(zse_init(cfg.c_str(), mods.c_str()), ZSE_ERR_ALREADY_INITIALIZED);
    EXPECT_EQ(zse_list_sources(nullptr, 0, &needed), ZSE_ERR_BUFFER_TOO_SMALL);
    EXPECT_EQ(zse_fft_attach(&ring), ZSE_OK);

    EXPECT_EQ(zse_shutdown(), ZSE_OK);
    EXPECT_EQ(zse_shutdown(), ZSE_OK);  // idempotent

    // One init per process: also after shutdown
    EXPECT_EQ(zse_init(cfg.c_str(), mods.c_str()), ZSE_ERR_ALREADY_INITIALIZED);
    EXPECT_NE(std::string(zse_last_error()), "");
    EXPECT_EQ(zse_list_sources(nullptr, 0, &needed), ZSE_ERR_NOT_INITIALIZED);
    EXPECT_EQ(zse_fft_attach(&ring), ZSE_ERR_NOT_INITIALIZED);

    std::error_code ec;
    fs::remove_all(root, ec);
}

TEST(AbiLifecycle, InitWithUnicodePath) {
    REQUIRE_FRESH_PROCESS();
    const fs::path root = unicodeTempDir("unicode");
    const fs::path configDir = root / fs::path(u8"cönfig_用户");  // does not exist yet
    const fs::path modulesDir = root / fs::path(u8"módulos");
    fs::create_directories(modulesDir);

    ASSERT_EQ(zse_init(u8(configDir).c_str(), u8(modulesDir).c_str()), ZSE_OK) << zse_last_error();
    // Modules read core::args["root"] as a UTF-8 string
    EXPECT_EQ(core::args["root"].s(), u8(fs::absolute(configDir)));
    // A setting change is persisted to config.json at the non-ASCII path
    EXPECT_EQ(zse_set_value("core", "fft.size", "\"8192\""), ZSE_OK) << zse_last_error();
    ASSERT_EQ(zse_shutdown(), ZSE_OK);

    const fs::path configFile = configDir / "config.json";
    ASSERT_TRUE(fs::is_regular_file(configFile)) << u8(configFile);
    nlohmann::json conf;
    {
        std::ifstream f(configFile);
        ASSERT_NO_THROW(f >> conf);
    }
    EXPECT_EQ(conf["fftSize"], 8192);
    EXPECT_EQ(conf["modulesDirectory"].get<std::string>(), u8(fs::absolute(modulesDir)));

    // Nothing was written under an ANSI-mangled name next to the real directories
    std::set<fs::path> entries;
    for (auto& e : fs::directory_iterator(root)) entries.insert(e.path().filename());
    EXPECT_EQ(entries, (std::set<fs::path>{configDir.filename(), modulesDir.filename()}));

    std::error_code ec;
    fs::remove_all(root, ec);
}
