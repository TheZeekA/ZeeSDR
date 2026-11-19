// SPDX-License-Identifier: GPL-3.0-or-later
// Engine lifecycle through the C ABI. The engine can be initialised once per process, so each test here needs a
// fresh process: ctest runs every test in its own process (gtest_discover_tests). Run directly, only the first test
// of the process runs and the rest skip.
#include "abi_test_util.h"
#include <core.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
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
    int isRunning = -1;
    EXPECT_EQ(zse_is_running(&isRunning), ZSE_ERR_NOT_INITIALIZED);
    EXPECT_EQ(zse_get_selected_source(nullptr, 0, &needed), ZSE_ERR_NOT_INITIALIZED);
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

namespace {
// Writes config.json with `text` into a fresh config directory and initialises the engine on it (no modules).
fs::path initWithConfigText(const char* tag, const std::string& text, zse_status& result) {
    const fs::path root = unicodeTempDir(tag);
    fs::create_directories(root / "config");
    fs::create_directories(root / "modules");
    {
        std::ofstream f(root / "config" / "config.json", std::ios::binary);
        f << text;
    }
    result = zse_init(u8(root / "config").c_str(), u8(root / "modules").c_str());
    return root;
}

nlohmann::json readConfig(const fs::path& root) {
    nlohmann::json conf;
    std::ifstream f(root / "config" / "config.json");
    f >> conf;
    return conf;
}
}  // namespace

// Wrong-typed values in config.json must never stop the engine from starting: they are replaced by defaults.
TEST(AbiLifecycle, CorruptConfigIsRepaired) {
    REQUIRE_FRESH_PROCESS();
    zse_status r;
    const fs::path root = initWithConfigText("corrupt", R"({
        "frequency": "abc", "source": 7, "fftSize": "big", "decimation": 1e30,
        "streams": {"Radio": {"sink": 5, "volume": "loud", "muted": "yes"}},
        "moduleInstances": {"Radio": {"module": "radio", "enabled": "yes"}, "Bad": 3}
    })", r);
    ASSERT_EQ(r, ZSE_OK) << zse_last_error();
    EXPECT_EQ(zse_tune(101.1e6), ZSE_OK) << zse_last_error();
    ASSERT_EQ(zse_shutdown(), ZSE_OK);

    nlohmann::json conf = readConfig(root);
    EXPECT_EQ(conf["frequency"], 101.1e6);
    EXPECT_EQ(conf["source"], "");
    EXPECT_EQ(conf["fftSize"], 65536);
    EXPECT_EQ(conf["moduleInstances"]["Radio"]["enabled"], true);
    EXPECT_FALSE(conf["moduleInstances"].contains("Bad"));
    std::error_code ec;
    fs::remove_all(root, ec);
}

TEST(AbiLifecycle, ModuleInstancesNotAnObjectIsRepaired) {
    REQUIRE_FRESH_PROCESS();
    zse_status r;
    const fs::path root = initWithConfigText("modinst", R"({"moduleInstances": "radio"})", r);
    ASSERT_EQ(r, ZSE_OK) << zse_last_error();
    ASSERT_EQ(zse_shutdown(), ZSE_OK);
    EXPECT_EQ(readConfig(root)["moduleInstances"]["Radio"]["module"], "radio");
    std::error_code ec;
    fs::remove_all(root, ec);
}

TEST(AbiLifecycle, NonObjectConfigIsReset) {
    REQUIRE_FRESH_PROCESS();
    zse_status r;
    const fs::path root = initWithConfigText("array", "[1]", r);
    ASSERT_EQ(r, ZSE_OK) << zse_last_error();
    ASSERT_EQ(zse_shutdown(), ZSE_OK);
    nlohmann::json conf = readConfig(root);
    ASSERT_TRUE(conf.is_object());
    EXPECT_EQ(conf["fftSize"], 65536);
    std::error_code ec;
    fs::remove_all(root, ec);
}

