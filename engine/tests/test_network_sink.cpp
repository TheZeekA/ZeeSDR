// SPDX-License-Identifier: GPL-3.0-or-later
// Network sink (engine/sdrpp/sink_modules/network_sink, Phase 3c Task 15): a receiver's sound sent over UDP or TCP. A
// synthetic WFM recording with a 1 kHz tone is played by file_source through the "Radio" receiver, whose stream sink is
// "Network". Receivers are real loopback sockets; ports come from freePort(); nothing binds or sends to a non-loopback
// address (the "other computers" case uses 127.0.0.2, ruling B4). The audio sink stays silent in tests
// (support/no_audio.cpp), so switching back to "Audio" never makes a sound.
#include "support/free_port.h"  // first: winsock2.h before windows.h
#include "module_env.h"
#include "support/capture_sink.h"
#include "support/goertzel.h"
#include "support/iq_wav.h"
#include <zeesdr/net/listener.h>
#include <zeesdr/net/policy.h>
#include <zeesdr/settings/lint.h>
#include <zeesdr/settings/registry.h>
#include <algorithm>
#include <cstring>
#include <functional>
#include <memory>
#include <thread>

using namespace abitest;
using namespace std::chrono_literals;

namespace {

constexpr const char* kOwner = "sink.Radio.Network";
constexpr const char* kSinkKey = "stream.Radio.sink";
constexpr uint32_t kIqRate = 250000;
constexpr double kCarrierOffset = 20000;

const bool g_preInit = moduletest::onPreInit([](const fs::path&) {
    SetEnvironmentVariableA("ZEESDR_TEST_NETWORK_BIND", "127.0.0.2");  // ruling B4
});

std::string js(const std::string& s) { return nlohmann::json(s).dump(); }
zse_status set(const char* key, const nlohmann::json& v) { return zse_set_value(kOwner, key, v.dump().c_str()); }
zse_status setSink(const char* provider) { return zse_set_value("core", kSinkKey, js(provider).c_str()); }

nlohmann::json tel() {
    std::string buf(1024, '\0');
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

// A UDP socket on 127.0.0.1:<free port> with a large receive buffer (the file plays faster than real time).
struct UdpReceiver {
    SOCKET s = INVALID_SOCKET;
    int port = 0;
    UdpReceiver() {
        zeesdr::test::freePort();
        s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        int rcv = 8 << 20;
        setsockopt(s, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&rcv), sizeof rcv);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        bind(s, reinterpret_cast<sockaddr*>(&a), sizeof a);
        int len = sizeof a;
        getsockname(s, reinterpret_cast<sockaddr*>(&a), &len);
        port = ntohs(a.sin_port);
    }
    ~UdpReceiver() { closesocket(s); }
    // One datagram within `timeout`, or empty.
    std::vector<uint8_t> recv(std::chrono::milliseconds timeout) {
        WSAPOLLFD p{s, POLLRDNORM, 0};
        if (WSAPoll(&p, 1, static_cast<INT>(timeout.count())) <= 0) return {};
        std::vector<uint8_t> b(65536);
        const int n = ::recv(s, reinterpret_cast<char*>(b.data()), static_cast<int>(b.size()), 0);
        b.resize(n > 0 ? static_cast<size_t>(n) : 0);
        return b;
    }
    void drain() {
        while (!recv(0ms).empty()) {}
    }
};

struct TcpClient {
    SOCKET s = INVALID_SOCKET;
    TcpClient(int port, int rcvBuf = 0, const char* ip = "127.0.0.1") {
        zeesdr::test::freePort();
        s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (rcvBuf > 0) setsockopt(s, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&rcvBuf), sizeof rcvBuf);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_port = htons(static_cast<u_short>(port));
        inet_pton(AF_INET, ip, &a.sin_addr);
        if (connect(s, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0) {
            closesocket(s);
            s = INVALID_SOCKET;
        }
    }
    bool send(const std::vector<char>& d) { return ::send(s, d.data(), static_cast<int>(d.size()), 0) == static_cast<int>(d.size()); }
    ~TcpClient() {
        if (s == INVALID_SOCKET) return;
        linger l{1, 0};
        setsockopt(s, SOL_SOCKET, SO_LINGER, reinterpret_cast<const char*>(&l), sizeof l);
        closesocket(s);
    }
    bool ok() const { return s != INVALID_SOCKET; }
    // Reads exactly n bytes within the timeout (fewer if it ends or the time runs out).
    std::vector<uint8_t> read(size_t n, std::chrono::milliseconds timeout) {
        std::vector<uint8_t> out;
        out.reserve(n);
        const auto end = std::chrono::steady_clock::now() + timeout;
        std::vector<char> b(65536);
        while (out.size() < n && std::chrono::steady_clock::now() < end) {
            WSAPOLLFD p{s, POLLRDNORM, 0};
            if (WSAPoll(&p, 1, 50) <= 0) continue;
            const int got = ::recv(s, b.data(), static_cast<int>(std::min(b.size(), n - out.size())), 0);
            if (got <= 0) break;
            out.insert(out.end(), b.begin(), b.begin() + got);
        }
        return out;
    }
    // True once the server has closed the connection (recv returns 0 or an error); reads and discards until then.
    bool closedWithin(std::chrono::milliseconds timeout) {
        const auto end = std::chrono::steady_clock::now() + timeout;
        std::vector<char> b(65536);
        while (std::chrono::steady_clock::now() < end) {
            WSAPOLLFD p{s, POLLRDNORM, 0};
            if (WSAPoll(&p, 1, 50) <= 0) continue;
            if (::recv(s, b.data(), static_cast<int>(b.size()), 0) <= 0) return true;
        }
        return false;
    }
};

std::vector<float> int16ToFloat(const std::vector<uint8_t>& bytes) {
    std::vector<float> out(bytes.size() / 2);
    for (size_t i = 0; i < out.size(); i++) {
        int16_t v;
        std::memcpy(&v, &bytes[2 * i], 2);
        out[i] = v / 32768.0f;
    }
    return out;
}

// The 1 kHz tone (after 0.5 s of settling) in a mono signal at 48 kHz: {dominant Hz, tone amplitude}.
std::pair<double, double> tone(const std::vector<float>& mono) {
    const size_t skip = 24000;
    if (mono.size() < skip + 24000) return {0, 0};
    std::vector<float> s(mono.begin() + skip, mono.end());
    const auto w = zeesdr::test::detail::hann(s.size());
    return {zeesdr::test::dominantToneHz(s, 48000, 100, 10000), zeesdr::test::detail::goertzelPower(s, w, 48000, 1000)};
}

// Radio on a WFM carrier carrying a 1 kHz tone, played from a file; stream.Radio.sink = "Network". Restores the sink
// settings, turns the output off and routes the stream back to "None" on exit.
struct Fixture {
    fs::path wav;
    Fixture() {
        wav = moduletest::root() / "netsink_100000000Hz.wav";
        if (!fs::exists(wav)) zeesdr::test::writeIqWav(wav, zeesdr::test::makeFmTone(kIqRate, 1000, 75000, 4.0, kCarrierOffset), kIqRate, true);
        EXPECT_EQ(zse_set_value("Radio", "mode", "\"WFM\""), ZSE_OK) << zse_last_error();
        EXPECT_EQ(zse_set_value("Radio", "bandwidth", "150000"), ZSE_OK) << zse_last_error();
        EXPECT_EQ(zse_set_value("Radio", "stereo", "false"), ZSE_OK) << zse_last_error();
        EXPECT_EQ(zse_set_value("Radio", "squelchEnabled", "false"), ZSE_OK) << zse_last_error();
        EXPECT_EQ(zse_set_value("Radio", "volume", "1.0"), ZSE_OK) << zse_last_error();
        EXPECT_EQ(zse_set_value("core", "stream.Radio.muted", "false"), ZSE_OK) << zse_last_error();
        EXPECT_EQ(zse_vfo_set_offset("Radio", kCarrierOffset), ZSE_OK) << zse_last_error();
        EXPECT_EQ(setSink("Network"), ZSE_OK) << zse_last_error();
        EXPECT_TRUE(zeesdr::settings().hasOwner(kOwner)) << "network_sink.dll is not loaded";
        set("enabled", false);
        set("allowLan", false);
        set("protocol", "udp");
        set("host", "127.0.0.1");
        set("port", 7355);
        set("stereo", false);
        set("sampleRate", "48000");
    }
    ~Fixture() {
        zse_stop();
        if (!zeesdr::settings().hasOwner(kOwner)) setSink("Network");
        set("enabled", false);
        set("allowLan", false);
        setSink("None");
    }
    void play() {
        ASSERT_EQ(zse_select_source("File"), ZSE_OK) << zse_last_error();
        ASSERT_EQ(zse_set_value("source.File", "float32", "true"), ZSE_OK) << zse_last_error();
        ASSERT_EQ(zse_set_value("source.File", "path", js(u8(wav)).c_str()), ZSE_OK) << zse_last_error();
        ASSERT_EQ(zse_start(), ZSE_OK) << zse_last_error();
    }
};

std::vector<std::string> optionValues(const std::string& owner, const std::string& key) {
    std::vector<std::string> out;
    for (const auto& d : zeesdr::settings().descriptors(owner))
        if (d.key == key)
            for (const auto& o : d.options) out.push_back(o.value);
    return out;
}

}  // namespace

