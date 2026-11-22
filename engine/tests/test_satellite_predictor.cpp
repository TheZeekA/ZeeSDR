// SPDX-License-Identifier: GPL-3.0-or-later
// Satellite Predictor module (engine/zeesdr_modules/satellite_predictor, Phase 4c Task 3) against the shared module engine.
// Satellites are synthetic (hand-made TLEs on equatorial and slightly inclined circular orbits, epoch April 2026); nothing
// here touches the network, the clock or a file. The module is left as it was found (disabled).
#include "module_env.h"
#include <zeesdr/config_repair.h>
#include <zeesdr/methods/method_registry.h>
#include <zeesdr/orbit/passes.h>
#include <zeesdr/settings/lint.h>
#include <zeesdr/settings/registry.h>
#include <atomic>
#include <chrono>
#include <cmath>
#include <limits>
#include <cstdio>
#include <string>
#include <thread>

using namespace abitest;
using namespace std::chrono_literals;
using nlohmann::json;
namespace orb = zeesdr::orbit;

namespace {

constexpr const char* kOwner = "Satellite Predictor";
constexpr const char* kFrom = "2026-04-10T00:00:00Z";

json call(const char* method, const json& params = json::object(), zse_status* status = nullptr, std::string* err = nullptr) {
    const std::string p = params.dump();
    std::string buf(1 << 16, '\0');
    size_t needed = 0;
    zse_status s = zse_call(kOwner, method, p.c_str(), buf.data(), buf.size(), &needed);
    if (s == ZSE_ERR_BUFFER_TOO_SMALL) {
        buf.assign(needed + 64, '\0');
        s = zse_call(kOwner, method, p.c_str(), buf.data(), buf.size(), &needed);
    }
    if (status) *status = s;
    if (err && s != ZSE_OK) *err = zse_last_error();
    return s == ZSE_OK ? json::parse(buf.c_str(), nullptr, false) : json();
}

std::string checksummed(std::string body68) {
    int sum = 0;
    for (char c : body68) {
        if (c >= '0' && c <= '9') sum += c - '0';
        else if (c == '-') sum += 1;
    }
    return body68 + static_cast<char>('0' + sum % 10);
}

// Three-line TLE text for a hand-made orbit (no drag), epoch 2026 day `day`
std::string tleText(int cat, const char* name, double incl, double revPerDay, double day = 100.0, bool withName = true) {
    char b1[100], b2[100];
    std::snprintf(b1, sizeof b1, "1 %05dU 26001A   26%012.8f  .00000000  00000-0  00000-0 0 %4d", cat, day, 1);
    std::snprintf(b2, sizeof b2, "2 %05d %8.4f %8.4f 0000000 %8.4f %8.4f %11.8f%5d", cat, incl, 0.0, 0.0, 0.0, revPerDay, 1);
    return (withName ? std::string(name) + "\n" : std::string()) + checksummed(b1) + "\n" + checksummed(b2) + "\n";
}

zse_status loadText(const std::string& text, json* result = nullptr, int maxSats = 64) {
    zse_status s;
    json r = call("load", {{"text", text}, {"maxSats", maxSats}}, &s);
    if (result) *result = r;
    return s;
}

json info() {
    zse_status s;
    json j = call("info", {}, &s);
    EXPECT_EQ(s, ZSE_OK) << zse_last_error();
    return j.is_object() ? j : json::object();
}

json testHook() {
    zse_status s;
    json j = call("_test", {}, &s);
    EXPECT_EQ(s, ZSE_OK) << zse_last_error();
    return j.is_object() ? j : json::object();
}

bool enabledInList() {
    auto mods = fetchJson([](char* b, size_t c, size_t* n) { return zse_list_modules(b, c, n); });
    for (const auto& m : mods)
        if (m.contains("instanceInfo"))
            for (const auto& i : m["instanceInfo"])
                if (i.value("name", std::string()) == kOwner) return i.value("enabled", true);
    ADD_FAILURE() << "no Satellite Predictor instance";
    return true;
}

bool observerSet() { return testHook().value("hasObserver", false); }

void setObserver(double lat = 0.0, double lon = 0.0) {
    zse_status s;
    call("setObserver", {{"lat", lat}, {"lon", lon}, {"altM", 0}}, &s);
    ASSERT_EQ(s, ZSE_OK) << zse_last_error();
}

// An equatorial satellite and a few more, all at epoch 10 April 2026 00:00 UTC
const std::string kSatText = tleText(90001, "TEST ONE", 0.0, 14.0) + tleText(90002, "TEST TWO", 0.0, 14.5) + tleText(90003, "TEST THREE", 20.0, 15.0);

}  // namespace

