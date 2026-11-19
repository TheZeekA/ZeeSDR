// SPDX-License-Identifier: GPL-3.0-or-later
// Rigctl server module (engine/sdrpp/misc_modules/rigctl_server, Phase 3b Task 12) against the shared module engine,
// with a real TCP client on the loopback interface. Ports come from freePort(); nothing binds a non-loopback address:
// the "other computers" scope uses the ZEESDR_TESTING override 127.0.0.2 (ruling B4). Every test turns the server off
// and restores port, allowLan, control and recorderControl.
#include "support/free_port.h"  // first: winsock2.h before windows.h
#include "module_env.h"
#include "support/iq_wav.h"
#include <zeesdr/net/listener.h>
#include <zeesdr/net/policy.h>
#include <zeesdr/settings/lint.h>
#include <zeesdr/settings/registry.h>
#include <zeesdr/view/vfo_registry.h>
#include "rigctl_proto.h"
#include <atomic>
#include <fstream>
#include <functional>
#include <iterator>
#include <random>

using namespace abitest;
using namespace std::chrono_literals;

namespace {

constexpr const char* kOwner = "Rigctl Server";

const bool g_hooks = moduletest::onPreInit([](const fs::path&) {
    SetEnvironmentVariableA("ZEESDR_RIGCTL_TEST_HOOKS", "1");
    SetEnvironmentVariableA("ZEESDR_TEST_NETWORK_BIND", "127.0.0.2");  // ruling B4: "other computers" = 127.0.0.2
});

zse_status set(const char* key, const nlohmann::json& v) { return zse_set_value(kOwner, key, v.dump().c_str()); }
zse_status hook(const nlohmann::json& p) {
    char b[64];
    size_t n = 0;
    return zse_call(kOwner, "_test", p.dump().c_str(), b, sizeof b, &n);
}
// A test-only hook; the test skips in a Release build, which has none (Phase 3b security review).
#define RIG_HOOK(...)                                                                          \
    do {                                                                                       \
        const zse_status hookStatus = hook(__VA_ARGS__);                                       \
        if (hookStatus == ZSE_ERR_NOT_FOUND) GTEST_SKIP() << "Release build: no test hooks";   \
        ASSERT_EQ(hookStatus, ZSE_OK);                                                         \
    } while (0)

nlohmann::json tel() {
    std::string buf(512, '\0');
    for (int i = 0; i < 10; i++) {
        size_t needed = 0;
        const zse_status s = zse_get_telemetry(kOwner, buf.data(), buf.size(), &needed);
        if (s == ZSE_OK) return nlohmann::json::parse(buf.c_str(), nullptr, false);
        if (s != ZSE_ERR_BUFFER_TOO_SMALL) break;
        buf.assign(needed + 64, '\0');
    }
    return nlohmann::json::object();
}
std::string telStr(const char* k) {
    auto t = tel();
    return t.contains(k) && t[k].is_string() ? t[k].get<std::string>() : std::string();
}
int telInt(const char* k) {
    auto t = tel();
    return t.contains(k) && t[k].is_number() ? t[k].get<int>() : -1;
}

bool waitUntil(const std::function<bool()>& pred, std::chrono::milliseconds timeout = 5s) {
    const auto end = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < end) {
        if (pred()) return true;
        std::this_thread::sleep_for(10ms);
    }
    return pred();
}