namespace {
// A config.json whose `key` holds `depth` nested arrays must not crash the engine (copying or dumping such a tree
// recursed once per level and overflowed the stack): init succeeds on the defaults and the file is kept as a backup.
void expectDeepConfigStarts(const char* tag, const char* key, size_t depth) {
    std::string text = std::string("{\"fftSize\": 8192, \"") + key + "\": ";
    text.append(depth, '[');
    text.append(depth, ']');
    text += "}";
    zse_status r;
    const fs::path root = initWithConfigText(tag, text, r);
    ASSERT_EQ(r, ZSE_OK) << zse_last_error();
    ASSERT_EQ(zse_shutdown(), ZSE_OK);
    nlohmann::json conf = readConfig(root);
    EXPECT_EQ(conf["fftSize"], 65536);
    EXPECT_TRUE(conf["streams"].is_object());
    EXPECT_TRUE(conf["moduleInstances"].is_object());
    int backups = 0;
    for (const auto& e : fs::directory_iterator(root / "config")) {
        if (e.path().filename().string().rfind("config.json.corrupt-", 0) == 0) backups++;
    }
    EXPECT_EQ(backups, 1);
    std::error_code ec;
    fs::remove_all(root, ec);
}
}  // namespace

TEST(AbiLifecycle, DeeplyNestedStreamsConfigStarts) {
    REQUIRE_FRESH_PROCESS();
    expectDeepConfigStarts("deep_streams", "streams", 3000);
}

TEST(AbiLifecycle, DeeplyNestedModuleInstancesConfigStarts) {
    REQUIRE_FRESH_PROCESS();
    expectDeepConfigStarts("deep_instances", "moduleInstances", 200000);
}

namespace {
// Initialises the engine on a config.json whose "uiTier" is `storedTier` (raw JSON) and checks that core ui.tier and
// the saved config come out as "simple".
void expectUiTierRepaired(const char* tag, const std::string& storedTier) {
    zse_status r;
    const fs::path root = initWithConfigText(tag, "{\"uiTier\": " + storedTier + "}", r);
    ASSERT_EQ(r, ZSE_OK) << zse_last_error();
    EXPECT_EQ(getValue("core", "ui.tier"), "\"simple\"");
    EXPECT_EQ(zeesdr::settings().visible("core", "ui.tier"), std::optional<bool>(true));
    ASSERT_EQ(zse_shutdown(), ZSE_OK);
    EXPECT_EQ(readConfig(root)["uiTier"], "simple");
    std::error_code ec;
    fs::remove_all(root, ec);
}
}  // namespace

// A wrong-typed "uiTier" is replaced by config::repair before init reads it as a string.
TEST(AbiLifecycle, UiTierWrongTypeIsRepaired) {
    REQUIRE_FRESH_PROCESS();
    expectUiTierRepaired("tier_num", "5");
}

TEST(AbiLifecycle, UiTierNullIsRepaired) {
    REQUIRE_FRESH_PROCESS();
    expectUiTierRepaired("tier_null", "null");
}

// A string that is not a known tier is reset to "simple" by init (and written back).
TEST(AbiLifecycle, UiTierUnknownValueIsReset) {
    REQUIRE_FRESH_PROCESS();
    expectUiTierRepaired("tier_bad", "\"expert\"");
}

// A valid stored tier is applied at start-up (core ui.tier).
TEST(AbiLifecycle, UiTierAdvancedIsLoaded) {
    REQUIRE_FRESH_PROCESS();
    zse_status r;
    const fs::path root = initWithConfigText("tier_adv", R"({"uiTier": "advanced"})", r);
    ASSERT_EQ(r, ZSE_OK) << zse_last_error();
    EXPECT_EQ(getValue("core", "ui.tier"), "\"advanced\"");
    ASSERT_EQ(zse_shutdown(), ZSE_OK);
    std::error_code ec;
    fs::remove_all(root, ec);
}
namespace {
// Fake sources File and RTL-SDR (optionally reported as having a device), engine initialised on `configText`;
// returns the source stored in config.json after shutdown.
std::string sourceAfterInit(const char* tag, const std::string& configText, bool rtlAvailable) {
    abitest::FakeSource file("File"), rtl("RTL-SDR");
    if (rtlAvailable) zeesdr::reportSourceAvailability("RTL-SDR", true);
    zse_status r;
    const fs::path root = initWithConfigText(tag, configText, r);
    EXPECT_EQ(r, ZSE_OK) << zse_last_error();
    EXPECT_EQ(zse_shutdown(), ZSE_OK);
    std::string source = readConfig(root)["source"].get<std::string>();
    std::error_code ec;
    fs::remove_all(root, ec);
    return source;
}
}  // namespace