TEST(SatPredictor, LoadCountsAcceptedAndRejected) {
    REQUIRE_ENGINE();
    json r;
    std::string bad = tleText(90004, "BAD SUM", 0.0, 14.0);
    bad[bad.find('\n') + 1 + 68] = bad[bad.find('\n') + 1 + 68] == '0' ? '1' : '0';  // wrong checksum on line 1
    const std::string text = kSatText + bad + "this is not a satellite\n1 12345U nonsense\n";
    ASSERT_EQ(loadText(text, &r), ZSE_OK) << zse_last_error();
    EXPECT_EQ(r["accepted"], 3);
    EXPECT_GE(r["rejected"].get<int>(), 2);
    EXPECT_EQ(r["ids"], json::array({90001, 90002, 90003}));
    EXPECT_EQ(r["newest"], "2026-04-10T00:00:00Z");
    EXPECT_EQ(r["oldest"], "2026-04-10T00:00:00Z");
    json i = info();
    EXPECT_EQ(i["count"], 3);
    EXPECT_EQ(i["algorithm"], "SGP4");
    EXPECT_EQ(i["newest"], "2026-04-10T00:00:00Z");
    // epochs: the oldest and newest differ when the records do
    ASSERT_EQ(loadText(tleText(90001, "A", 0.0, 14.0, 98.5) + tleText(90002, "B", 0.0, 14.0, 101.25), &r), ZSE_OK);
    EXPECT_EQ(r["oldest"], "2026-04-08T12:00:00Z");
    EXPECT_EQ(r["newest"], "2026-04-11T06:00:00Z");
    // maxSats caps the set, and load replaces the earlier set
    ASSERT_EQ(loadText(kSatText, &r, 2), ZSE_OK);
    EXPECT_EQ(r["accepted"], 2);
    EXPECT_EQ(r["rejected"], 1);
    EXPECT_EQ(info()["count"], 2);
    // a load that accepts nothing (empty, garbage, only bad lines) changes nothing: the previous set stays
    ASSERT_EQ(loadText("", &r), ZSE_OK);
    EXPECT_EQ(r["accepted"], 0);
    EXPECT_EQ(r["unchanged"], true);
    EXPECT_EQ(info()["count"], 2);
    ASSERT_EQ(loadText("garbage\n1 12345U nonsense\nmore garbage\n", &r), ZSE_OK);
    EXPECT_EQ(r["accepted"], 0);
    EXPECT_GE(r["rejected"].get<int>(), 1);
    EXPECT_EQ(info()["count"], 2);
    EXPECT_EQ(info()["newest"], "2026-04-10T00:00:00Z");
    ASSERT_EQ(loadText(kSatText), ZSE_OK);  // leave a usable set
}