struct Client {
    SOCKET s = INVALID_SOCKET;
    std::string buf;
    Client(const char* ip, int port) {
        zeesdr::test::freePort();
        s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_port = htons(static_cast<u_short>(port));
        inet_pton(AF_INET, ip, &a.sin_addr);
        if (connect(s, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0) {
            closesocket(s);
            s = INVALID_SOCKET;
        }
    }
    explicit Client(int port) : Client("127.0.0.1", port) {}
    ~Client() {
        if (s == INVALID_SOCKET) return;
        linger l{1, 0};
        setsockopt(s, SOL_SOCKET, SO_LINGER, reinterpret_cast<const char*>(&l), sizeof l);
        closesocket(s);
    }
    bool ok() const { return s != INVALID_SOCKET; }
    bool send(const std::string& d) { return ::send(s, d.data(), static_cast<int>(d.size()), 0) == static_cast<int>(d.size()); }
    // Reads until `lines` newline-terminated lines are buffered (or timeout); returns them and keeps the rest.
    std::string lines(int count, std::chrono::milliseconds timeout = 3s) {
        const auto end = std::chrono::steady_clock::now() + timeout;
        for (;;) {
            size_t pos = 0;
            int found = 0;
            while (found < count) {
                const size_t nl = buf.find('\n', pos);
                if (nl == std::string::npos) break;
                pos = nl + 1;
                found++;
            }
            if (found == count) {
                std::string out = buf.substr(0, pos);
                buf.erase(0, pos);
                return out;
            }
            const auto now = std::chrono::steady_clock::now();
            if (now >= end) return "<timeout:" + buf + ">";
            WSAPOLLFD p{s, POLLRDNORM, 0};
            if (WSAPoll(&p, 1, static_cast<INT>(std::chrono::duration_cast<std::chrono::milliseconds>(end - now).count())) <= 0) continue;
            char b[4096];
            const int got = recv(s, b, sizeof b, 0);
            if (got <= 0) return "<closed:" + buf + ">";
            buf.append(b, static_cast<size_t>(got));
        }
    }
    std::string ask(const std::string& cmd, int replyLines = 1) {
        send(cmd);
        return lines(replyLines);
    }
    bool closedWithin(std::chrono::milliseconds timeout) {
        const auto end = std::chrono::steady_clock::now() + timeout;
        while (std::chrono::steady_clock::now() < end) {
            WSAPOLLFD p{s, POLLRDNORM, 0};
            if (WSAPoll(&p, 1, 50) <= 0) continue;
            char b[4096];
            const int got = recv(s, b, sizeof b, 0);
            if (got <= 0) return true;
        }
        return false;
    }
};

const fs::path& recording() {
    static const fs::path p = [] {
        const fs::path path = moduletest::root() / "rig_100000000Hz.wav";
        zeesdr::test::writeIqWav(path, zeesdr::test::makeFmTone(1024000, 1000, 5000, 1.0, 0), 1024000, false);
        return path;
    }();
    return p;
}

// Selects the File source (fixed centre 100 MHz) and turns the server on at a free port; restores everything after.
struct RigFixture {
    int port = 0;
    std::string modeBefore;
    explicit RigFixture(bool on = true) {
        set("enabled", false);
        set("allowLan", false);
        set("control", true);
        set("recorderControl", false);
        set("vfo", "");
        hook({{"idleMs", 300000}, {"partialMs", 30000}, {"taskDelayMs", 0}});
        EXPECT_EQ(zse_select_source("File"), ZSE_OK) << zse_last_error();
        EXPECT_EQ(zse_set_value("source.File", "float32", "false"), ZSE_OK);
        EXPECT_EQ(zse_set_value("source.File", "path", nlohmann::json(u8(recording())).dump().c_str()), ZSE_OK) << zse_last_error();
        EXPECT_EQ(zse_select_vfo("Radio"), ZSE_OK) << zse_last_error();
        modeBefore = moduletest::value("Radio", "mode");
        port = zeesdr::test::freePort();
        EXPECT_EQ(set("port", port), ZSE_OK) << zse_last_error();
        if (on) EXPECT_EQ(set("enabled", true), ZSE_OK) << zse_last_error();
    }
    ~RigFixture() {
        set("enabled", false);
        set("allowLan", false);
        set("control", true);
        set("recorderControl", false);
        hook({{"idleMs", 300000}, {"partialMs", 30000}, {"taskDelayMs", 0}});
        zse_set_value("Radio", "mode", modeBefore.c_str());
        zse_invoke_action("Recorder", "stop");
        zse_stop();
    }
};

double radioHz() {
    auto st = zeesdr::vfos().get("Radio");
    return st ? zeesdr::vfos().viewCenterHz.load() + st->offsetHz : NAN;
}

}  // namespace