TEST(NetworkSink, ProviderListedInStreamSinkOptions) {
    REQUIRE_ENGINE();
    const auto opts = optionValues("core", kSinkKey);
    EXPECT_NE(std::find(opts.begin(), opts.end(), "Network"), opts.end()) << "stream.Radio.sink offers Network";
}

TEST(NetworkSink, SchemaAdvancedWithHelp) {
    REQUIRE_ENGINE();
    Fixture fx;
    const auto descs = zeesdr::settings().descriptors(kOwner);
    ASSERT_FALSE(descs.empty());
    EXPECT_TRUE(zeesdr::lintOwner(kOwner, descs).empty()) << "Lint.NetworkOwnersHaveAllowLan covers this owner";
    for (const auto& d : descs) {
        EXPECT_EQ(d.tier, zeesdr::Tier::Advanced) << d.key;
        EXPECT_FALSE(d.help.shortText.empty()) << d.key;
        if (!d.readOnly) EXPECT_FALSE(d.help.detail.empty()) << d.key;
    }
    auto find = [&](const char* k) { return std::find_if(descs.begin(), descs.end(), [&](const auto& d) { return d.key == k; }); };
    for (const char* k : {"enabled", "protocol", "host", "port", "allowLan", "stereo", "sampleRate", "status", "clients",
                          "address", "notice", "droppedBytes"})
        EXPECT_NE(find(k), descs.end()) << k;
    EXPECT_EQ(find("enabled")->defaultValue, false);
    EXPECT_EQ(find("allowLan")->defaultValue, false);
    EXPECT_EQ(find("protocol")->defaultValue, "udp");
    EXPECT_EQ(find("host")->defaultValue, "127.0.0.1");
    EXPECT_EQ(find("host")->visibleWhen, "protocol == 'udp'");
    EXPECT_EQ(find("port")->defaultValue, 7355);
    EXPECT_EQ(find("stereo")->defaultValue, false);
    EXPECT_EQ(find("sampleRate")->defaultValue, "48000");
    EXPECT_EQ(telStr("status"), zeesdr::net::statusOff());
}

