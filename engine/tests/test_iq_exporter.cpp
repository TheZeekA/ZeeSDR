// SPDX-License-Identifier: GPL-3.0-or-later
// IQ exporter (engine/sdrpp/misc_modules/iq_exporter, Phase 3c Task 14): the raw radio signal sent over TCP or UDP. A
// recording at 1.024 MS/s with a carrier 100 kHz above its centre is played by file_source. Receivers are real loopback
// sockets; ports come from freePort(); nothing binds or sends to a non-loopback address (the "other computers" case
// uses 127.0.0.2, ruling B4). The file plays faster than real time, so rates are checked as "keeps flowing", not as
// bytes per wall-clock second.
#include "support/free_port.h"  // first: winsock2.h before windows.h
#include "module_env.h"
#include "support/iq_wav.h"
#include <zeesdr/net/listener.h>
#include <zeesdr/net/policy.h>
#include <zeesdr/net/resolve.h>
#include <zeesdr/settings/lint.h>
#include <zeesdr/settings/registry.h>
#include <zeesdr/view/vfo_registry.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <complex>
#include <cstring>
#include <functional>
#include <memory>
#include <numbers>
#include <thread>

using namespace abitest;
using namespace std::chrono_literals;

namespace {

constexpr const char* kOwner = "IQ Exporter";
constexpr uint32_t kRate = 1024000;
constexpr double kCarrier = 100000;

const bool g_preInit = moduletest::onPreInit([](const fs::path&) {
    SetEnvironmentVariableA("ZEESDR_TEST_NETWORK_BIND", "127.0.0.2");  // ruling B4
});

std::string js(const std::string& s) { return nlohmann::json(s).dump(); }
zse_status set(const char* key, const nlohmann::json& v) { return zse_set_value(kOwner, key, v.dump().c_str()); }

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
long long telInt(const char* k) {
    auto t = tel();
    return t.contains(k) && t[k].is_number() ? t[k].get<long long>() : -1;
}
bool waitUntil(const std::function<bool()>& pred, std::chrono::milliseconds timeout = 5s) {
    const auto end = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < end) {
        if (pred()) return true;
        std::this_thread::sleep_for(10ms);
    }
    return pred();
}
nlohmann::json call(const char* method, const char* params = "{}") {
    std::string buf(4096, '\0');
    size_t n = 0;
    if (zse_call(kOwner, method, params, buf.data(), buf.size(), &n) != ZSE_OK) return nullptr;
    return nlohmann::json::parse(buf.c_str(), nullptr, false);
}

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
    ~TcpClient() {
        if (s == INVALID_SOCKET) return;
        linger l{1, 0};
        setsockopt(s, SOL_SOCKET, SO_LINGER, reinterpret_cast<const char*>(&l), sizeof l);
        closesocket(s);
    }
    bool ok() const { return s != INVALID_SOCKET; }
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
    std::vector<uint8_t> recv(std::chrono::milliseconds timeout) {
        WSAPOLLFD p{s, POLLRDNORM, 0};
        if (WSAPoll(&p, 1, static_cast<INT>(timeout.count())) <= 0) return {};
        std::vector<uint8_t> b(65536);
        const int n = ::recv(s, reinterpret_cast<char*>(b.data()), static_cast<int>(b.size()), 0);
        b.resize(n > 0 ? static_cast<size_t>(n) : 0);
        return b;
    }
};

// IQ samples decoded from the wire format
std::vector<std::complex<float>> decode(const std::vector<uint8_t>& b, const std::string& type) {
    std::vector<std::complex<float>> out;
    auto get = [&](size_t i, auto tag, float scale) {
        decltype(tag) v;
        std::memcpy(&v, &b[i], sizeof v);
        return static_cast<float>(v) / scale;
    };
    if (type == "int8")
        for (size_t i = 0; i + 2 <= b.size(); i += 2) out.emplace_back(get(i, int8_t{}, 128.0f), get(i + 1, int8_t{}, 128.0f));
    else if (type == "int16")
        for (size_t i = 0; i + 4 <= b.size(); i += 4) out.emplace_back(get(i, int16_t{}, 32768.0f), get(i + 2, int16_t{}, 32768.0f));
    else if (type == "int32")
        for (size_t i = 0; i + 8 <= b.size(); i += 8) out.emplace_back(get(i, int32_t{}, 2147483647.0f), get(i + 4, int32_t{}, 2147483647.0f));
    else
        for (size_t i = 0; i + 8 <= b.size(); i += 8) out.emplace_back(get(i, float{}, 1.0f), get(i + 4, float{}, 1.0f));
    return out;
}