TEST(RigctlServer, SchemaAdvancedWithHelp) {
    REQUIRE_ENGINE();
    ASSERT_TRUE(zeesdr::settings().hasOwner(kOwner)) << "rigctl_server.dll is not loaded from " << ZEESDR_TEST_MODULES_DIR;
    const auto descs = zeesdr::settings().descriptors(kOwner);
    for (const auto& err : zeesdr::lintOwner(kOwner, descs)) ADD_FAILURE() << err.key << ": " << err.message;
    std::vector<std::string> keys;
    for (const auto& d : descs) {
        keys.push_back(d.key);
        EXPECT_EQ(d.tier, zeesdr::Tier::Advanced) << d.key;
        EXPECT_FALSE(d.help.shortText.empty()) << d.key;
        if (d.readOnly) continue;
        EXPECT_FALSE(d.help.detail.empty()) << d.key;
        EXPECT_FALSE(d.help.effect.empty()) << d.key;
        EXPECT_FALSE(d.help.whenToChange.empty()) << d.key;
        EXPECT_EQ(d.help.detail.find("localhost"), std::string::npos) << d.key << ": the help says 127.0.0.1";
    }
    EXPECT_EQ(keys, (std::vector<std::string>{"enabled", "port", "allowLan", "vfo", "control", "recorderControl", "status",
                                              "clients", "address", "notice"}));
}

TEST(RigctlServer, OffByDefaultBindsNothing) {
    REQUIRE_ENGINE();
    EXPECT_EQ(moduletest::value(kOwner, "enabled"), "false") << "a fresh config starts off";
    EXPECT_EQ(moduletest::value(kOwner, "allowLan"), "false");
    EXPECT_EQ(telStr("status"), "Off.");
    EXPECT_EQ(telStr("address"), "");
    // Never probes 4532 (another program may own it): only a free port the server was pointed at, while off
    const int port = zeesdr::test::freePort();
    ASSERT_EQ(set("port", port), ZSE_OK) << zse_last_error();
    Client c(port);
    EXPECT_FALSE(c.ok()) << "something listens on the port while the server is off";
}

TEST(RigctlServer, ListensOnLoopback) {
    REQUIRE_ENGINE();
    RigFixture fx;
    const std::string addr = "127.0.0.1:" + std::to_string(fx.port);
    EXPECT_EQ(telStr("address"), addr);
    EXPECT_EQ(telStr("status"), "Listening on this computer only (" + addr + ").");
    EXPECT_EQ(set("port", 5000), ZSE_ERR_REJECTED) << "the port is locked while on";
    EXPECT_STREQ(zse_last_error(), "Turn the rigctl server off before changing the port.");
    ASSERT_EQ(set("enabled", false), ZSE_OK);
    EXPECT_EQ(telStr("status"), "Off.");
    Client c(fx.port);
    EXPECT_FALSE(c.ok());
}

TEST(RigctlServer, SetAndGetFreq) {
    REQUIRE_ENGINE();
    RigFixture fx;
    Client c(fx.port);
    ASSERT_TRUE(c.ok());
    EXPECT_EQ(c.ask("F 100100000\n"), "RPRT 0\n");
    EXPECT_NEAR(radioHz(), 100100000.0, 1.0);
    EXPECT_EQ(c.ask("f\n"), "100100000\n");
    EXPECT_EQ(c.ask("\\get_freq\n"), "100100000\n");
    // Byte rule: a tune the radio refuses (outside the fixed-centre recording) still answers RPRT 0, with a notice
    EXPECT_EQ(c.ask("F 200000000\n"), "RPRT 0\n");
    EXPECT_TRUE(waitUntil([] { return telStr("notice").find("which the radio can't tune to now") != std::string::npos; }))
        << telStr("notice");
    EXPECT_EQ(c.ask("F 1e400\n"), "RPRT 1\n");
}