TEST(AbiLifecycle, FreshConfigPrefersAvailableHardware) {
    REQUIRE_FRESH_PROCESS();
    EXPECT_EQ(sourceAfterInit("hw", "{}", true), "RTL-SDR");
}

TEST(AbiLifecycle, FreshConfigFallsBackToFile) {
    REQUIRE_FRESH_PROCESS();
    EXPECT_EQ(sourceAfterInit("nohw", "{}", false), "File");
}

TEST(AbiLifecycle, SavedSourceWins) {
    REQUIRE_FRESH_PROCESS();
    EXPECT_EQ(sourceAfterInit("saved", R"({"source": "File"})", true), "File");
}

// A config instance whose name collides with an engine owner is refused, and the user is told through a LOG event.
TEST(AbiLifecycle, RefusedInstanceIsReported) {
    REQUIRE_FRESH_PROCESS();
    Recorder rec;  // before init
    zse_status r;
    const fs::path root = initWithConfigText("refused", R"({"moduleInstances": {"core": {"module": "radio", "enabled": true}}})", r);
    ASSERT_EQ(r, ZSE_OK) << zse_last_error();
    auto ev = rec.waitFor([](const Recorder::Event& e) {
        if (e.type != ZSE_EVT_LOG) return false;
        const std::string m = e.payload.value("message", std::string());
        return m.find("'core'") != std::string::npos && m.find("was not created") != std::string::npos;
    });
    EXPECT_EQ(ev.type, ZSE_EVT_LOG);
    ASSERT_EQ(zse_shutdown(), ZSE_OK);
    std::error_code ec;
    fs::remove_all(root, ec);
}

// A saved source that is merely not registered is overridden for the session only; the user's choice stays on disk.
TEST(AbiLifecycle, UnregisteredSavedSourceIsKeptOnDisk) {
    REQUIRE_FRESH_PROCESS();
    EXPECT_EQ(sourceAfterInit("gone", R"({"source": "Unplugged"})", false), "Unplugged");
}

// Engine::shutdown (holding the API mutex, as zse_shutdown does) while a device-lost task waits for that mutex must
// not hang: the task thread is stopped and joined, and shutdown stops the source itself.
TEST(SourceLost, ShutdownWhileTaskPendingDoesNotHang) {
    REQUIRE_FRESH_PROCESS();
    const fs::path root = unicodeTempDir("lostshutdown");
    fs::create_directories(root / "modules");
    ASSERT_EQ(zse_init(u8(root / "config").c_str(), u8(root / "modules").c_str()), ZSE_OK) << zse_last_error();
    {
        FakeLost src("FakeLost");
        ASSERT_EQ(zse_select_source("FakeLost"), ZSE_OK) << zse_last_error();
        ASSERT_EQ(zse_start(), ZSE_OK) << zse_last_error();

        std::atomic<bool> done{false};
        std::thread watchdog([&] {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            while (!done && std::chrono::steady_clock::now() < deadline) std::this_thread::sleep_for(std::chrono::milliseconds(10));
            if (!done) {
                std::fprintf(stderr, "Engine::shutdown did not return within 5 s\n");
                std::fflush(stderr);
                std::_Exit(3);
            }
        });
        {
            std::lock_guard<std::recursive_mutex> lk(zeesdr::Engine::apiMutex());
            zeesdr::reportSourceLost("FakeLost", "unplugged");
            zeesdr::Engine::shutdown();
            done = true;
        }
        watchdog.join();
        EXPECT_FALSE(zeesdr::Engine::isSourceRunning());
        EXPECT_EQ(src.stops.load(), 1);  // by shutdown; the abandoned lost task did nothing
    }
    EXPECT_EQ(zse_shutdown(), ZSE_OK);
    std::error_code ec;
    fs::remove_all(root, ec);
}