// |X(f)| of the last n samples (a single-bin DFT with a Hann window)
double binMagnitude(const std::vector<std::complex<float>>& x, double hz, size_t n = 16384) {
    if (x.size() < n) return 0;
    const size_t off = x.size() - n;
    std::complex<double> acc = 0;
    for (size_t i = 0; i < n; i++) {
        const double w = 0.5 - 0.5 * std::cos(2 * std::numbers::pi * i / (n - 1));
        const double ph = -2 * std::numbers::pi * hz * static_cast<double>(i) / kRate;
        acc += std::complex<double>(x[off + i]) * w * std::complex<double>(std::cos(ph), std::sin(ph));
    }
    return std::abs(acc) / n;
}

// The carrier at +100 kHz stands well above the mirror frequency and an empty part of the band
void expectCarrier(const std::vector<std::complex<float>>& iq) {
    const double at = binMagnitude(iq, kCarrier), mirror = binMagnitude(iq, -kCarrier), empty = binMagnitude(iq, 250000);
    EXPECT_GT(at, 10 * mirror) << at << " vs " << mirror;
    EXPECT_GT(at, 10 * empty) << at << " vs " << empty;
}

// The recording plays (a carrier at +100 kHz, centre 100 MHz); the exporter's settings are put back on exit.
struct Fixture {
    fs::path wav;
    Fixture() {
        wav = moduletest::root() / "iqexp_100000000Hz.wav";
        if (!fs::exists(wav)) zeesdr::test::writeIqWav(wav, zeesdr::test::makeFmTone(kRate, 1000, 100, 2.0, kCarrier), kRate, true);
        EXPECT_TRUE(zeesdr::settings().hasOwner(kOwner)) << "iq_exporter.dll is not loaded";
        reset();
        EXPECT_EQ(zse_select_source("File"), ZSE_OK) << zse_last_error();
        EXPECT_EQ(zse_set_value("source.File", "float32", "true"), ZSE_OK) << zse_last_error();
        EXPECT_EQ(zse_set_value("source.File", "path", js(u8(wav)).c_str()), ZSE_OK) << zse_last_error();
    }
    ~Fixture() {
        zse_stop();
        reset();
    }
    static void reset() {
        set("enabled", false);
        set("allowLan", false);
        set("mode", "baseband");
        set("protocol", "tcpServer");
        set("host", "127.0.0.1");
        set("port", 1234);
        set("sampleType", "int16");
        set("packetSize", "1024");
        set("vfoSampleRate", "1000000");
    }
    void play() { ASSERT_EQ(zse_start(), ZSE_OK) << zse_last_error(); }
};

}  // namespace

TEST(IqExporter, SchemaAdvancedWithHelp) {
    REQUIRE_ENGINE();
    Fixture fx;
    const auto descs = zeesdr::settings().descriptors(kOwner);
    ASSERT_FALSE(descs.empty());
    EXPECT_TRUE(zeesdr::lintOwner(kOwner, descs).empty()) << "Lint.NetworkOwnersHaveAllowLan covers this owner";
    for (const auto& d : descs) {
        EXPECT_EQ(d.tier, zeesdr::Tier::Advanced) << d.key;
        EXPECT_FALSE(d.help.shortText.empty()) << d.key;
    }
    auto find = [&](const char* k) { return std::find_if(descs.begin(), descs.end(), [&](const auto& d) { return d.key == k; }); };
    EXPECT_EQ(find("enabled")->defaultValue, false);
    EXPECT_EQ(find("allowLan")->defaultValue, false);
    EXPECT_EQ(find("mode")->defaultValue, "baseband");
    EXPECT_EQ(find("vfoSampleRate")->defaultValue, "1000000");
    EXPECT_EQ(find("vfoSampleRate")->visibleWhen, "mode == 'vfo'");
    EXPECT_EQ(find("protocol")->defaultValue, "tcpServer");
    EXPECT_EQ(find("host")->visibleWhen, "protocol != 'tcpServer'");
    EXPECT_EQ(find("port")->defaultValue, 1234);
    EXPECT_EQ(find("sampleType")->defaultValue, "int16");
    EXPECT_EQ(find("packetSize")->defaultValue, "1024");
    EXPECT_EQ(find("packetSize")->options.size(), 13u) << "8 .. 32768 bytes";
    for (const char* k : {"status", "clients", "address", "notice", "bytesPerSecond", "droppedBytes"}) EXPECT_NE(find(k), descs.end()) << k;
}