TEST(SatPredictor, OversizeTextRefused) {
    REQUIRE_ENGINE();
    ASSERT_EQ(loadText(kSatText), ZSE_OK);
    std::string big(256 * 1024 + 1, ' ');
    zse_status s;
    std::string err;
    call("load", {{"text", big}}, &s, &err);
    EXPECT_EQ(s, ZSE_ERR_REJECTED);
    EXPECT_NE(err.find("too large"), std::string::npos) << err;
    EXPECT_EQ(info()["count"], 3) << "a refused load changes nothing";
    // exactly at the limit is fine
    ASSERT_EQ(loadText(std::string(256 * 1024, ' ')), ZSE_OK);
    ASSERT_EQ(loadText(kSatText), ZSE_OK);
    // bad parameters
    for (const json& p : {json{{"text", 5}}, json{{"maxSats", 4}}, json{{"text", ""}, {"maxSats", 0}}, json{{"text", ""}, {"maxSats", 65}},
                          json{{"text", ""}, {"maxSats", 1.5}}, json{{"text", ""}, {"maxSats", "9"}}, json::array()}) {
        call("load", p, &s, &err);
        EXPECT_EQ(s, ZSE_ERR_REJECTED) << p.dump();
        EXPECT_FALSE(err.empty());
    }
    EXPECT_EQ(info()["count"], 3);
}

TEST(SatPredictor, ObserverOutOfRangeRefused) {
    REQUIRE_ENGINE();
    zse_status s;
    std::string err;
    for (const json& p : {json{{"lat", 91}, {"lon", 0}}, json{{"lat", -90.5}, {"lon", 0}}, json{{"lat", 0}, {"lon", 181}}, json{{"lat", 0}, {"lon", -180.01}},
                          json{{"lat", 0}, {"lon", 0}, {"altM", 1e6}}, json{{"lat", 0}, {"lon", 0}, {"altM", -5000}}, json{{"lat", "0"}, {"lon", 0}},
                          json{{"lat", nullptr}, {"lon", 0}}, json{{"lon", 0}}, json{{"lat", 0}}, json::array(), json{{"lat", std::numeric_limits<double>::infinity()}, {"lon", 0}}}) {
        call("setObserver", p, &s, &err);
        EXPECT_EQ(s, ZSE_ERR_REJECTED) << p.dump();
        EXPECT_FALSE(err.empty()) << p.dump();
    }
    // limits themselves are fine
    for (const json& p : {json{{"lat", 90}, {"lon", 180}}, json{{"lat", -90}, {"lon", -180}, {"altM", 9000}}, json{{"lat", -41.29}, {"lon", 174.78}}}) {
        call("setObserver", p, &s);
        EXPECT_EQ(s, ZSE_OK) << p.dump();
    }
    EXPECT_TRUE(observerSet());
}

TEST(SatPredictor, PassesWithoutObserverRefusedWithSentence) {
    REQUIRE_ENGINE();
    if (observerSet()) GTEST_SKIP() << "needs its own process (ctest runs it so): an earlier test in this process already set the observer";
    ASSERT_EQ(loadText(kSatText), ZSE_OK);
    zse_status s;
    std::string err;
    call("passes", {{"ids", json::array({90001})}, {"from", kFrom}, {"hours", 24}, {"minElevation", 10}}, &s, &err);
    EXPECT_EQ(s, ZSE_ERR_REJECTED);
    EXPECT_NE(err.find("location"), std::string::npos) << err;
    call("look", {{"id", 90001}, {"time", kFrom}}, &s, &err);
    EXPECT_EQ(s, ZSE_ERR_REJECTED);
    EXPECT_NE(err.find("location"), std::string::npos) << err;
    call("track", {{"id", 90001}, {"from", kFrom}, {"to", "2026-04-10T00:10:00Z"}, {"stepS", 10}}, &s, &err);
    EXPECT_EQ(s, ZSE_ERR_REJECTED);
}