TEST(RigctlServer, SetAndGetMode) {
    REQUIRE_ENGINE();
    RigFixture fx;
    Client c(fx.port);
    ASSERT_TRUE(c.ok());
    EXPECT_EQ(c.ask("M USB 2400\n"), "RPRT 0\n");
    EXPECT_EQ(moduletest::value("Radio", "mode"), "\"USB\"");
    EXPECT_EQ(c.ask("m\n", 2), "USB\n2400\n");
    EXPECT_EQ(c.ask("M ?\n"), "FM WFM AM DSB USB CW LSB RAW\n");
    EXPECT_EQ(c.ask("M FM 0\n"), "RPRT 0\n");
    EXPECT_EQ(moduletest::value("Radio", "mode"), "\"NFM\"");
    const std::string fm = c.ask("fm\n", 3);  // compound: f, then m (mode and bandwidth)
    EXPECT_NE(fm.find("\nFM\n"), std::string::npos) << fm;
}

TEST(RigctlServer, ControlOffIgnoresSets) {
    REQUIRE_ENGINE();
    RigFixture fx;
    ASSERT_EQ(set("control", false), ZSE_OK);
    Client c(fx.port);
    const double before = radioHz();
    EXPECT_EQ(c.ask("F 100200000\n"), "RPRT 0\n") << "upstream semantics: acknowledged, ignored";
    EXPECT_NEAR(radioHz(), before, 1.0);
    c.send("\\start\n");  // no reply, and does nothing
    EXPECT_EQ(c.ask("f\n").empty(), false);
    int running = 1;
    ASSERT_EQ(zse_is_running(&running), ZSE_OK);
    EXPECT_EQ(running, 0);
}

TEST(RigctlServer, StartStopWithControl) {
    REQUIRE_ENGINE();
    RigFixture fx;
    Client c(fx.port);
    c.send("\\start\n");
    int running = 0;
    EXPECT_TRUE(waitUntil([&] { return zse_is_running(&running) == ZSE_OK && running == 1; }));
    c.send("\\stop\n");
    EXPECT_TRUE(waitUntil([&] { return zse_is_running(&running) == ZSE_OK && running == 0; }));
    EXPECT_EQ(c.ask("v\n"), "VFO\n") << "\\start and \\stop sent no reply";
}

TEST(RigctlServer, RecorderControlOffByDefault) {
    REQUIRE_ENGINE();
    RigFixture fx;
    ASSERT_EQ(zse_set_value("Recorder", "folder", nlohmann::json(u8(moduletest::root() / "rig_rec")).dump().c_str()), ZSE_OK) << zse_last_error();
    ASSERT_EQ(zse_start(), ZSE_OK) << zse_last_error();
    auto recording = [] {
        nlohmann::json t = fetchJson([](char* b, size_t c, size_t* n) { return zse_get_telemetry("Recorder", b, c, n); });
        return t.value("recording", false);
    };
    Client c(fx.port);
    EXPECT_EQ(c.ask("AOS\n"), "RPRT 0\n");
    std::this_thread::sleep_for(200ms);
    EXPECT_FALSE(recording()) << "recorderControl is off by default";
    ASSERT_EQ(set("recorderControl", true), ZSE_OK);
    EXPECT_EQ(c.ask("AOS\n"), "RPRT 0\n");
    EXPECT_TRUE(waitUntil(recording));
    EXPECT_EQ(c.ask("LOS\n"), "RPRT 0\n");
    EXPECT_TRUE(waitUntil([&] { return !recording(); }));
}

TEST(RigctlServer, DumpStateMatchesUpstream) {
    REQUIRE_ENGINE();
    RigFixture fx;
    Client c(fx.port);
    const std::string expected(zeesdr::rigctl::dumpState());
    const int lines = static_cast<int>(std::count(expected.begin(), expected.end(), '\n'));
    EXPECT_EQ(c.ask("\\dump_state\n", lines), expected);
    EXPECT_EQ(c.ask("\\get_powerstat\n"), "1\n");
    EXPECT_EQ(c.ask("\\chk_vfo\n"), "CHKVFO 0\n");
    EXPECT_EQ(c.ask("s\n", 2), "0\nVFOA\n");
}