TEST(NetworkSink, OffByDefaultSendsNothing) {
    REQUIRE_ENGINE();
    Fixture fx;
    UdpReceiver rx;
    ASSERT_EQ(set("port", rx.port), ZSE_OK) << zse_last_error();
    EXPECT_EQ(moduletest::value(kOwner, "enabled"), "false");
    fx.play();
    EXPECT_TRUE(rx.recv(1000ms).empty()) << "nothing is sent until the user turns it on";
}

TEST(NetworkSink, UdpMonoPcm) {
    REQUIRE_ENGINE();
    Fixture fx;
    UdpReceiver rx;
    ASSERT_EQ(set("port", rx.port), ZSE_OK) << zse_last_error();
    ASSERT_EQ(set("enabled", true), ZSE_OK) << zse_last_error();
    EXPECT_EQ(telStr("status"), "Sending to 127.0.0.1:" + std::to_string(rx.port) + " (this computer).");
    fx.play();
    std::vector<uint8_t> bytes;
    size_t datagrams = 0, fullSize = 0;
    const auto end = std::chrono::steady_clock::now() + 20s;
    while (bytes.size() < 48000 * 2 * 3 / 2 && std::chrono::steady_clock::now() < end) {
        auto d = rx.recv(500ms);
        if (d.empty()) continue;
        datagrams++;
        if (d.size() == 1024) fullSize++;  // 512 mono int16 samples per datagram
        bytes.insert(bytes.end(), d.begin(), d.end());
    }
    ASSERT_GE(bytes.size(), 48000u * 2 * 3 / 2) << "not enough sound arrived";
    EXPECT_GT(fullSize, datagrams * 9 / 10) << "datagrams carry 512 samples";
    const auto [hz, amp] = tone(int16ToFloat(bytes));
    EXPECT_NEAR(hz, 1000.0, 10.0);
    EXPECT_GT(amp, 0.01);
}