TEST(SatPredictor, TimeStringsStrict) {
    REQUIRE_ENGINE();
    ASSERT_EQ(loadText(kSatText), ZSE_OK);
    setObserver();
    zse_status s;
    for (const char* bad : {"2026-04-10 00:00:00Z", "2026-04-10T00:00:00", "2026-04-10T00:00:00+00:00", "2026-04-10T00:00:00.5Z", "2026-4-10T00:00:00Z",
                            "2026-02-30T00:00:00Z", "2026-04-10T25:00:00Z", "", "now", "1969-01-01T00:00:00Z", "2026-04-10T00:00:00Zjunk"}) {
        call("passes", {{"ids", json::array({90001})}, {"from", bad}, {"hours", 1}}, &s);
        EXPECT_EQ(s, ZSE_ERR_REJECTED) << "passes " << bad;
        call("look", {{"id", 90001}, {"time", bad}}, &s);
        EXPECT_EQ(s, ZSE_ERR_REJECTED) << "look " << bad;
        call("track", {{"id", 90001}, {"from", bad}, {"to", "2026-04-10T00:10:00Z"}, {"stepS", 10}}, &s);
        EXPECT_EQ(s, ZSE_ERR_REJECTED) << "track from " << bad;
        call("track", {{"id", 90001}, {"from", kFrom}, {"to", bad}, {"stepS", 10}}, &s);
        EXPECT_EQ(s, ZSE_ERR_REJECTED) << "track to " << bad;
    }
    call("passes", {{"ids", json::array({90001})}, {"from", 12345}, {"hours", 1}}, &s);
    EXPECT_EQ(s, ZSE_ERR_REJECTED) << "a number is not a time";
    call("look", {{"id", 90001}, {"time", kFrom}}, &s);
    EXPECT_EQ(s, ZSE_OK);
    call("track", {{"id", 90001}, {"from", kFrom}, {"to", "2026-04-10T00:10:00Z"}, {"stepS", 10}}, &s);
    EXPECT_EQ(s, ZSE_OK);
    // track end before start
    call("track", {{"id", 90001}, {"from", "2026-04-10T00:10:00Z"}, {"to", kFrom}, {"stepS", 10}}, &s);
    EXPECT_EQ(s, ZSE_ERR_REJECTED);
}