TEST(IqExporter, OffByDefaultBindsNothing) {
    REQUIRE_ENGINE();
    Fixture fx;
    const int port = zeesdr::test::freePort();
    ASSERT_EQ(set("port", port), ZSE_OK);
    EXPECT_EQ(moduletest::value(kOwner, "enabled"), "false");
    fx.play();
    TcpClient c(port);
    EXPECT_FALSE(c.ok()) << "nothing listens until the user turns it on";
    EXPECT_FALSE(zeesdr::vfos().get(kOwner).has_value());
    EXPECT_EQ(telStr("status"), zeesdr::net::statusOff());
}

TEST(IqExporter, BasebandInt16Stream) {
    REQUIRE_ENGINE();
    Fixture fx;
    const int port = zeesdr::test::freePort();
    ASSERT_EQ(set("port", port), ZSE_OK);
    ASSERT_EQ(set("enabled", true), ZSE_OK) << zse_last_error();
    EXPECT_EQ(telStr("address"), "127.0.0.1:" + std::to_string(port));
    EXPECT_EQ(set("mode", "vfo"), ZSE_ERR_REJECTED) << "the mode is locked while on";
    EXPECT_EQ(set("port", port + 1), ZSE_ERR_REJECTED);
    TcpClient c(port);
    ASSERT_TRUE(c.ok());
    ASSERT_TRUE(waitUntil([] { return telInt("clients") == 1; })) << tel().dump();
    fx.play();
    const auto bytes = c.read(kRate * 4, 30s);  // one second of signal
    ASSERT_EQ(bytes.size(), kRate * 4u);
    expectCarrier(decode(bytes, "int16"));
    EXPECT_EQ(telInt("bytesPerSecond"), static_cast<long long>(kRate) * 4);
}

TEST(IqExporter, SampleTypesAndPacketSize) {
    REQUIRE_ENGINE();
    Fixture fx;
    for (const char* type : {"float32", "int8", "int32"}) {
        SCOPED_TRACE(type);
        const int port = zeesdr::test::freePort();
        ASSERT_EQ(set("port", port), ZSE_OK);
        ASSERT_EQ(set("sampleType", type), ZSE_OK);
        ASSERT_EQ(set("packetSize", "512"), ZSE_OK);
        ASSERT_EQ(set("enabled", true), ZSE_OK) << zse_last_error();
        TcpClient c(port);
        ASSERT_TRUE(c.ok());
        ASSERT_TRUE(waitUntil([] { return telInt("clients") == 1; }));
        if (std::string(type) == "float32") fx.play();
        const auto bytes = c.read(512 * 256, 20s);
        ASSERT_EQ(bytes.size(), 512u * 256);
        const auto iq = decode(bytes, type);
        for (const auto& v : iq) ASSERT_TRUE(std::isfinite(v.real()) && std::abs(v.real()) <= 1.01f && std::abs(v.imag()) <= 1.01f);
        expectCarrier(iq);
        ASSERT_EQ(set("enabled", false), ZSE_OK);
    }
}

TEST(IqExporter, VfoModeAddsAndRemovesVfo) {
    REQUIRE_ENGINE();
    Fixture fx;
    ASSERT_EQ(set("mode", "vfo"), ZSE_OK);
    ASSERT_EQ(set("vfoSampleRate", "250000"), ZSE_OK);
    ASSERT_EQ(set("port", zeesdr::test::freePort()), ZSE_OK);
    fx.play();
    EXPECT_FALSE(zeesdr::vfos().get(kOwner).has_value()) << "nothing exists while off";
    ASSERT_EQ(set("enabled", true), ZSE_OK) << zse_last_error();
    const auto st = zeesdr::vfos().get(kOwner);
    ASSERT_TRUE(st.has_value()) << "a VFO named after the exporter";
    EXPECT_DOUBLE_EQ(st->bandwidthHz, 250000);
    EXPECT_FALSE(st->selectable) << "not a receiver";
    EXPECT_EQ(telInt("bytesPerSecond"), 250000LL * 4);
    ASSERT_EQ(set("enabled", false), ZSE_OK);
    EXPECT_FALSE(zeesdr::vfos().get(kOwner).has_value()) << "off removes it";
}