TEST(NetworkSink, TcpStereo) {
    REQUIRE_ENGINE();
    Fixture fx;
    const int port = zeesdr::test::freePort();
    ASSERT_EQ(set("protocol", "tcpServer"), ZSE_OK);
    ASSERT_EQ(set("port", port), ZSE_OK);
    ASSERT_EQ(set("stereo", true), ZSE_OK);
    ASSERT_EQ(set("enabled", true), ZSE_OK) << zse_last_error();
    EXPECT_EQ(telStr("address"), "127.0.0.1:" + std::to_string(port));
    EXPECT_EQ(telStr("status"), zeesdr::net::statusLocal("127.0.0.1:" + std::to_string(port)));
    EXPECT_EQ(set("port", port + 1), ZSE_ERR_REJECTED) << "the port is locked while on";
    EXPECT_EQ(set("protocol", "udp"), ZSE_ERR_REJECTED) << "the protocol is locked while on";
    TcpClient c(port);
    ASSERT_TRUE(c.ok());
    EXPECT_TRUE(waitUntil([] { return telInt("clients") == 1; })) << tel().dump();
    fx.play();
    const auto bytes = c.read(48000 * 4 * 3 / 2, 20s);
    ASSERT_EQ(bytes.size(), 48000u * 4 * 3 / 2) << "not enough sound arrived";
    const auto pcm = int16ToFloat(bytes);
    std::vector<float> left, right;
    for (size_t i = 0; i + 1 < pcm.size(); i += 2) {
        left.push_back(pcm[i]);
        right.push_back(pcm[i + 1]);
    }
    for (const auto& ch : {left, right}) {
        const auto [hz, amp] = tone(ch);
        EXPECT_NEAR(hz, 1000.0, 10.0);
        EXPECT_GT(amp, 0.01);
    }
}

TEST(NetworkSink, NonLoopbackDestinationRefusedWithoutAllowLan) {
    REQUIRE_ENGINE();
    Fixture fx;
    ASSERT_EQ(set("host", "192.168.1.20"), ZSE_OK);
    EXPECT_EQ(set("enabled", true), ZSE_ERR_REJECTED);
    EXPECT_EQ(std::string(zse_last_error()), zeesdr::net::destinationProblem("192.168.1.20", false));
    EXPECT_EQ(moduletest::value(kOwner, "enabled"), "false") << "enabled never becomes true";
    EXPECT_EQ(telStr("status"), zeesdr::net::destinationProblem("192.168.1.20", false));
    // Broadcast is refused even with "Allow other computers" (nothing is opened: the address is judged first)
    ASSERT_EQ(set("host", "255.255.255.255"), ZSE_OK);
    ASSERT_EQ(set("allowLan", true), ZSE_OK);
    EXPECT_EQ(set("enabled", true), ZSE_ERR_REJECTED);
    EXPECT_EQ(std::string(zse_last_error()), zeesdr::net::destinationProblem("255.255.255.255", true));
    // Another loopback address stands in for "another computer" (ruling B4: tests never send off this computer)
    UdpReceiver rx;
    ASSERT_EQ(set("host", "127.0.0.1"), ZSE_OK);
    ASSERT_EQ(set("port", rx.port), ZSE_OK);
    ASSERT_EQ(set("enabled", true), ZSE_OK) << zse_last_error();
    // Turning "Allow other computers" off while on checks the address again; loopback stays allowed
    ASSERT_EQ(set("allowLan", false), ZSE_OK);
    EXPECT_EQ(moduletest::value(kOwner, "enabled"), "true");
}