TEST(SatPredictor, ResultSizesBounded) {
    REQUIRE_ENGINE();
    // 40 satellites loaded, 32 asked for at once over 72 hours
    std::string text;
    for (int i = 0; i < 40; i++) text += tleText(91000 + i, "S", 0.0, 13.5 + 0.05 * i);
    json r;
    ASSERT_EQ(loadText(text, &r), ZSE_OK);
    ASSERT_EQ(r["accepted"], 40);
    setObserver();
    json ids = json::array();
    for (int i = 0; i < 32; i++) ids.push_back(91000 + i);
    zse_status s;
    const auto t0 = std::chrono::steady_clock::now();
    json p = call("passes", {{"ids", ids}, {"from", kFrom}, {"hours", 72}, {"minElevation", 5}}, &s);
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    ASSERT_EQ(s, ZSE_OK) << zse_last_error();
    printf("[   INFO   ] passes over 32 satellites and 72 h (debug build): %.2f s, %zu passes\n", secs, p["passes"].size());
    EXPECT_LE(p["passes"].size(), 200u);
    EXPECT_GE(p["passes"].size(), 150u) << "32 satellites at about 13 passes a day for 3 days is far more than 200: capped";
    EXPECT_EQ(p["capped"], true) << "the 200-pass cap is reported";
    EXPECT_NE(p["note"].get<std::string>().find("200"), std::string::npos);
    // the same satellite listed twice is computed once
    json one = call("passes", {{"ids", json::array({91000})}, {"from", kFrom}, {"hours", 24}, {"minElevation", 5}}, &s);
    json dup = call("passes", {{"ids", json::array({91000, 91000, 91000})}, {"from", kFrom}, {"hours", 24}, {"minElevation", 5}}, &s);
    ASSERT_EQ(s, ZSE_OK);
    EXPECT_EQ(one["passes"], dup["passes"]);
    EXPECT_FALSE(one.contains("capped"));
    for (size_t i = 1; i < p["passes"].size(); i++) EXPECT_LE(p["passes"][i - 1]["aos"].get<std::string>(), p["passes"][i]["aos"].get<std::string>());
    // 33 satellites: refused; a satellite that is not loaded: refused
    ids.push_back(91032);
    call("passes", {{"ids", ids}, {"from", kFrom}, {"hours", 1}}, &s);
    EXPECT_EQ(s, ZSE_ERR_REJECTED);
    call("passes", {{"ids", json::array({424242})}, {"from", kFrom}, {"hours", 1}}, &s);
    EXPECT_EQ(s, ZSE_ERR_REJECTED);
    call("passes", {{"ids", json::array({"91000"})}, {"from", kFrom}, {"hours", 1}}, &s);
    EXPECT_EQ(s, ZSE_ERR_REJECTED);
    // hours and elevation ranges
    for (const json& q : {json{{"hours", 0}}, json{{"hours", 73}}, json{{"hours", -1}}, json{{"hours", "24"}}, json{{"hours", 24}, {"minElevation", -1}},
                          json{{"hours", 24}, {"minElevation", 61}}}) {
        json params = {{"ids", json::array({91000})}, {"from", kFrom}};
        params.update(q);
        call("passes", params, &s);
        EXPECT_EQ(s, ZSE_ERR_REJECTED) << q.dump();
    }
    // track: 720 points fine, 721 refused, step range
    call("track", {{"id", 91000}, {"from", kFrom}, {"to", "2026-04-10T01:59:55Z"}, {"stepS", 10}}, &s);  // 720 points exactly
    EXPECT_EQ(s, ZSE_OK);
    json tr = call("track", {{"id", 91000}, {"from", kFrom}, {"to", "2026-04-10T01:59:50Z"}, {"stepS", 10}}, &s);
    ASSERT_EQ(s, ZSE_OK);
    EXPECT_EQ(tr["points"].size(), 720u);
    call("track", {{"id", 91000}, {"from", kFrom}, {"to", "2026-04-10T02:00:00Z"}, {"stepS", 10}}, &s);  // 721 points
    EXPECT_EQ(s, ZSE_ERR_REJECTED);
    call("track", {{"id", 91000}, {"from", kFrom}, {"to", "2026-04-10T00:10:00Z"}, {"stepS", 4}}, &s);
    EXPECT_EQ(s, ZSE_ERR_REJECTED);
    call("track", {{"id", 91000}, {"from", kFrom}, {"to", "2026-04-10T00:10:00Z"}, {"stepS", 61}}, &s);
    EXPECT_EQ(s, ZSE_ERR_REJECTED);
    call("track", {{"id", 91000}, {"from", kFrom}, {"to", "2026-04-10T00:10:00Z"}, {"stepS", 10.5}}, &s);
    EXPECT_EQ(s, ZSE_ERR_REJECTED);
    ASSERT_EQ(loadText(kSatText), ZSE_OK);
}