TEST(IqExporter, UdpToLoopback) {
    REQUIRE_ENGINE();
    Fixture fx;
    UdpReceiver rx;
    ASSERT_EQ(set("protocol", "udp"), ZSE_OK);
    ASSERT_EQ(set("port", rx.port), ZSE_OK);
    ASSERT_EQ(set("packetSize", "1024"), ZSE_OK);
    ASSERT_EQ(set("enabled", true), ZSE_OK) << zse_last_error();
    EXPECT_EQ(telStr("status"), "Sending to 127.0.0.1:" + std::to_string(rx.port) + " (this computer).");
    fx.play();
    int ok = 0;
    for (int i = 0; i < 50; i++) {
        const auto d = rx.recv(2000ms);
        ASSERT_FALSE(d.empty()) << "datagram " << i;
        if (d.size() == 1024) ok++;
    }
    EXPECT_EQ(ok, 50) << "every datagram is one packet of packetSize";
}

TEST(IqExporter, NonLoopbackDestinationRefusedWithoutAllowLan) {
    REQUIRE_ENGINE();
    Fixture fx;
    for (const char* proto : {"tcpClient", "udp"}) {
        SCOPED_TRACE(proto);
        ASSERT_EQ(set("protocol", proto), ZSE_OK);
        ASSERT_EQ(set("host", "192.168.1.20"), ZSE_OK);
        EXPECT_EQ(set("enabled", true), ZSE_ERR_REJECTED);
        EXPECT_EQ(std::string(zse_last_error()), zeesdr::net::destinationProblem("192.168.1.20", false));
        EXPECT_EQ(moduletest::value(kOwner, "enabled"), "false");
    }
    EXPECT_EQ(set("host", "127.0.0.1\n"), ZSE_ERR_REJECTED) << "control characters are refused";
}

TEST(IqExporter, TcpClientModeConnectsOut) {
    REQUIRE_ENGINE();
    Fixture fx;
    zeesdr::net::TcpListener l;
    std::atomic<size_t> got{0};
    auto st = l.start(zeesdr::net::Scope::ThisComputer, 0, {}, [&](zeesdr::net::Connection& c) {
        uint8_t b[65536];
        for (;;) {
            const int n = c.recvSome(b, sizeof b, 200ms);
            if (n < 0) break;
            got += static_cast<size_t>(n);
        }
    }, {});
    ASSERT_TRUE(st.ok) << st.error;
    ASSERT_EQ(set("protocol", "tcpClient"), ZSE_OK);
    ASSERT_EQ(set("host", "127.0.0.1"), ZSE_OK);
    ASSERT_EQ(set("port", st.boundPort), ZSE_OK);
    ASSERT_EQ(set("enabled", true), ZSE_OK) << zse_last_error();
    EXPECT_TRUE(waitUntil([&] { return telStr("status") == "Connected to 127.0.0.1:" + std::to_string(st.boundPort) + "."; }))
        << tel().dump();
    fx.play();
    EXPECT_TRUE(waitUntil([&] { return got.load() >= 256 * 1024; }, 20s)) << got.load();
    ASSERT_EQ(set("enabled", false), ZSE_OK);
    l.stop();
}

TEST(IqExporter, TcpClientUnreachableTurnsOff) {
    REQUIRE_ENGINE();
    Fixture fx;
    const int port = zeesdr::test::freePort();  // nothing listens there
    ASSERT_EQ(set("protocol", "tcpClient"), ZSE_OK);
    ASSERT_EQ(set("port", port), ZSE_OK);
    ASSERT_EQ(set("enabled", true), ZSE_OK) << "the connect runs off the API thread: " << zse_last_error();
    EXPECT_TRUE(waitUntil([] { return moduletest::value(kOwner, "enabled") == "false"; }, 10s)) << "it turns itself off";
    EXPECT_EQ(telStr("status"), zeesdr::net::unreachableText("127.0.0.1", port));
}