TEST(RigctlServer, TwoClientsSerialised) {
    REQUIRE_ENGINE();
    RigFixture fx;
    Client a(fx.port), b(fx.port);
    ASSERT_TRUE(a.ok() && b.ok());
    int okA = 0, okB = 0;
    double last = 0;
    for (int i = 0; i < 50; i++) {
        const double ha = 100000000.0 + 10000.0 * i, hb = 100000000.0 - 10000.0 * i;
        okA += a.ask("F " + std::to_string(static_cast<long long>(ha)) + "\n") == "RPRT 0\n";
        okB += b.ask("F " + std::to_string(static_cast<long long>(hb)) + "\n") == "RPRT 0\n";
        last = hb;
    }
    EXPECT_EQ(okA, 50);
    EXPECT_EQ(okB, 50);
    EXPECT_NEAR(radioHz(), last, 2500.0) << "the last command sent wins (within the VFO's snap)";
}

TEST(RigctlServer, FifthConnectionClosed) {
    REQUIRE_ENGINE();
    RigFixture fx;
    std::vector<std::unique_ptr<Client>> cs;
    for (int i = 0; i < 4; i++) {
        cs.push_back(std::make_unique<Client>(fx.port));
        ASSERT_EQ(cs.back()->ask("v\n"), "VFO\n");
    }
    EXPECT_TRUE(waitUntil([] { return telInt("clients") == 4; }));
    Client fifth(fx.port);
    EXPECT_TRUE(fifth.closedWithin(1s));
    EXPECT_TRUE(waitUntil([] { return telStr("notice") == "A program tried to connect, but 4 are already connected."; }));
    EXPECT_EQ(telInt("clients"), 4);
}

TEST(RigctlServer, GarbageThenValidCommand) {
    REQUIRE_ENGINE();
    RigFixture fx;
    Client c(fx.port);
    std::mt19937 rng(0x3B);
    std::string junk(64 * 1024, '\0');
    for (char& ch : junk) {
        ch = static_cast<char>(rng());
        if (ch == 'q') ch = 'x';  // a 'q' anywhere in a word is a legitimate quit; the test wants the connection kept
    }
    ASSERT_TRUE(c.send(junk));
    ASSERT_TRUE(c.send("\nv\nf\n"));
    // Drain the replies to the junk lines until the server falls silent; the last two must answer v and f
    std::vector<std::string> replies;
    for (;;) {
        const std::string l = c.lines(1, 1500ms);
        if (l.rfind("<", 0) == 0) break;
        replies.push_back(l);
    }
    ASSERT_GE(replies.size(), 2u);
    EXPECT_EQ(replies[replies.size() - 2], "VFO\n");
    const std::string& last = replies.back();
    EXPECT_TRUE(last.size() > 1 && std::all_of(last.begin(), last.end() - 1, [](char x) { return std::isdigit(static_cast<unsigned char>(x)); }))
        << last;
    EXPECT_LE(telInt("clients"), 4);
    Client again(fx.port);
    EXPECT_EQ(again.ask("v\n"), "VFO\n") << "the server still answers";
}

TEST(RigctlServer, PortInUseSetsStatusAndTurnsOff) {
    REQUIRE_ENGINE();
    RigFixture fx(false);
    zeesdr::net::TcpListener holder;
    auto st = holder.start(zeesdr::net::Scope::ThisComputer, fx.port, {}, [](zeesdr::net::Connection&) {}, {});
    ASSERT_TRUE(st.ok) << st.error;
    EXPECT_EQ(set("enabled", true), ZSE_ERR_REJECTED);
    EXPECT_EQ(std::string(zse_last_error()), zeesdr::net::portInUseText(fx.port));
    EXPECT_EQ(moduletest::value(kOwner, "enabled"), "false") << "enabled never becomes true (ruling I9g)";
    EXPECT_EQ(telStr("status"), zeesdr::net::portInUseText(fx.port));
}

