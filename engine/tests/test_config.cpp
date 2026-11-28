// SPDX-License-Identifier: GPL-3.0-or-later
// Engine config repair (pure function) and ConfigManager saving. The live-engine checks with a corrupt config.json
// are in test_engine_abi_lifecycle.cpp (the engine is one-shot per process).
#include <gtest/gtest.h>
#include <config.h>
#include <zeesdr/config_repair.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <json.hpp>
#include <memory>
#include <thread>
#include <vector>
#include <zeesdr/log_sink.h>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace fs = std::filesystem;
using nlohmann::json;
using zeesdr::config::defaultConfig;
using zeesdr::config::repair;

namespace {

json repaired(json conf) {
    repair(conf, defaultConfig());
    return conf;
}

fs::path tempDir(const char* tag) {
    auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    fs::path p = fs::temp_directory_path() / ("zeesdr_cfg_" + std::string(tag) + "_" + std::to_string(stamp));
    fs::create_directories(p);
    return p;
}

// Polls `pred` until it is true or `limit` has passed. A wall-clock deadline, not an iteration count: sleep_for(10 ms)
// lasts 15 ms or much more on a loaded machine, so a counted loop silently gets several times shorter or longer.
template <class Pred>
bool waitUntil(Pred pred, std::chrono::milliseconds limit = std::chrono::seconds(30)) {
    const auto end = std::chrono::steady_clock::now() + limit;
    while (!pred()) {
        if (std::chrono::steady_clock::now() >= end) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return true;
}

std::string u8(const fs::path& p) {
    std::u8string s = p.u8string();
    return std::string(s.begin(), s.end());
}

}  // namespace

// Phase 4a M1: the defaults are built from the bundled module list, every instance as {"module", "enabled"} (upstream's
// legacy string form is gone from the defaults), so repair has nothing to change in them.
TEST(ConfigRepair, DefaultsNeedNoRepair) {
    json conf = defaultConfig();
    EXPECT_FALSE(repair(conf, defaultConfig()));
    EXPECT_EQ(conf, defaultConfig());
    EXPECT_EQ(conf["moduleInstances"]["Radio"], (json{{"module", "radio"}, {"enabled", true}}));
    EXPECT_EQ(conf["moduleInstances"]["Audio Sink"], (json{{"module", "audio_sink"}, {"enabled", true}}));
}

TEST(ConfigRepair, WrongTypedTopLevelValuesGetDefaults) {
    json c = repaired({{"frequency", "abc"}, {"source", 7}, {"fftSize", "big"}, {"invertIQ", 1}, {"modules", "x"}});
    EXPECT_EQ(c["frequency"], defaultConfig()["frequency"]);
    EXPECT_EQ(c["source"], "");
    EXPECT_EQ(c["fftSize"], 65536);
    EXPECT_EQ(c["invertIQ"], false);
    EXPECT_EQ(c["modules"], defaultConfig()["modules"]);
}

TEST(ConfigRepair, AnyNumberIsAcceptedForANumericDefault) {
    json c = repaired({{"frequency", 145000000}, {"fftRate", 30.5}, {"decimation", 2u}});
    EXPECT_EQ(c["frequency"], 145000000);
    EXPECT_EQ(c["fftRate"], 30.5);
    EXPECT_EQ(c["decimation"], 2u);
}

TEST(ConfigRepair, NonObjectRootIsReset) {
    for (json bad : {json::array({1}), json("text"), json(5), json(nullptr), json(true)}) {
        json c = repaired(bad);
        ASSERT_TRUE(c.is_object()) << bad.dump();
        EXPECT_EQ(c["frequency"], defaultConfig()["frequency"]) << bad.dump();
        EXPECT_EQ(c["moduleInstances"]["Radio"]["module"], "radio") << bad.dump();
    }
}

TEST(ConfigRepair, ModuleInstancesShape) {
    // Not an object at all: defaults
    EXPECT_EQ(repaired({{"moduleInstances", "radio"}})["moduleInstances"]["Radio"]["module"], "radio");

    json c = repaired({{"moduleInstances",
                        {{"Radio", {{"module", "radio"}, {"enabled", "yes"}}},  // bad enabled -> true
                         {"Off", {{"module", "radio"}, {"enabled", false}}},    // kept
                         {"Legacy", "audio_sink"},                              // upstream string form
                         {"NoModule", {{"enabled", true}}},                     // dropped
                         {"NumModule", {{"module", 5}}},                        // dropped
                         {"Number", 7},                                         // dropped
                         {"Array", json::array()},                              // dropped
                         {"NoEnabled", {{"module", "radio"}}}}}});              // enabled added
    const json& mi = c["moduleInstances"];
    EXPECT_EQ(mi["Radio"], (json{{"module", "radio"}, {"enabled", true}}));
    EXPECT_EQ(mi["Off"], (json{{"module", "radio"}, {"enabled", false}}));
    EXPECT_EQ(mi["Legacy"], (json{{"module", "audio_sink"}, {"enabled", true}}));
    EXPECT_EQ(mi["NoEnabled"], (json{{"module", "radio"}, {"enabled", true}}));
    for (const char* gone : {"NoModule", "NumModule", "Number", "Array"}) EXPECT_FALSE(mi.contains(gone)) << gone;
}

TEST(ConfigRepair, UnknownKeysRemovedMissingKeysAdded) {
    json c = repaired({{"bogus", 1}});
    EXPECT_FALSE(c.contains("bogus"));
    EXPECT_TRUE(c.contains("streams"));
    EXPECT_TRUE(c["streams"].is_object());
}

TEST(ConfigRepair, StreamsMustBeAnObjectOfObjects) {
    json c = repaired({{"streams", {{"Radio", 5}, {"Ok", {{"sink", "None"}}}}}});
    EXPECT_FALSE(c["streams"].contains("Radio"));  // dropped: SinkManager would index into it
    EXPECT_EQ(c["streams"]["Ok"]["sink"], "None");
    EXPECT_TRUE(repaired({{"streams", json::array()}})["streams"].is_object());
}

// ConfigManager::save serialises before touching the file (invalid UTF-8 is replaced, never thrown) and replaces the
// file atomically through a temporary that does not outlive a successful save.
TEST(ConfigManagerSave, InvalidUtf8IsReplacedAndTempFileRemoved) {
    const fs::path dir = tempDir("save");
    const fs::path file = dir / "config.json";
    {
        std::ofstream(file) << R"({"old": true})";
    }
    ConfigManager cm;
    cm.setPath(u8(dir / "config.json"));
    cm.conf = {{"name", "R\xFF\xFE"}, {"n", 1}};
    ASSERT_NO_THROW(cm.save());

    json back;
    {
        std::ifstream f(file);
        ASSERT_NO_THROW(f >> back);
    }
    EXPECT_EQ(back["n"], 1);
    EXPECT_EQ(back["name"], "R\xEF\xBF\xBD\xEF\xBF\xBD");
    EXPECT_FALSE(fs::exists(dir / "config.json.tmp"));
    std::error_code ec;
    fs::remove_all(dir, ec);
}

// A save that cannot write (the target is a directory) logs instead of throwing or destroying anything.
TEST(ConfigManagerSave, FailedSaveDoesNotThrow) {
    const fs::path dir = tempDir("savefail");
    fs::create_directories(dir / "config.json");  // a directory where the file should be
    ConfigManager cm;
    cm.setPath(u8(dir / "config.json"));
    cm.conf = {{"n", 1}};
    EXPECT_NO_THROW(cm.save());
    EXPECT_TRUE(fs::is_directory(dir / "config.json"));
    EXPECT_FALSE(fs::exists(dir / "config.json.tmp"));
    std::error_code ec;
    fs::remove_all(dir, ec);
}

// load() of a path that is not a regular file must not leave the config mutex locked.
TEST(ConfigManagerSave, LoadOfDirectoryReleasesLock) {
    const fs::path dir = tempDir("loaddir");
    fs::create_directories(dir / "config.json");
    auto* cm = new ConfigManager();  // leaked: a thread may stay blocked on its mutex if the test fails
    cm->setPath(u8(dir / "config.json"));
    cm->load(json::object());
    auto acquired = std::make_shared<std::atomic<bool>>(false);
    std::thread([cm, acquired] {
        cm->acquire();
        cm->release();
        *acquired = true;
    }).detach();
    waitUntil([&] { return acquired->load(); });
    EXPECT_TRUE(*acquired) << "load() returned with the config mutex held";
    std::error_code ec;
    fs::remove_all(dir, ec);
}

// Colour children are drawn by the UI as-is: each must be a "#RRGGBB" / "#RRGGBBAA" string.
TEST(ConfigRepair, ColorChildrenTypeChecked) {
    json conf = defaultConfig();
    conf["bandColors"]["amateur"] = 5;
    conf["bandColors"]["custom"] = "#12345";
    conf["vfoColors"]["Radio"] = json::array();
    conf["vfoColors"]["X"] = "#a1b2c3";
    conf["vfoColors"]["Y"] = "#A1B2C3d4";
    conf["vfoColors"]["Z"] = "#GGGGGG";
    json out = repaired(conf);
    EXPECT_EQ(out["bandColors"]["amateur"], defaultConfig()["bandColors"]["amateur"]);
    EXPECT_FALSE(out["bandColors"].contains("custom"));
    EXPECT_FALSE(out["vfoColors"].contains("Radio"));
    EXPECT_EQ(out["vfoColors"]["X"], "#a1b2c3");
    EXPECT_EQ(out["vfoColors"]["Y"], "#A1B2C3d4");
    EXPECT_FALSE(out["vfoColors"].contains("Z"));
}

// A save that fails (the parent is a file) is retried by the autosave thread once the problem is gone.
TEST(ConfigManagerSave, FailedSaveIsRetriedByAutosave) {
    const fs::path dir = tempDir("retry");
    const fs::path parent = dir / "blocked";
    { std::ofstream(parent) << "x"; }  // a file where the parent directory should be
    ConfigManager cm;
    cm.setPath(u8(parent / "config.json"));
    cm.conf = {{"n", 1}};
    cm.enableAutoSave();
    cm.acquire();
    cm.release(true);  // marks the config changed
    std::this_thread::sleep_for(std::chrono::milliseconds(1500));  // at least one failed pass
    EXPECT_FALSE(fs::exists(parent / "config.json"));
    fs::remove(parent);
    fs::create_directories(parent);
    const bool saved = waitUntil([&] { return fs::exists(parent / "config.json"); });

    cm.disableAutoSave();
    EXPECT_TRUE(saved) << "the failed save was not retried";
    std::error_code ec;
    fs::remove_all(dir, ec);
}

TEST(ConfigManagerSave, SetPathNeverThrows) {
    ConfigManager cm;
    EXPECT_NO_THROW(cm.setPath(std::string(70000, 'a')));
    cm.conf = {{"n", 1}};
    EXPECT_NO_THROW(cm.save());
    ConfigManager empty;  // no path at all: must not write a stray ".tmp" in the working directory
    EXPECT_NO_THROW(empty.save());
    EXPECT_FALSE(fs::exists(".tmp"));
}

// Test seam defined in config.cpp: steady-clock ms of every ConfigManager::save attempt (process-wide).
std::vector<long long> zsdrSaveAttemptTimesMs();

namespace {
std::atomic<int> g_saveErrors{0}, g_saveInfos{0};
void countSaveLogs(flog::Type type, const std::string& message) {
    if (type == flog::TYPE_ERROR && message.find("Could not save config") != std::string::npos) g_saveErrors++;
    if (type == flog::TYPE_INFO && message.find("saved again") != std::string::npos) g_saveInfos++;
}
}  // namespace

// A failure that persists must not flood the log (each error line becomes a LOG event) nor re-dump the JSON every
// second: one error line for the first failure, retries back off 1, 2, 4 ... seconds.
TEST(ConfigManagerSave, PersistentFailureLogsOnceAndBacksOff) {
    const fs::path dir = tempDir("backoff");
    const fs::path parent = dir / "blocked";
    { std::ofstream(parent) << "x"; }
    g_saveErrors = 0;
    g_saveInfos = 0;
    flog::zeesdrSetSink(&countSaveLogs);
    const size_t before = zsdrSaveAttemptTimesMs().size();
    {
        ConfigManager cm;
        cm.setPath(u8(parent / "config.json"));
        cm.conf = {{"n", 1}};
        cm.acquire();
        cm.release(true);
        cm.enableAutoSave();
        std::vector<long long> t;
        waitUntil([&] {
            auto all = zsdrSaveAttemptTimesMs();
            t.assign(all.begin() + before, all.end());
            return t.size() >= 4;
        });
        ASSERT_GE(t.size(), 4u) << "expected several retries";
        // Lower bounds only: load can stretch a gap but never shorten it, so these cannot flake the way comparing one
        // measured gap with another did. The back-off is 1, 2, 4 s (50 ms of slack for the clock).
        EXPECT_GE(t[1] - t[0], 950) << "first retry came too early";
        EXPECT_GE(t[2] - t[1], 1950) << "second retry gap did not double";
        EXPECT_GE(t[3] - t[2], 3950) << "third retry gap did not double again";
        EXPECT_EQ(g_saveErrors.load(), 1) << "only the first failure may be logged";
        fs::remove(parent);  // recovery is logged once
        fs::create_directories(parent);
        waitUntil([&] { return fs::exists(parent / "config.json"); });
        EXPECT_TRUE(fs::exists(parent / "config.json"));
        cm.disableAutoSave();
    }
    flog::zeesdrSetSink(nullptr);
    EXPECT_EQ(g_saveInfos.load(), 1);
    std::error_code ec;
    fs::remove_all(dir, ec);
}

namespace {
// `depth` nested arrays as the value of `key` inside an otherwise valid config object.
std::string nestedConfig(const char* key, size_t depth) {
    std::string s = std::string("{\"fftSize\": 8192, \"") + key + "\": ";
    s.append(depth, '[');
    s.append(depth, ']');
    s += "}";
    return s;
}

std::vector<fs::path> corruptBackups(const fs::path& dir) {
    std::vector<fs::path> out;
    for (const auto& e : fs::directory_iterator(dir)) {
        if (e.path().filename().string().rfind("config.json.corrupt-", 0) == 0) out.push_back(e.path());
    }
    std::sort(out.begin(), out.end());
    return out;
}

std::atomic<int> g_corruptWarnings{0};
void countCorruptLogs(flog::Type type, const std::string& message) {
    if (type == flog::TYPE_WARNING && message.find("corrupt") != std::string::npos) g_corruptWarnings++;
}
}  // namespace

// A config.json nested deeper than 64 levels is treated as corrupt: copying or dumping such a tree recurses once per
// level and overflowed the stack (crash on every start). Defaults are loaded and the bad file is kept as a backup.
TEST(ConfigManagerLoad, OverDeepFileIsTreatedAsCorrupt) {
    for (size_t depth : {size_t(3000), size_t(200000)}) {
        const fs::path dir = tempDir("deep");
        { std::ofstream(dir / "config.json", std::ios::binary) << nestedConfig("streams", depth); }
        ConfigManager cm;
        cm.setPath(u8(dir / "config.json"));
        const json def = {{"fftSize", 65536}, {"streams", json::object()}};
        cm.load(def);
        EXPECT_TRUE(cm.conf == def) << "depth " << depth << ": the over-deep config was not replaced by the defaults";
        cm.conf = json::object();  // never print or copy a deep tree in the test either
        json back;
        {
            std::ifstream f(dir / "config.json");
            ASSERT_NO_THROW(f >> back);
        }
        EXPECT_EQ(back["fftSize"], 65536);
        auto backups = corruptBackups(dir);
        ASSERT_EQ(backups.size(), 1u) << "depth " << depth;
        EXPECT_EQ(fs::file_size(backups[0]), nestedConfig("streams", depth).size());
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
}

// Nesting up to the limit is still a valid config.
TEST(ConfigManagerLoad, NestingAtTheLimitIsAccepted) {
    const fs::path dir = tempDir("limit");
    { std::ofstream(dir / "config.json", std::ios::binary) << nestedConfig("streams", 63); }  // 64 with the root
    ConfigManager cm;
    cm.setPath(u8(dir / "config.json"));
    cm.load(json::object());
    EXPECT_EQ(cm.conf["fftSize"], 8192);
    EXPECT_TRUE(corruptBackups(dir).empty());
    std::error_code ec;
    fs::remove_all(dir, ec);
}

// An unparseable config is renamed to "<name>.corrupt-<YYYYMMDD-HHMMSS>" before the defaults are written (only the
// newest three backups are kept) and a warning is logged.
TEST(ConfigManagerLoad, CorruptFileIsBackedUpNewestThreeKept) {
    const fs::path dir = tempDir("backup");
    for (const char* old : {"config.json.corrupt-20200101-000000", "config.json.corrupt-20200102-000000",
                            "config.json.corrupt-20200103-000000"}) {
        std::ofstream(dir / old) << "old";
    }
    { std::ofstream(dir / "config.json", std::ios::binary) << "{\"fftSize\": 8192, broken"; }
    g_corruptWarnings = 0;
    flog::zeesdrSetSink(&countCorruptLogs);
    ConfigManager cm;
    cm.setPath(u8(dir / "config.json"));
    cm.load(json{{"fftSize", 65536}});
    flog::zeesdrSetSink(nullptr);
    EXPECT_EQ(cm.conf["fftSize"], 65536);
    EXPECT_GE(g_corruptWarnings.load(), 1);
    auto backups = corruptBackups(dir);
    ASSERT_EQ(backups.size(), 3u);
    EXPECT_EQ(backups[0].filename(), "config.json.corrupt-20200102-000000");  // the oldest was removed
    EXPECT_EQ(backups[1].filename(), "config.json.corrupt-20200103-000000");
    const std::string newest = backups[2].filename().string();
    ASSERT_EQ(newest.size(), std::string("config.json.corrupt-YYYYMMDD-HHMMSS").size()) << newest;
    std::string kept;
    {
        std::ifstream f(backups[2], std::ios::binary);
        kept.assign(std::istreambuf_iterator<char>(f), {});
    }
    EXPECT_EQ(kept, "{\"fftSize\": 8192, broken");
    std::error_code ec;
    fs::remove_all(dir, ec);
}

// A corrupt config that cannot be renamed (another process holds it without delete sharing) must not be overwritten
// with the defaults: the manager runs on the defaults in memory and refuses every save for this session.
TEST(ConfigManagerLoad, CorruptFileThatCannotBeRenamedIsNotOverwritten) {
    const fs::path dir = tempDir("norename");
    const std::string broken = "{\"fftSize\": 8192, broken";
    { std::ofstream(dir / "config.json", std::ios::binary) << broken; }
    HANDLE h = CreateFileW((dir / "config.json").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);  // no FILE_SHARE_DELETE: rename fails, reading works
    ASSERT_NE(h, INVALID_HANDLE_VALUE);
    ConfigManager cm;
    cm.setPath(u8(dir / "config.json"));
    cm.load(json{{"fftSize", 65536}});
    CloseHandle(h);
    EXPECT_EQ(cm.conf["fftSize"], 65536);
    EXPECT_TRUE(corruptBackups(dir).empty());
    cm.save();  // the handle is gone, but this session must still not overwrite the user's file
    std::string kept;
    {
        std::ifstream f(dir / "config.json", std::ios::binary);
        kept.assign(std::istreambuf_iterator<char>(f), {});
    }
    EXPECT_EQ(kept, broken);
    std::error_code ec;
    fs::remove_all(dir, ec);
}

// Only "<name>.corrupt-YYYYMMDD-HHMMSS" files are pruned; a user's own "config.json.corrupt-keep" is never deleted.
TEST(ConfigManagerLoad, OnlyStampedBackupsArePruned) {
    const fs::path dir = tempDir("prune");
    for (const char* old : {"config.json.corrupt-20200101-000000", "config.json.corrupt-20200102-000000",
                            "config.json.corrupt-20200103-000000", "config.json.corrupt-keep",
                            "config.json.corrupt-2020010-0000000", "config.json.corrupt-20200101-00000x"}) {
        std::ofstream(dir / old) << "old";
    }
    { std::ofstream(dir / "config.json", std::ios::binary) << "not json"; }
    ConfigManager cm;
    cm.setPath(u8(dir / "config.json"));
    cm.load(json{{"fftSize", 65536}});
    EXPECT_FALSE(fs::exists(dir / "config.json.corrupt-20200101-000000"));
    EXPECT_TRUE(fs::exists(dir / "config.json.corrupt-20200102-000000"));
    EXPECT_TRUE(fs::exists(dir / "config.json.corrupt-keep"));
    EXPECT_TRUE(fs::exists(dir / "config.json.corrupt-2020010-0000000"));
    EXPECT_TRUE(fs::exists(dir / "config.json.corrupt-20200101-00000x"));
    std::error_code ec;
    fs::remove_all(dir, ec);
}

// ---- Core IQ front end settings (pure config load; the live settings are in test_core_iq.cpp) ----

TEST(CoreIqConfig, LoadsSdrppValues) {
    const zeesdr::config::IqConfig c =
        zeesdr::config::loadIqConfig({{"decimation", 8}, {"invertIQ", true}, {"iqCorrection", true}});
    EXPECT_TRUE(c.dcBlock);
    EXPECT_TRUE(c.invert);
    EXPECT_EQ(c.decimation, 8);
    EXPECT_TRUE(c.warnings.empty()) << c.warnings.front();

    const zeesdr::config::IqConfig d = zeesdr::config::loadIqConfig(defaultConfig());
    EXPECT_FALSE(d.dcBlock);
    EXPECT_FALSE(d.invert);
    EXPECT_EQ(d.decimation, 1);
    EXPECT_TRUE(d.warnings.empty());
}

TEST(CoreIqConfig, BadDecimationRepaired) {
    const zeesdr::config::IqConfig c = zeesdr::config::loadIqConfig({{"decimation", 3}});
    EXPECT_EQ(c.decimation, 1);
    ASSERT_EQ(c.warnings.size(), 1u);
    EXPECT_NE(c.warnings.front().find("decimation"), std::string::npos) << c.warnings.front();

    for (const json& bad : {json{{"decimation", "x"}}, json::object(), json{{"decimation", 128}}, json{{"decimation", 0}},
                            json{{"decimation", -4}}, json{{"decimation", 4.5}}}) {
        EXPECT_EQ(zeesdr::config::loadIqConfig(bad).decimation, 1) << bad.dump();
    }
    // Every power of two SDR++ offers is kept
    for (int d : {1, 2, 4, 8, 16, 32, 64}) {
        const zeesdr::config::IqConfig ok = zeesdr::config::loadIqConfig({{"decimation", d}});
        EXPECT_EQ(ok.decimation, d);
        EXPECT_TRUE(ok.warnings.empty()) << d;
    }
    // Wrong-typed flags are off (config::repair has normally replaced them already)
    const zeesdr::config::IqConfig flags = zeesdr::config::loadIqConfig({{"invertIQ", 1}, {"iqCorrection", "yes"}});
    EXPECT_FALSE(flags.invert);
    EXPECT_FALSE(flags.dcBlock);
}

// ---- Bundled modules (P16): a config written by an older version gains the modules bundled since ----

namespace {
// A 1c-style config: everything but rtl_tcp_source, repaired as Engine::init does.
json config1c() {
    json c = repaired(json::object());
    c["modules"] = json::array({"file_source.dll", "rtl_sdr_source.dll", "radio.dll", "audio_sink.dll"});
    c["moduleInstances"].erase("RTL-TCP Source");
    return c;
}
size_t countModule(const json& modules, const std::string& file) {
    return static_cast<size_t>(std::count(modules.begin(), modules.end(), json(file)));
}
}  // namespace

TEST(Config, AddsMissingBundledModules) {
    json c = config1c();
    ASSERT_EQ(countModule(c["modules"], "rtl_tcp_source.dll"), 0u);
    EXPECT_TRUE(zeesdr::config::ensureBundledModules(c));
    EXPECT_EQ(countModule(c["modules"], "rtl_tcp_source.dll"), 1u);
    // Appended after the user's own list, in bundling order: rtl_tcp_source (1d), recorder and scanner (3a), then the
    // rigctl server (3b; its instance exists, but it listens only once the user turns it on), then the pager decoder
    // and the VOR receiver (4a; their instances are added turned off), then the network sink (3c; it only offers the
    // "Network" sound output, which sends nothing until the user turns it on), then the Signal Finder (5a; turned off), then the IQ exporter (3c; sends nothing until the user turns it on)
    ASSERT_GE(c["modules"].size(), 13u);
    EXPECT_EQ(c["modules"][c["modules"].size() - 13], "rtl_tcp_source.dll") << "appended after the user's own list";
    EXPECT_EQ(c["modules"][c["modules"].size() - 12], "recorder.dll");
    EXPECT_EQ(c["modules"][c["modules"].size() - 11], "scanner.dll");
    EXPECT_EQ(c["modules"][c["modules"].size() - 10], "rigctl_server.dll");
    EXPECT_EQ(c["modules"][c["modules"].size() - 9], "pager_decoder.dll");
    EXPECT_EQ(c["modules"][c["modules"].size() - 8], "vor_receiver.dll");
    EXPECT_EQ(c["modules"][c["modules"].size() - 7], "meteor_demodulator.dll");  // Phase 4b: the Meteor picture decoder, added turned off
    EXPECT_EQ(c["modules"][c["modules"].size() - 6], "network_sink.dll");
    EXPECT_EQ(c["modules"][c["modules"].size() - 5], "signal_finder.dll");  // Phase 5a: ZeeSDR own module, added turned off
    EXPECT_EQ(c["modules"][c["modules"].size() - 4], "iq_exporter.dll");
    EXPECT_EQ(c["modules"][c["modules"].size() - 3], "sstv_decoder.dll");
    EXPECT_EQ(c["modules"][c["modules"].size() - 2], "aprs_decoder.dll");
    EXPECT_EQ(c["modules"].back(), "satellite_predictor.dll");  // Phase 4c: the Satellite Predictor (ZeeSDR own, no thread, no DSP), added turned off; Phase 4b: the SSTV picture and APRS packet decoders before it
    EXPECT_EQ(c["moduleInstances"]["Satellite Predictor"], (json{{"module", "satellite_predictor"}, {"enabled", false}}));
    EXPECT_EQ(c["moduleInstances"]["APRS Decoder"], (json{{"module", "aprs_decoder"}, {"enabled", false}}));
    EXPECT_EQ(c["moduleInstances"]["SSTV Decoder"], (json{{"module", "sstv_decoder"}, {"enabled", false}}));
    EXPECT_EQ(c["moduleInstances"]["IQ Exporter"], (json{{"module", "iq_exporter"}, {"enabled", true}}));
    EXPECT_EQ(c["moduleInstances"]["Signal Finder"], (json{{"module", "signal_finder"}, {"enabled", false}}));
    EXPECT_EQ(c["moduleInstances"]["Network Sink"], (json{{"module", "network_sink"}, {"enabled", true}}));
    EXPECT_EQ(c["moduleInstances"]["Pager Decoder"], (json{{"module", "pager_decoder"}, {"enabled", false}}));
    EXPECT_EQ(c["moduleInstances"]["VOR Receiver"], (json{{"module", "vor_receiver"}, {"enabled", false}}));
    EXPECT_EQ(c["moduleInstances"]["Meteor Decoder"], (json{{"module", "meteor_demodulator"}, {"enabled", false}}));
    EXPECT_EQ(c["moduleInstances"]["Rigctl Server"], (json{{"module", "rigctl_server"}, {"enabled", true}}));
    EXPECT_EQ(c["moduleInstances"]["Recorder"], (json{{"module", "recorder"}, {"enabled", true}}));
    EXPECT_EQ(c["moduleInstances"]["Scanner"], (json{{"module", "scanner"}, {"enabled", true}}));
    ASSERT_TRUE(c["moduleInstances"].contains("RTL-TCP Source")) << c["moduleInstances"].dump();
    EXPECT_EQ(c["moduleInstances"]["RTL-TCP Source"], (json{{"module", "rtl_tcp_source"}, {"enabled", true}}));
    // The modules that were listed keep their order and their instances
    EXPECT_EQ(c["modules"][0], "file_source.dll");
    EXPECT_EQ(c["moduleInstances"]["Radio"]["module"], "radio");
}

TEST(Config, KeepsDisabledBundledInstance) {
    json c = config1c();
    c["moduleInstances"]["RTL-TCP Source"] = {{"module", "rtl_tcp_source"}, {"enabled", false}};
    zeesdr::config::ensureBundledModules(c);
    EXPECT_EQ(countModule(c["modules"], "rtl_tcp_source.dll"), 1u);
    EXPECT_EQ(c["moduleInstances"]["RTL-TCP Source"]["enabled"], false);
    size_t tcpInstances = 0;
    for (const auto& [name, inst] : c["moduleInstances"].items())
        if (inst["module"] == "rtl_tcp_source") tcpInstances++;
    EXPECT_EQ(tcpInstances, 1u);
}

TEST(Config, DoesNotClobberTakenName) {
    json c = config1c();
    c["moduleInstances"]["RTL-TCP Source"] = {{"module", "radio"}, {"enabled", true}};
    const json before = c["moduleInstances"];
    zeesdr::config::ensureBundledModules(c);
    EXPECT_EQ(countModule(c["modules"], "rtl_tcp_source.dll"), 1u);
    EXPECT_EQ(c["moduleInstances"], before) << "the user's instance stays, and no second instance is added";
}

TEST(Config, EnsureBundledIsIdempotent) {
    json c = config1c();
    EXPECT_TRUE(zeesdr::config::ensureBundledModules(c));
    const json once = c;
    EXPECT_FALSE(zeesdr::config::ensureBundledModules(c));
    EXPECT_EQ(c, once);
    // A fresh default config already has everything
    json d = repaired(json::object());
    EXPECT_FALSE(zeesdr::config::ensureBundledModules(d));
    EXPECT_EQ(countModule(d["modules"], "rtl_tcp_source.dll"), 1u);
    EXPECT_EQ(d["moduleInstances"]["RTL-TCP Source"]["module"], "rtl_tcp_source");
}

TEST(Config, DeletedInstanceOfListedModuleStaysDeleted) {
    json c = repaired(json::object());
    c["moduleInstances"].erase("RTL-TCP Source");  // the user deleted it; the module is still listed
    EXPECT_FALSE(zeesdr::config::ensureBundledModules(c));
    EXPECT_FALSE(c["moduleInstances"].contains("RTL-TCP Source"));
}

// ABI v3: zse_select_vfo saves "selectedVfo"; zse_init selects it again when that VFO exists.
TEST(AbiV3, SelectedVfoRestoredAtInit) {
    using zeesdr::config::selectedVfoToRestore;
    json conf = defaultConfig();
    ASSERT_TRUE(conf.contains("selectedVfo"));
    EXPECT_EQ(conf["selectedVfo"], "");
    conf["selectedVfo"] = "Radio 2";
    repair(conf, defaultConfig());
    EXPECT_EQ(conf["selectedVfo"], "Radio 2") << "repair must keep selectedVfo (a known config key)";

    const std::vector<std::string> vfos = {"Radio", "Radio 2"};
    conf["selectedVfo"] = "Radio 2";
    EXPECT_EQ(selectedVfoToRestore(conf, vfos), std::optional<std::string>("Radio 2"));
    conf["selectedVfo"] = "Gone";
    EXPECT_EQ(selectedVfoToRestore(conf, vfos), std::nullopt);  // an absent VFO leaves the default
    conf["selectedVfo"] = "";
    EXPECT_EQ(selectedVfoToRestore(conf, vfos), std::nullopt);
    conf["selectedVfo"] = 5;
    EXPECT_EQ(selectedVfoToRestore(conf, vfos), std::nullopt);
    conf.erase("selectedVfo");
    EXPECT_EQ(selectedVfoToRestore(conf, vfos), std::nullopt);
    EXPECT_EQ(selectedVfoToRestore(json::array(), vfos), std::nullopt);
}