TEST(SatPredictor, AgreesWithTheLibraryAndFollowsTheContract) {
    REQUIRE_ENGINE();
    ASSERT_EQ(loadText(kSatText), ZSE_OK);
    setObserver(0.0, 0.0);
    zse_status s;
    json p = call("passes", {{"ids", json::array({90001})}, {"from", kFrom}, {"hours", 24}, {"minElevation", 10}}, &s);
    ASSERT_EQ(s, ZSE_OK) << zse_last_error();
    ASSERT_GE(p["passes"].size(), 11u);
    const json& first = p["passes"][0];
    for (const char* k : {"id", "aos", "los", "tca", "maxEl", "aosAz", "losAz", "tcaAz", "durationS"}) EXPECT_TRUE(first.contains(k)) << k;
    EXPECT_EQ(first["id"], 90001);
    // an equatorial satellite over an equatorial observer goes straight overhead
    for (const json& pass : p["passes"]) EXPECT_GT(pass["maxEl"].get<double>(), 89.5);
    // look at the highest point of the second pass: the module and the library agree, and Doppler flips sign around it
    const json& pass = p["passes"][1];
    int64_t tca;
    ASSERT_TRUE(orb::parseIsoUtc(pass["tca"].get<std::string>(), tca));
    json l = call("look", {{"id", 90001}, {"time", pass["tca"]}, {"downlinkHz", 145800000}}, &s);
    ASSERT_EQ(s, ZSE_OK) << zse_last_error();
    EXPECT_GT(l["el"].get<double>(), 89.0);
    EXPECT_LT(std::fabs(l["dopplerHz"].get<double>()), 200.0);
    EXPECT_TRUE(l.contains("sunlit"));
    EXPECT_GT(l["rangeKm"].get<double>(), 400.0);
    EXPECT_LT(l["rangeKm"].get<double>(), 1200.0);
    json before = call("look", {{"id", 90001}, {"time", orb::formatIsoUtc(tca - 120)}, {"downlinkHz", 145800000}}, &s);
    json after = call("look", {{"id", 90001}, {"time", orb::formatIsoUtc(tca + 120)}, {"downlinkHz", 145800000}}, &s);
    EXPECT_GT(before["dopplerHz"].get<double>(), 500.0);
    EXPECT_LT(after["dopplerHz"].get<double>(), -500.0);
    json none = call("look", {{"id", 90001}, {"time", orb::formatIsoUtc(tca - 120)}}, &s);
    EXPECT_EQ(none["dopplerHz"].get<double>(), 0.0) << "no downlink given: no shift";
    // in-progress: ask for a window that starts in the middle of the pass
    json mid = call("passes", {{"ids", json::array({90001})}, {"from", orb::formatIsoUtc(tca - 60)}, {"hours", 1}, {"minElevation", 10}}, &s);
    ASSERT_EQ(s, ZSE_OK);
    ASSERT_GE(mid["passes"].size(), 1u);
    EXPECT_EQ(mid["passes"][0]["inProgress"], true);
    EXPECT_EQ(mid["passes"][0]["aos"], orb::formatIsoUtc(tca - 60));
    // track points are [offset, az, el], offsets in step multiples
    json tr = call("track", {{"id", 90001}, {"from", pass["aos"]}, {"to", pass["los"]}, {"stepS", 30}}, &s);
    ASSERT_EQ(s, ZSE_OK);
    ASSERT_GE(tr["points"].size(), 10u);
    EXPECT_EQ(tr["points"][0][0], 0);
    EXPECT_EQ(tr["points"][1][0], 30);
    EXPECT_NEAR(tr["points"][0][2].get<double>(), 10.0, 1.0) << "starts at the minimum height";
    EXPECT_EQ(tr["points"][0].size(), 3u);
}

TEST(SatPredictor, NeverLogsLocationOrTle) {
    REQUIRE_ENGINE();
    Recorder rec;
    const std::string text = tleText(90555, "SECRET NAME XYZ", 0.0, 14.0);
    ASSERT_EQ(loadText(text), ZSE_OK);
    zse_status s;
    call("setObserver", {{"lat", -41.28649}, {"lon", 174.77623}, {"altM", 17}}, &s);
    ASSERT_EQ(s, ZSE_OK);
    call("passes", {{"ids", json::array({90555})}, {"from", kFrom}, {"hours", 24}, {"minElevation", 10}}, &s);
    call("look", {{"id", 90555}, {"time", kFrom}}, &s);
    call("setObserver", {{"lat", 95}, {"lon", 174.77623}}, &s);  // a refused call must not leak either
    call("load", {{"text", std::string(300000, 'x')}}, &s);
    // give the forwarder time to deliver anything it was going to
    rec.waitFor([](const Recorder::Event&) { return false; }, 700ms);
    for (const auto& e : rec.snapshot()) {
        const std::string all = e.owner + e.payload.dump();
        for (const char* secret : {"41.28", "174.77", "SECRET NAME", "90555"}) {
            EXPECT_EQ(all.find(secret), std::string::npos) << "event leaks \"" << secret << "\": " << all;
        }
    }
    ASSERT_EQ(loadText(kSatText), ZSE_OK);
}