TEST(RigctlServer, AllowLanOffRebindsAndDropsConnections) {
    REQUIRE_ENGINE();
    if (!zeesdr::net::testBindOverrideCompiled()) GTEST_SKIP() << "not a ZEESDR_TESTING build: it would bind 0.0.0.0";
    RigFixture fx(false);
    ASSERT_EQ(set("allowLan", true), ZSE_OK);
    ASSERT_EQ(set("enabled", true), ZSE_OK) << zse_last_error();
    EXPECT_EQ(telStr("address"), "127.0.0.2:" + std::to_string(fx.port)) << "the B4 override stands in for 0.0.0.0";
    EXPECT_EQ(telStr("status"), zeesdr::net::statusNetwork(fx.port));
    Client remote("127.0.0.2", fx.port);
    ASSERT_EQ(remote.ask("v\n"), "VFO\n");
    ASSERT_EQ(set("allowLan", false), ZSE_OK);
    EXPECT_TRUE(remote.closedWithin(1s));
    EXPECT_EQ(telStr("address"), "127.0.0.1:" + std::to_string(fx.port));
    Client local(fx.port);
    EXPECT_EQ(local.ask("v\n"), "VFO\n");
}

TEST(RigctlServer, ConnectionsMethodListsPeers) {
    REQUIRE_ENGINE();
    RigFixture fx;
    Client c(fx.port);
    ASSERT_EQ(c.ask("v\n"), "VFO\n");
    char buf[1024];
    size_t n = 0;
    ASSERT_EQ(zse_call(kOwner, "connections", "{}", buf, sizeof buf, &n), ZSE_OK) << zse_last_error();
    auto j = nlohmann::json::parse(buf);
    ASSERT_EQ(j["connections"].size(), 1u);
    EXPECT_EQ(j["connections"][0]["peer"].get<std::string>().rfind("127.0.0.1:", 0), 0u);
    EXPECT_GE(j["connections"][0]["bytesIn"].get<double>(), 2.0);
    ASSERT_EQ(zse_call(kOwner, "disconnectAll", "{}", buf, sizeof buf, &n), ZSE_OK);
    EXPECT_TRUE(c.closedWithin(1s));
}

// Ruling B2: a task that runs after its request timed out does no harm.
TEST(RigctlServer, TimeoutThenLateTaskNoCrash) {
    REQUIRE_ENGINE();
    RigFixture fx;
    Client c(fx.port);
    RIG_HOOK({{"taskDelayMs", 2500}});
    const auto t0 = std::chrono::steady_clock::now();
    EXPECT_EQ(c.ask("f\n"), "RPRT 1\n") << "the 2 s wait ran out";
    EXPECT_LT(std::chrono::steady_clock::now() - t0, 2600ms);
    RIG_HOOK({{"taskDelayMs", 0}});
    EXPECT_EQ(c.ask("f\n", 1).back(), '\n');
    EXPECT_EQ(c.ask("v\n"), "VFO\n");
}

// Ruling B2: the "Allow other computers" rebind only cancels and joins; it returns fast even with a task queued.
TEST(RigctlServer, AllowLanToggleWhileTaskQueuedReturnsFast) {
    REQUIRE_ENGINE();
    if (!zeesdr::net::testBindOverrideCompiled()) GTEST_SKIP() << "not a ZEESDR_TESTING build";
    RigFixture fx;
    Client c(fx.port);
    ASSERT_EQ(c.ask("v\n"), "VFO\n");
    std::chrono::steady_clock::duration took{};
    {
        std::lock_guard<std::recursive_mutex> api(zeesdr::Engine::apiMutex());  // the task cannot run meanwhile
        ASSERT_TRUE(c.send("f\n"));
        std::this_thread::sleep_for(100ms);
        const auto t0 = std::chrono::steady_clock::now();
        EXPECT_EQ(set("allowLan", true), ZSE_OK) << zse_last_error();
        took = std::chrono::steady_clock::now() - t0;
    }
    EXPECT_LT(took, 500ms);
    EXPECT_TRUE(c.closedWithin(1s));
}

// Ruling I5: a client that trickles bytes without ever ending a line does not hold its slot.
TEST(RigctlServer, PartialLineDoesNotHoldSlot) {
    REQUIRE_ENGINE();
    RigFixture fx;
    RIG_HOOK({{"idleMs", 800}, {"partialMs", 300}});
    Client c(fx.port);
    ASSERT_TRUE(c.ok());
    const auto t0 = std::chrono::steady_clock::now();
    bool closed = false;
    while (std::chrono::steady_clock::now() - t0 < 3s && !closed) {
        c.send("x");
        closed = c.closedWithin(100ms);
    }
    EXPECT_TRUE(closed) << "a line that never ends kept the connection open";
    EXPECT_LT(std::chrono::steady_clock::now() - t0, 2s);
}