TEST(IqExporter, SlowClientDoesNotStallDspAndIsDisconnected) {
    REQUIRE_ENGINE();
    Fixture fx;
    const int port = zeesdr::test::freePort();
    ASSERT_EQ(set("port", port), ZSE_OK);
    ASSERT_EQ(set("enabled", true), ZSE_OK) << zse_last_error();
    TcpClient stalled(port, 4096);  // never reads
    TcpClient reader(port);
    ASSERT_TRUE(stalled.ok() && reader.ok());
    ASSERT_TRUE(waitUntil([] { return telInt("clients") == 2; })) << tel().dump();
    const zse_fft_ring* ring = nullptr;
    ASSERT_EQ(zse_fft_attach(&ring), ZSE_OK);
    const auto t0 = std::chrono::steady_clock::now();
    fx.play();
    const auto bytes = reader.read(kRate * 4 * 2, 30s);
    EXPECT_EQ(bytes.size(), kRate * 4u * 2) << "a reading program keeps getting the signal";
    const int64_t s1 = ring->write_seq;
    std::this_thread::sleep_for(500ms);
    EXPECT_GT(ring->write_seq, s1) << "the spectrum keeps going";
    EXPECT_TRUE(waitUntil([] { return telInt("droppedBytes") > 0; }, 5s)) << "the stalled program's queue drops its oldest";
    // The server gives up on the stalled program within 7 s of the start (the client must not read before that: reading
    // would make it a working program again)
    const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(7s - (std::chrono::steady_clock::now() - t0));
    EXPECT_TRUE(waitUntil([] { return telStr("notice") == "A program stopped reading, so ZeeSDR disconnected it."; },
                          std::max(left, std::chrono::milliseconds(1))))
        << tel().dump();
    EXPECT_TRUE(stalled.closedWithin(2s)) << "the stalled program sees the end";
    EXPECT_TRUE(waitUntil([] { return telInt("clients") == 1; })) << "the reading program stays";
    // I-1: the server ended it abortively, so the port can be bound again at once
    ASSERT_EQ(set("enabled", false), ZSE_OK);
    EXPECT_EQ(set("enabled", true), ZSE_OK) << zse_last_error();
}

TEST(IqExporter, EstimateMatchesRate) {
    REQUIRE_ENGINE();
    Fixture fx;
    fx.play();
    const auto e = call("estimate");
    ASSERT_TRUE(e.is_object());
    EXPECT_EQ(e["bytesPerSecond"], 1024000LL * 2 * 2);
    EXPECT_EQ(e["text"], zeesdr::net::bandwidthText(1024000.0 * 4));
    ASSERT_EQ(set("sampleType", "float32"), ZSE_OK);
    EXPECT_EQ(call("estimate")["bytesPerSecond"], 1024000LL * 8);
}

TEST(IqExporter, AutoStartWithLanSaysSo) {
    REQUIRE_ENGINE();
    if (!zeesdr::net::testBindOverrideCompiled()) GTEST_SKIP() << "not a ZEESDR_TESTING build: it would bind 0.0.0.0";
    Fixture fx;
    const int port = zeesdr::test::freePort();
    ASSERT_EQ(set("port", port), ZSE_OK);
    ASSERT_EQ(set("allowLan", true), ZSE_OK);
    ASSERT_EQ(set("enabled", true), ZSE_OK) << zse_last_error();
    EXPECT_EQ(telStr("address"), "127.0.0.2:" + std::to_string(port));
    ASSERT_EQ(zse_enable_instance(kOwner, 0), ZSE_OK);
    ASSERT_EQ(zse_enable_instance(kOwner, 1), ZSE_OK);
    EXPECT_EQ(moduletest::value(kOwner, "enabled"), "true");
    EXPECT_EQ(telStr("notice"), zeesdr::net::lanTurnedOnEarlierText());
}

TEST(IqExporter, DeleteWhileStreamingNoCrash) {
    REQUIRE_ENGINE();
    Fixture fx;
    const int port = zeesdr::test::freePort();
    ASSERT_EQ(set("port", port), ZSE_OK);
    ASSERT_EQ(set("enabled", true), ZSE_OK) << zse_last_error();
    auto c = std::make_unique<TcpClient>(port);
    ASSERT_TRUE(c->ok());
    fx.play();
    c->read(64 * 1024, 10s);
    ASSERT_EQ(zse_delete_instance(kOwner), ZSE_OK) << zse_last_error();
    EXPECT_TRUE(c->closedWithin(3s));
    ASSERT_EQ(zse_create_instance("iq_exporter", kOwner), ZSE_OK) << zse_last_error();
    EXPECT_TRUE(zeesdr::settings().hasOwner(kOwner));
    // It came back as the user left it (on), so turn it off for the next test in this process
    set("enabled", false);
}