TEST(NetworkSink, StalledClientDoesNotStallAudio) {
    REQUIRE_ENGINE();
    Fixture fx;
    struct RemoveRadio2 {
        ~RemoveRadio2() {
            zse_stop();
            zse_delete_instance("Radio 2");
        }
    } removeRadio2;
    zeesdr::test::registerCaptureSink();
    ASSERT_EQ(zse_create_instance("radio", "Radio 2"), ZSE_OK) << zse_last_error();
    ASSERT_EQ(zse_set_value("core", "stream.Radio 2.sink", js(zeesdr::test::kCaptureProvider).c_str()), ZSE_OK) << zse_last_error();
    ASSERT_EQ(zse_set_value("Radio 2", "mode", "\"WFM\""), ZSE_OK) << zse_last_error();
    const int port = zeesdr::test::freePort();
    ASSERT_EQ(set("protocol", "tcpServer"), ZSE_OK);
    ASSERT_EQ(set("port", port), ZSE_OK);
    ASSERT_EQ(set("enabled", true), ZSE_OK) << zse_last_error();
    TcpClient c(port, 4096);  // never reads
    ASSERT_TRUE(c.ok());
    ASSERT_TRUE(waitUntil([] { return telInt("clients") == 1; })) << tel().dump();
    const auto t0 = std::chrono::steady_clock::now();
    zeesdr::test::takeCapturedAudio("Radio 2");
    fx.play();
    size_t frames = 0;
    while (std::chrono::steady_clock::now() - t0 < 3s) {
        frames += zeesdr::test::takeCapturedAudio("Radio 2").size() / 2;
        std::this_thread::sleep_for(20ms);
    }
    EXPECT_GE(frames, static_cast<size_t>(0.9 * 3 * 48000)) << "the other receiver keeps playing at its rate";
    // The stalled program is disconnected within 7 s of the start, with a notice
    EXPECT_TRUE(waitUntil([] { return telInt("clients") == 0; }, std::chrono::duration_cast<std::chrono::milliseconds>(7s - (std::chrono::steady_clock::now() - t0))))
        << tel().dump();
    EXPECT_TRUE(c.closedWithin(2s));
    EXPECT_EQ(telStr("notice"), "A program stopped reading, so ZeeSDR disconnected it.");
    // I-1: the server ended it abortively, so the port can be bound again at once
    ASSERT_EQ(set("enabled", false), ZSE_OK);
    EXPECT_EQ(set("enabled", true), ZSE_OK) << "rebinding right after dropping a stalled program: " << zse_last_error();
}

TEST(NetworkSink, SwitchBackToAudioStopsSending) {
    REQUIRE_ENGINE();
    Fixture fx;
    UdpReceiver rx;
    ASSERT_EQ(set("port", rx.port), ZSE_OK);
    ASSERT_EQ(set("enabled", true), ZSE_OK) << zse_last_error();
    fx.play();
    ASSERT_FALSE(rx.recv(5000ms).empty()) << "sound arrives while Network is the sink";
    ASSERT_EQ(setSink("Audio"), ZSE_OK) << zse_last_error();  // silent in tests (support/no_audio.cpp)
    EXPECT_FALSE(zeesdr::settings().hasOwner(kOwner)) << "the Network sink is gone with its settings";
    std::this_thread::sleep_for(200ms);
    rx.drain();
    EXPECT_TRUE(rx.recv(1000ms).empty()) << "nothing is sent after switching back to Audio";
}

TEST(NetworkSink, AllowLanOffDropsLanClientsAndRebindsToLoopback) {
    REQUIRE_ENGINE();
    if (!zeesdr::net::testBindOverrideCompiled()) GTEST_SKIP() << "not a ZEESDR_TESTING build: it would bind 0.0.0.0";
    Fixture fx;
    const int port = zeesdr::test::freePort();
    ASSERT_EQ(set("protocol", "tcpServer"), ZSE_OK);
    ASSERT_EQ(set("port", port), ZSE_OK);
    ASSERT_EQ(set("allowLan", true), ZSE_OK);
    ASSERT_EQ(set("enabled", true), ZSE_OK) << zse_last_error();
    EXPECT_EQ(telStr("address"), "127.0.0.2:" + std::to_string(port)) << "the B4 override stands in for 0.0.0.0";
    EXPECT_EQ(telStr("status"), zeesdr::net::statusNetwork(port));
    TcpClient lan(port, 0, "127.0.0.2");
    ASSERT_TRUE(lan.ok());
    ASSERT_TRUE(waitUntil([] { return telInt("clients") == 1; })) << tel().dump();
    ASSERT_EQ(set("allowLan", false), ZSE_OK) << zse_last_error();
    EXPECT_TRUE(lan.closedWithin(2s)) << "the program from 'another computer' is dropped at once";
    EXPECT_EQ(telStr("address"), "127.0.0.1:" + std::to_string(port));
    EXPECT_EQ(moduletest::value(kOwner, "enabled"), "true");
}