TEST(RigctlServer, SettingsPersist) {
    REQUIRE_ENGINE();
    {
        RigFixture fx(false);
        ASSERT_EQ(set("control", false), ZSE_OK);
        const fs::path cfg = moduletest::root() / "config" / "rigctl_server_config.json";
        EXPECT_TRUE(waitUntil([&] {
            std::ifstream f(cfg, std::ios::binary);
            std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
            auto j = nlohmann::json::parse(text, nullptr, false);
            return j.is_object() && j.contains(kOwner) && j[kOwner].value("port", 0) == fx.port &&
                   j[kOwner].value("tuning", true) == false && !j[kOwner].contains("host") && !j[kOwner].contains("recorder");
        }, 6s));
    }
}

// Ruling B1/I1 of 3a and the 3b hard rule: deleting the instance while clients flood it with tunes never hangs or
// crashes. Run it with ctest --repeat until-fail:20 after changing the server's threading.
TEST(RigctlServer, DeleteWhileClientsPostingNoCrash) {
    REQUIRE_ENGINE();
    {
        RigFixture fx;
        std::atomic<bool> go{true};
        std::vector<std::thread> floods;
        for (int i = 0; i < 3; i++) {
            floods.emplace_back([&, i] {
                Client c(fx.port);
                for (int k = 0; go && k < 100000; k++) {
                    if (!c.send("F " + std::to_string(100000000 + (k % 50) * 10000 + i) + "\n")) break;
                    c.lines(1, 200ms);
                }
            });
        }
        std::this_thread::sleep_for(300ms);
        const auto t0 = std::chrono::steady_clock::now();
        ASSERT_EQ(zse_delete_instance(kOwner), ZSE_OK) << zse_last_error();
        EXPECT_LT(std::chrono::steady_clock::now() - t0, 2s);
        go = false;
        for (auto& t : floods) t.join();
        ASSERT_EQ(zse_create_instance("rigctl_server", kOwner), ZSE_OK) << zse_last_error();
    }
    EXPECT_TRUE(zeesdr::settings().hasOwner(kOwner));
}

// Security review: a command a client queued before the server was turned off never runs afterwards.
TEST(RigctlServer, RevokedClientsQueuedCommandNeverRuns) {
    REQUIRE_ENGINE();
    RigFixture fx;
    Client c(fx.port);
    ASSERT_EQ(c.ask("F 100100000\n"), "RPRT 0\n");
    const double before = radioHz();
    {
        std::lock_guard<std::recursive_mutex> api(zeesdr::Engine::apiMutex());  // the task cannot run meanwhile
        ASSERT_TRUE(c.send("F 100300000\n"));
        std::this_thread::sleep_for(150ms);  // the connection posted its task, which now waits for the API mutex
        ASSERT_EQ(set("enabled", false), ZSE_OK);
    }
    std::this_thread::sleep_for(300ms);
    EXPECT_NEAR(radioHz(), before, 1.0) << "the revoked client's queued tune ran";
}

// Security review: the listener comes back after disable()/enable() when the user left the server on.
TEST(RigctlServer, ReEnableInstanceListensAgain) {
    REQUIRE_ENGINE();
    RigFixture fx;
    struct ReEnable {
        ~ReEnable() { zse_enable_instance(kOwner, 1); }
    } reEnable;
    ASSERT_EQ(zse_enable_instance(kOwner, 0), ZSE_OK) << zse_last_error();
    {
        Client off(fx.port);
        EXPECT_FALSE(off.ok());
    }
    ASSERT_EQ(zse_enable_instance(kOwner, 1), ZSE_OK) << zse_last_error();
    Client on(fx.port);
    ASSERT_TRUE(on.ok());
    EXPECT_EQ(on.ask("v\n"), "VFO\n");
}