// Config "modules" entries must be bare file names inside the modules directory: anything with a path separator,
// "..", a drive or a UNC prefix is skipped with a warning (it would load a DLL from anywhere).
TEST(AbiLifecycle, ModulePathsOutsideModulesDirAreSkipped) {
    REQUIRE_FRESH_PROCESS();
    Recorder rec;  // before init
    zse_status r;
    const fs::path root = initWithConfigText("modpaths", R"({"modules": [
        "..\\evil.dll", "../evil.dll", "C:\\evil.dll", "C:evil.dll", "\\\\host\\share\\evil.dll", "//host/share/evil.dll",
        "sub/radio.dll", "sub\\radio.dll", "..", "missing.dll"]})", r);
    ASSERT_EQ(r, ZSE_OK) << zse_last_error();
    rec.waitFor([](const Recorder::Event& e) {
        return e.type == ZSE_EVT_LOG && e.payload.value("message", std::string()).find("missing.dll") != std::string::npos;
    });
    int refused = 0;
    bool missingNotFound = false;
    for (const auto& e : rec.snapshot()) {
        if (e.type != ZSE_EVT_LOG) continue;
        const std::string m = e.payload.value("message", std::string());
        if (m.find("not a bare file name") != std::string::npos) refused++;
        if (m.find("missing.dll") != std::string::npos && m.find("not found") != std::string::npos) missingNotFound = true;
    }
    EXPECT_EQ(refused, 9);
    EXPECT_TRUE(missingNotFound) << "a bare name is still looked up in the modules directory";
    ASSERT_EQ(zse_shutdown(), ZSE_OK);
    std::error_code ec;
    fs::remove_all(root, ec);
}

// R2: RTL-TCP is never the start-up source of a fresh config. Every bundled module is loaded from a copy of the
// build's modules directory, except rtl_sdr_source.dll: the real one reports whatever dongle this PC has, so a fake
// "RTL-SDR" source scripts the availability report instead (deterministic on any machine).
namespace {
std::string selectedOnFreshConfig(const char* tag, bool rtlAvailable) {
    const fs::path root = unicodeTempDir(tag);
    const fs::path mods = root / "modules";
    fs::create_directories(mods);
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(fs::u8path(ZEESDR_TEST_MODULES_DIR))) {
        if (!e.is_regular_file() || e.path().filename() == "rtl_sdr_source.dll") continue;
        fs::copy_file(e.path(), mods / e.path().filename(), fs::copy_options::overwrite_existing, ec);
    }
    EXPECT_TRUE(fs::exists(mods / "rtl_tcp_source.dll")) << "rtl_tcp_source.dll was not built";
    abitest::FakeSource rtl("RTL-SDR");
    if (rtlAvailable) zeesdr::reportSourceAvailability("RTL-SDR", true);
    EXPECT_EQ(zse_init(u8(root / "config").c_str(), u8(mods).c_str()), ZSE_OK) << zse_last_error();
    const nlohmann::json sources = fetchJson([](char* b, size_t c, size_t* n) { return zse_list_sources(b, c, n); });
    EXPECT_NE(std::find(sources.begin(), sources.end(), "RTL-TCP"), sources.end()) << sources.dump();
    size_t needed = 0;
    char buf[256] = {};
    EXPECT_EQ(zse_get_selected_source(buf, sizeof buf, &needed), ZSE_OK) << zse_last_error();
    EXPECT_EQ(zse_shutdown(), ZSE_OK);
    fs::remove_all(root, ec);
    const nlohmann::json selected = nlohmann::json::parse(buf, nullptr, false);
    return selected.is_string() ? selected.get<std::string>() : std::string(buf);
}
}  // namespace

TEST(Sources, FreshConfigWithoutDongleSelectsFile) {
    REQUIRE_FRESH_PROCESS();
    const std::string selected = selectedOnFreshConfig("nodongle", false);
    EXPECT_EQ(selected, "File");
    EXPECT_NE(selected, "RTL-TCP");
}

// The other half of the plan's FreshConfigWithoutDongleSelectsFile (one engine per process, so its own test).
TEST(Sources, FreshConfigWithDongleSelectsRtlSdr) {
    REQUIRE_FRESH_PROCESS();
    const std::string selected = selectedOnFreshConfig("dongle", true);
    EXPECT_EQ(selected, "RTL-SDR");
    EXPECT_NE(selected, "RTL-TCP");
}