TEST(SatPredictor, DisabledCostsNothing) {
    REQUIRE_ENGINE();
    // bundled off; the methods still answer (the constructor registers them), and no thread or block exists either way
    EXPECT_FALSE(enabledInList());
    json h = testHook();
    EXPECT_EQ(h["runningBlocks"], 0);
    EXPECT_EQ(h["threads"], 0);
    EXPECT_EQ(info()["algorithm"], "SGP4");
    ASSERT_EQ(zse_enable_instance(kOwner, 1), ZSE_OK) << zse_last_error();
    EXPECT_TRUE(enabledInList());
    h = testHook();
    EXPECT_EQ(h["runningBlocks"], 0);
    EXPECT_EQ(h["threads"], 0);
    ASSERT_EQ(zse_enable_instance(kOwner, 0), ZSE_OK);
    EXPECT_FALSE(enabledInList());
    // it owns no VFO: no VFO carries its name
    auto vfos = fetchJson([](char* b, size_t c, size_t* n) { return zse_list_vfos(b, c, n); });
    for (const auto& v : vfos) EXPECT_NE(v.value("name", std::string()), std::string(kOwner));
    // and it is not a decoder: it keeps what the config says (decodersStartOff leaves it alone)
    json conf = {{"moduleInstances", {{kOwner, {{"module", "satellite_predictor"}, {"enabled", true}}}}}};
    zeesdr::config::decodersStartOff(conf);
    EXPECT_EQ(conf["moduleInstances"][kOwner]["enabled"], true);
}

TEST(SatPredictor, ToggleWhileCallingNoDeadlock) {
    REQUIRE_ENGINE();
    ASSERT_EQ(loadText(kSatText), ZSE_OK);
    setObserver();
    std::atomic<bool> stop{false};
    std::atomic<int> calls{0}, failures{0};
    std::thread caller([&] {
        while (!stop) {
            zse_status s;
            call("look", {{"id", 90001}, {"time", kFrom}, {"downlinkHz", 437800000}}, &s);
            if (s != ZSE_OK) failures++;
            call("info", {}, &s);
            if (s != ZSE_OK) failures++;
            calls++;
        }
    });
    for (int i = 0; i < 20; i++) {
        ASSERT_EQ(zse_enable_instance(kOwner, 1), ZSE_OK);
        ASSERT_EQ(zse_enable_instance(kOwner, 0), ZSE_OK);
    }
    const auto start = std::chrono::steady_clock::now();
    while (calls < 20 && std::chrono::steady_clock::now() - start < 20s) std::this_thread::sleep_for(5ms);
    stop = true;
    caller.join();
    EXPECT_GE(calls.load(), 20) << "calls kept completing while the module was toggled";
    EXPECT_EQ(failures.load(), 0);
    EXPECT_FALSE(enabledInList());
}

TEST(Lint, SatellitePredictorOwnerClean) {
    REQUIRE_ENGINE();
    // nothing to configure engine-side (settings for this feature live in the shell): only read-only status rows, lint clean
    const auto descs = zeesdr::settings().descriptors(kOwner);
    ASSERT_EQ(descs.size(), 2u);
    for (const auto& d : descs) EXPECT_TRUE(d.readOnly) << d.key;
    for (const auto& e : zeesdr::lintOwner(kOwner, descs)) ADD_FAILURE() << e.key << ": " << e.message;
    EXPECT_TRUE(zeesdr::settings().hasOwner(kOwner));
    EXPECT_TRUE(zeesdr::methods().hasOwner(kOwner));
}
