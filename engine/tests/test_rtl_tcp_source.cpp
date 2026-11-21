// SPDX-License-Identifier: GPL-3.0-or-later
// The RTL-TCP source module (owner "source.RTL-TCP") against the shared module engine (module_env.h, default config,
// which lists rtl_tcp_source.dll) and a fake rtl_tcp server on 127.0.0.1 owned by the test. Nothing here needs a
// dongle or a network. Budget tests assert R14 bounds; every test stops the source and restores the server settings
// and the File source.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>

#include "module_env.h"
#include <zeesdr/fft/fft_ring.h>

#include <algorithm>
#include <cmath>
#include <random>
#include <utility>

using namespace abitest;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

namespace {

constexpr const char* kOwner = "source.RTL-TCP";
constexpr const char* kSource = "RTL-TCP";
constexpr auto kWait = 15s;  // 5 s + 10 s for runner stalls (R14)

double secondsSince(Clock::time_point t0) { return std::chrono::duration<double>(Clock::now() - t0).count(); }
std::string js(const std::string& s) { return nlohmann::json(s).dump(); }

// A fake rtl_tcp server: accepts one connection at a time on 127.0.0.1:<ephemeral>, sends `greeting` (none when
// empty), then (unless silent) u8 I/Q noise with a tone at about 1.024 MS/s, and records every 5-byte command it
// receives. closeAfter > 0 closes the connection that long after the greeting.
class FakeRtlTcpServer {
public:
    struct Options {
        std::vector<uint8_t> greeting = rtlGreeting(5, 29);  // R820T, 29 gains
        bool silent = false;
        std::chrono::milliseconds closeAfter{0};
    };

    static std::vector<uint8_t> rtlGreeting(uint32_t tuner, uint32_t gains) {
        return {'R', 'T', 'L', '0', uint8_t(tuner >> 24), uint8_t(tuner >> 16), uint8_t(tuner >> 8), uint8_t(tuner),
                uint8_t(gains >> 24), uint8_t(gains >> 16), uint8_t(gains >> 8), uint8_t(gains)};
    }