TEST(NetworkSink, FifthClientRefusedWithNotice) {
    REQUIRE_ENGINE();
    Fixture fx;
    const int port = zeesdr::test::freePort();
    ASSERT_EQ(set("protocol", "tcpServer"), ZSE_OK);
    ASSERT_EQ(set("port", port), ZSE_OK);
    ASSERT_EQ(set("enabled", true), ZSE_OK) << zse_last_error();
    std::vector<std::unique_ptr<TcpClient>> four;
    for (int i = 0; i < 4; i++) {
        four.push_back(std::make_unique<TcpClient>(port));
        ASSERT_TRUE(four.back()->ok());
    }
    ASSERT_TRUE(waitUntil([] { return telInt("clients") == 4; })) << tel().dump();
    TcpClient fifth(port);
    EXPECT_TRUE(fifth.closedWithin(3s)) << "a fifth program is closed at once";
    EXPECT_TRUE(waitUntil([] { return telStr("notice") == zeesdr::net::fullText(4); })) << tel().dump();
    EXPECT_EQ(telInt("clients"), 4);
}

TEST(NetworkSink, GarbageInboundIsDiscardedWhileSoundContinues) {
    REQUIRE_ENGINE();
    Fixture fx;
    const int port = zeesdr::test::freePort();
    ASSERT_EQ(set("protocol", "tcpServer"), ZSE_OK);
    ASSERT_EQ(set("port", port), ZSE_OK);
    ASSERT_EQ(set("enabled", true), ZSE_OK) << zse_last_error();
    TcpClient c(port);
    ASSERT_TRUE(c.ok());
    ASSERT_TRUE(waitUntil([] { return telInt("clients") == 1; }));
    fx.play();
    std::vector<char> junk(64 * 1024);
    for (size_t i = 0; i < junk.size(); i++) junk[i] = static_cast<char>(i * 31);
    for (int round = 0; round < 8; round++) {
        ASSERT_TRUE(c.send(junk)) << round;
        const auto got = c.read(48000, 10s);
        ASSERT_EQ(got.size(), 48000u) << "sound keeps arriving while the program sends data (round " << round << ")";
    }
    EXPECT_EQ(telInt("clients"), 1);
}

TEST(NetworkSink, TogglesWhileRunning) {
    REQUIRE_ENGINE();
    Fixture fx;
    UdpReceiver rx;
    ASSERT_EQ(set("port", rx.port), ZSE_OK);
    ASSERT_EQ(set("enabled", true), ZSE_OK) << zse_last_error();
    fx.play();
    auto sizeArrives = [&](size_t size) {
        const auto end = std::chrono::steady_clock::now() + 5s;
        while (std::chrono::steady_clock::now() < end)
            if (rx.recv(200ms).size() == size) return true;
        return false;
    };
    EXPECT_TRUE(sizeArrives(1024)) << "mono: 512 samples of 2 bytes";
    ASSERT_EQ(set("stereo", true), ZSE_OK) << zse_last_error();
    EXPECT_TRUE(sizeArrives(2048)) << "stereo: 512 frames of 4 bytes";
    ASSERT_EQ(set("sampleRate", "24000"), ZSE_OK) << zse_last_error();
    EXPECT_TRUE(sizeArrives(2048)) << "still sending after a rate change";
    ASSERT_EQ(set("enabled", false), ZSE_OK);
    std::this_thread::sleep_for(200ms);
    rx.drain();
    EXPECT_TRUE(rx.recv(1000ms).empty()) << "off sends nothing";
    ASSERT_EQ(set("enabled", true), ZSE_OK) << zse_last_error();
    EXPECT_TRUE(sizeArrives(2048)) << "on again";
}

// I-3 (ruling I2): a sink chosen again with "Allow other computers" left on starts by itself and says so.
TEST(NetworkSink, ReselectedWithLanOnSaysSo) {
    REQUIRE_ENGINE();
    Fixture fx;
    UdpReceiver rx;
    ASSERT_EQ(set("port", rx.port), ZSE_OK);
    ASSERT_EQ(set("allowLan", true), ZSE_OK);
    ASSERT_EQ(set("enabled", true), ZSE_OK) << zse_last_error();
    ASSERT_EQ(setSink("None"), ZSE_OK);
    ASSERT_EQ(setSink("Network"), ZSE_OK) << zse_last_error();
    EXPECT_EQ(moduletest::value(kOwner, "enabled"), "true");
    EXPECT_EQ(telStr("notice"), zeesdr::net::lanTurnedOnEarlierText());
}