    explicit FakeRtlTcpServer(Options o) : opt_(std::move(o)) {
        WSADATA wsa{};
        WSAStartup(MAKEWORD(2, 2), &wsa);
        // Noise around mid-scale with a tone, cyclic; an even length keeps I/Q pairs aligned across repeats
        std::mt19937 rng(7);
        std::normal_distribution<double> noise(0.0, 3.0);
        signal_.resize(65536);
        for (size_t i = 0; i < signal_.size() / 2; i++) {
            const double ph = 2.0 * 3.14159265358979 * 0.05 * double(i);
            signal_[2 * i] = uint8_t(std::clamp(127.5 + 40.0 * std::cos(ph) + noise(rng), 1.0, 254.0));
            signal_[2 * i + 1] = uint8_t(std::clamp(127.5 + 40.0 * std::sin(ph) + noise(rng), 1.0, 254.0));
        }
        listen_ = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        ok_ = listen_ != INVALID_SOCKET && ::bind(listen_, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0 &&
              ::listen(listen_, 4) == 0;
        int len = sizeof a;
        if (ok_ && ::getsockname(listen_, reinterpret_cast<sockaddr*>(&a), &len) == 0) port_ = ntohs(a.sin_port);
        if (ok_) thread_ = std::thread([this] { run(); });
    }
    ~FakeRtlTcpServer() {
        stop_ = true;
        if (thread_.joinable()) thread_.join();
        if (listen_ != INVALID_SOCKET) ::closesocket(listen_);
        WSACleanup();
    }
    FakeRtlTcpServer(const FakeRtlTcpServer&) = delete;
    FakeRtlTcpServer& operator=(const FakeRtlTcpServer&) = delete;

    bool ok() const { return ok_ && port_ != 0; }
    int port() const { return port_; }

    std::vector<std::pair<uint8_t, uint32_t>> commands() {
        std::lock_guard<std::mutex> lk(m_);
        return commands_;
    }
    // Waits (bounded) until a command `cmd` with `param` has arrived.
    bool waitForCommand(uint8_t cmd, uint32_t param) {
        const auto deadline = Clock::now() + kWait;
        while (Clock::now() < deadline) {
            for (const auto& c : commands())
                if (c.first == cmd && c.second == param) return true;
            std::this_thread::sleep_for(10ms);
        }
        return false;
    }
    std::string describe() {
        std::string s;
        for (const auto& c : commands()) s += "(" + std::to_string(c.first) + "," + std::to_string(c.second) + ") ";
        return s;
    }

private:
    void run() {
        while (!stop_) {
            fd_set fds;
            FD_ZERO(&fds);
            FD_SET(listen_, &fds);
            timeval tv{0, 50000};
            if (::select(0, &fds, nullptr, nullptr, &tv) <= 0) continue;
            SOCKET c = ::accept(listen_, nullptr, nullptr);
            if (c == INVALID_SOCKET) continue;
            serve(c);
            ::closesocket(c);
        }
    }

    void serve(SOCKET c) {
        if (!opt_.greeting.empty())
            ::send(c, reinterpret_cast<const char*>(opt_.greeting.data()), static_cast<int>(opt_.greeting.size()), 0);
        const auto t0 = Clock::now();
        std::vector<uint8_t> pending;
        size_t pos = 0;
        auto nextSend = Clock::now();
        while (!stop_) {
            if (opt_.closeAfter.count() > 0 && Clock::now() - t0 >= opt_.closeAfter) return;
            fd_set rd;
            FD_ZERO(&rd);
            FD_SET(c, &rd);
            timeval tv{0, 2000};
            if (::select(0, &rd, nullptr, nullptr, &tv) > 0) {
                uint8_t buf[256];
                const int r = ::recv(c, reinterpret_cast<char*>(buf), sizeof buf, 0);
                if (r <= 0) return;  // the client closed
                pending.insert(pending.end(), buf, buf + r);
                std::lock_guard<std::mutex> lk(m_);
                while (pending.size() >= 5) {
                    const uint32_t p = (uint32_t(pending[1]) << 24) | (uint32_t(pending[2]) << 16) |
                                       (uint32_t(pending[3]) << 8) | uint32_t(pending[4]);
                    commands_.emplace_back(pending[0], p);
                    pending.erase(pending.begin(), pending.begin() + 5);
                }
            }
            if (opt_.silent || Clock::now() < nextSend) continue;
            // About 10 ms of 1.024 MS/s (20 480 bytes), paced
            const size_t chunk = 20480;
            std::vector<uint8_t> out(chunk);
            for (size_t i = 0; i < chunk; i++) out[i] = signal_[(pos + i) % signal_.size()];
            pos = (pos + chunk) % signal_.size();
            if (::send(c, reinterpret_cast<const char*>(out.data()), static_cast<int>(out.size()), 0) <= 0) return;
            nextSend += 10ms;
            if (nextSend < Clock::now() - 100ms) nextSend = Clock::now();
        }
    }

    Options opt_;
    std::vector<uint8_t> signal_;
    SOCKET listen_ = INVALID_SOCKET;
    int port_ = 0;
    bool ok_ = false;
    std::atomic<bool> stop_{false};
    std::thread thread_;
    std::mutex m_;
    std::vector<std::pair<uint8_t, uint32_t>> commands_;
};

// A loopback port with nothing listening: bind an ephemeral port, then release it.
int closedLoopbackPort() {
    WSADATA wsa{};
    WSAStartup(MAKEWORD(2, 2), &wsa);
    SOCKET s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int port = 0;
    if (::bind(s, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0) {
        int len = sizeof a;
        if (::getsockname(s, reinterpret_cast<sockaddr*>(&a), &len) == 0) port = ntohs(a.sin_port);
    }
    ::closesocket(s);
    WSACleanup();
    return port;
}

zse_status setTcp(const char* key, const std::string& jsonValue) { return zse_set_value(kOwner, key, jsonValue.c_str()); }

// Stops the source and restores the RTL-TCP settings the tests change and the File source, whatever happened.
struct Restore {
    ~Restore() {
        zse_stop();
        setTcp("host", js("localhost"));
        setTcp("port", "1234");
        setTcp("gainMode", js("auto"));
        zse_select_source("File");
    }
};

// Selects RTL-TCP pointed at 127.0.0.1:<port>.
void useServer(int port) {
    ASSERT_EQ(zse_stop(), ZSE_OK);
    ASSERT_EQ(zse_select_source(kSource), ZSE_OK) << zse_last_error();
    ASSERT_EQ(setTcp("host", js("127.0.0.1")), ZSE_OK) << zse_last_error();
    ASSERT_EQ(setTcp("port", std::to_string(port)), ZSE_OK) << zse_last_error();
}

}  // namespace

TEST(RtlTcpSource, OwnerListed) {
    REQUIRE_ENGINE();
    const nlohmann::json owners = fetchJson([](char* b, size_t c, size_t* n) { return zse_list_owners(b, c, n); });
    EXPECT_NE(std::find(owners.begin(), owners.end(), kOwner), owners.end()) << owners.dump();
    const nlohmann::json sources = fetchJson([](char* b, size_t c, size_t* n) { return zse_list_sources(b, c, n); });
    EXPECT_NE(std::find(sources.begin(), sources.end(), kSource), sources.end()) << sources.dump();
}

TEST(RtlTcpSource, StreamsFromLoopbackServer) {
    REQUIRE_ENGINE();
    Restore restore;
    FakeRtlTcpServer server({});
    ASSERT_TRUE(server.ok());
    useServer(server.port());
    Recorder rec;
    const zse_fft_ring* ring = nullptr;
    ASSERT_EQ(zse_fft_attach(&ring), ZSE_OK);

    ASSERT_EQ(zse_start(), ZSE_OK) << zse_last_error();
    auto started = rec.waitFor([](const Recorder::Event& e) { return e.type == ZSE_EVT_SOURCE_STARTED && e.owner == kSource; }, kWait);
    EXPECT_EQ(started.type, ZSE_EVT_SOURCE_STARTED);

    // FFT frames keep arriving from the network samples
    const int64_t seq0 = ring->write_seq;
    const auto deadline = Clock::now() + kWait;
    while (ring->write_seq < seq0 + 3 && Clock::now() < deadline) std::this_thread::sleep_for(10ms);
    EXPECT_GE(ring->write_seq, seq0 + 3) << "no FFT frames within the budget";

    double centre = 0;
    int locked = 0;
    ASSERT_EQ(zse_get_center_frequency(&centre, &locked), ZSE_OK);
    EXPECT_TRUE(server.waitForCommand(0x01, uint32_t(centre))) << "centre " << centre << "; got " << server.describe();
    EXPECT_TRUE(server.waitForCommand(0x02, 1024000)) << server.describe();
    EXPECT_TRUE(server.waitForCommand(0x03, 0)) << "automatic gain by default; got " << server.describe();

    // A retune while running is sent too
    ASSERT_EQ(zse_tune(101.5e6), ZSE_OK) << zse_last_error();
    EXPECT_TRUE(server.waitForCommand(0x01, 101500000)) << server.describe();
    EXPECT_EQ(zse_stop(), ZSE_OK);
    ASSERT_EQ(zse_tune(centre), ZSE_OK);
}

TEST(RtlTcpSource, ManualGainSendsIndex) {
    REQUIRE_ENGINE();
    Restore restore;
    FakeRtlTcpServer server({});
    ASSERT_TRUE(server.ok());
    useServer(server.port());
    ASSERT_EQ(setTcp("gainMode", js("manual")), ZSE_OK) << zse_last_error();
    ASSERT_EQ(setTcp("gain", "49.6"), ZSE_OK) << zse_last_error();
    ASSERT_EQ(zse_start(), ZSE_OK) << zse_last_error();
    EXPECT_TRUE(server.waitForCommand(0x03, 1)) << server.describe();
    EXPECT_TRUE(server.waitForCommand(0x0D, 28)) << server.describe();
    // Live: a gain change while running is sent as the nearest R820T step (0 dB -> index 0)
    ASSERT_EQ(setTcp("gain", "0"), ZSE_OK) << zse_last_error();
    EXPECT_TRUE(server.waitForCommand(0x0D, 0)) << server.describe();
}

TEST(RtlTcpSource, HostWithPortSetsBoth) {
    REQUIRE_ENGINE();
    Restore restore;
    ASSERT_EQ(setTcp("host", js("127.0.0.1:4321")), ZSE_OK) << zse_last_error();
    EXPECT_EQ(moduletest::value(kOwner, "port"), "4321");
    EXPECT_EQ(moduletest::value(kOwner, "host"), js("127.0.0.1")) << "the host is stored without the port";
    ASSERT_EQ(setTcp("host", js("[::1]:5555")), ZSE_OK) << zse_last_error();
    EXPECT_EQ(moduletest::value(kOwner, "host"), js("::1"));
    EXPECT_EQ(moduletest::value(kOwner, "port"), "5555");
}

TEST(RtlTcpSource, BadHostRejectedWithMessage) {
    REQUIRE_ENGINE();
    Restore restore;
    const std::string before = moduletest::value(kOwner, "host");
    EXPECT_EQ(setTcp("host", js("a b")), ZSE_ERR_REJECTED);
    EXPECT_EQ(std::string(zse_last_error()).rfind("Type a computer name", 0), 0u) << zse_last_error();
    EXPECT_EQ(setTcp("host", js("http://x/y")), ZSE_ERR_REJECTED);
    EXPECT_EQ(moduletest::value(kOwner, "host"), before);
}

TEST(RtlTcpSource, HostWhileRunningRejected) {
    REQUIRE_ENGINE();
    Restore restore;
    FakeRtlTcpServer server({});
    ASSERT_TRUE(server.ok());
    useServer(server.port());
    ASSERT_EQ(zse_start(), ZSE_OK) << zse_last_error();
    EXPECT_EQ(setTcp("host", js("10.0.0.1")), ZSE_ERR_REJECTED);
    EXPECT_STREQ(zse_last_error(), "Stop the radio before changing the server.");
    EXPECT_EQ(setTcp("port", "999"), ZSE_ERR_REJECTED);
    EXPECT_EQ(setTcp("sampleRate", js("2400000")), ZSE_ERR_REJECTED);
    EXPECT_EQ(moduletest::value(kOwner, "host"), js("127.0.0.1"));
    ASSERT_EQ(zse_stop(), ZSE_OK);
    EXPECT_EQ(setTcp("host", js("10.0.0.1")), ZSE_OK) << zse_last_error();
}

TEST(RtlTcpSource, RefusedSaysNothingListening) {
    REQUIRE_ENGINE();
    Restore restore;
    const int port = closedLoopbackPort();
    ASSERT_NE(port, 0);
    useServer(port);
    const auto t0 = Clock::now();
    EXPECT_EQ(zse_start(), ZSE_ERR_DEVICE);
    const double elapsed = secondsSince(t0);
    const std::string err = zse_last_error();
    EXPECT_LE(elapsed, 5.0) << "a refused connection is fast (R14)";
    EXPECT_NE(err.find("nothing is listening"), std::string::npos) << err;
    int running = -1;
    ASSERT_EQ(zse_is_running(&running), ZSE_OK);
    EXPECT_EQ(running, 0);
}

TEST(RtlTcpSource, SilentServerFailsWithinBudget) {
    REQUIRE_ENGINE();
    Restore restore;
    FakeRtlTcpServer::Options o;
    o.greeting.clear();
    o.silent = true;
    FakeRtlTcpServer server(o);
    ASSERT_TRUE(server.ok());
    useServer(server.port());
    const auto t0 = Clock::now();
    EXPECT_EQ(zse_start(), ZSE_ERR_DEVICE);
    const double elapsed = secondsSince(t0);
    const std::string err = zse_last_error();
    EXPECT_GE(elapsed, 2.5) << err;
    EXPECT_LE(elapsed, 13.0) << err;
    EXPECT_NE(err.find("sent nothing"), std::string::npos) << err;
}

TEST(RtlTcpSource, NotRtlTcpServerSaysSo) {
    REQUIRE_ENGINE();
    Restore restore;
    FakeRtlTcpServer::Options o;
    const std::string http = "HTTP/1.1 200";
    o.greeting.assign(http.begin(), http.end());
    o.silent = true;
    FakeRtlTcpServer server(o);
    ASSERT_TRUE(server.ok());
    useServer(server.port());
    EXPECT_EQ(zse_start(), ZSE_ERR_DEVICE);
    const std::string err = zse_last_error();
    EXPECT_NE(err.find("isn't an rtl_tcp server"), std::string::npos) << err;
}

TEST(RtlTcpSource, ServerCloseReportsLost) {
    REQUIRE_ENGINE();
    Restore restore;
    FakeRtlTcpServer::Options o;
    o.closeAfter = 1000ms;
    FakeRtlTcpServer server(o);
    ASSERT_TRUE(server.ok());
    useServer(server.port());
    Recorder rec;
    ASSERT_EQ(zse_start(), ZSE_OK) << zse_last_error();
    auto lost = rec.waitFor([](const Recorder::Event& e) { return e.type == ZSE_EVT_DEVICE_LOST && e.owner == kSource; }, kWait);
    ASSERT_EQ(lost.type, ZSE_EVT_DEVICE_LOST);
    EXPECT_EQ(lost.payload.value("message", std::string()), "The rtl_tcp server closed the connection.");
    auto stopped = rec.waitFor([](const Recorder::Event& e) {
        return e.type == ZSE_EVT_SOURCE_STOPPED && e.owner == kSource && e.payload.value("reason", std::string()) == "lost";
    }, kWait);
    EXPECT_EQ(stopped.type, ZSE_EVT_SOURCE_STOPPED);
    int running = -1;
    ASSERT_EQ(zse_is_running(&running), ZSE_OK);
    EXPECT_EQ(running, 0);
}
