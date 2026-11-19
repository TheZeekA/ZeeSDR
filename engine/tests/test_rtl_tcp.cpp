// SPDX-License-Identifier: GPL-3.0-or-later
// rtl_tcp source units (engine/sdrpp/source_modules/rtl_tcp_source/src): endpoint parsing, the rtl_tcp wire protocol
// and the bounded TCP connection. Nothing here needs a dongle, a DNS server or the internet: the TCP tests use a
// loopback listener owned by the test, the RFC 5737 address 192.0.2.1 (unroutable) and the RFC 2606 name
// nonexistent.invalid (R35). Every wait is bounded; budgets are checked with R14 bounds (budget - 0.5 s .. budget + 10 s).
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>

#include <bounded_tcp.h>  // module-private headers, see tests/CMakeLists.txt
#include <endpoint.h>
#include <rtl_tcp_proto.h>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <thread>
#include <vector>

using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

namespace {

double secondsSince(Clock::time_point t0) { return std::chrono::duration<double>(Clock::now() - t0).count(); }

// ---------------------------------------------------------------------------------------------------------------
// A loopback TCP listener owned by the test. accept runs on its own thread with a bounded select loop, so a test
// that never connects cannot hang it; the destructor stops and joins it and closes every socket.
class LoopbackServer {
public:
    // What the server does with an accepted connection (on the accept thread).
    using Handler = std::function<void(SOCKET client, const std::atomic<bool>& stop)>;

    explicit LoopbackServer(Handler handler = {}) : handler_(std::move(handler)) {
        WSADATA wsa{};
        WSAStartup(MAKEWORD(2, 2), &wsa);
        listen_ = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        a.sin_port = 0;
        ok_ = listen_ != INVALID_SOCKET && ::bind(listen_, reinterpret_cast<sockaddr*>(&a), sizeof a) == 0 &&
              ::listen(listen_, 4) == 0;
        int len = sizeof a;
        if (ok_ && ::getsockname(listen_, reinterpret_cast<sockaddr*>(&a), &len) == 0) port_ = ntohs(a.sin_port);
        if (ok_) thread_ = std::thread([this] { run(); });
    }
    ~LoopbackServer() {
        stop_ = true;
        if (thread_.joinable()) thread_.join();
        if (listen_ != INVALID_SOCKET) ::closesocket(listen_);
        WSACleanup();
    }
    LoopbackServer(const LoopbackServer&) = delete;
    LoopbackServer& operator=(const LoopbackServer&) = delete;

    bool ok() const { return ok_ && port_ != 0; }
    int port() const { return port_; }
    bool accepted() const { return accepted_; }
    void stop() { stop_ = true; }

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
            accepted_ = true;
            if (handler_) handler_(c, stop_);
            else
                while (!stop_) std::this_thread::sleep_for(10ms);  // silent: hold the connection open
            ::closesocket(c);
        }
    }

    Handler handler_;
    SOCKET listen_ = INVALID_SOCKET;
    int port_ = 0;
    bool ok_ = false;
    std::atomic<bool> stop_{false};
    std::atomic<bool> accepted_{false};
    std::thread thread_;
};

// Waits on the server side for `n` bytes (bounded); returns what arrived.
std::vector<uint8_t> serverRead(SOCKET c, size_t n, const std::atomic<bool>& stop) {
    std::vector<uint8_t> got;
    auto deadline = Clock::now() + 10s;
    while (got.size() < n && !stop && Clock::now() < deadline) {
        fd_set fds;
        FD_ZERO(&fds);
        FD_SET(c, &fds);
        timeval tv{0, 50000};
        if (::select(0, &fds, nullptr, nullptr, &tv) <= 0) continue;
        uint8_t buf[256];
        int r = ::recv(c, reinterpret_cast<char*>(buf), static_cast<int>(std::min(sizeof buf, n - got.size())), 0);
        if (r <= 0) break;
        got.insert(got.end(), buf, buf + r);
    }
    return got;
}

void serverSend(SOCKET c, const std::vector<uint8_t>& bytes) {
    ::send(c, reinterpret_cast<const char*>(bytes.data()), static_cast<int>(bytes.size()), 0);
}

std::vector<uint8_t> greetingBytes(uint32_t tuner, uint32_t gains) {
    return {'R', 'T', 'L', '0', uint8_t(tuner >> 24), uint8_t(tuner >> 16), uint8_t(tuner >> 8), uint8_t(tuner),
            uint8_t(gains >> 24), uint8_t(gains >> 16), uint8_t(gains >> 8), uint8_t(gains)};
}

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

}  // namespace

// ===============================================================================================================
// Endpoint parsing

TEST(RtlTcpEndpoint, ParsesAndRejects) {
    struct Accepted {
        const char* text;
        const char* host;
        std::optional<int> port;
    };
    const Accepted accepted[] = {
        {"192.168.1.5", "192.168.1.5", std::nullopt},
        {" pi.local:1235 ", "pi.local", 1235},
        {"[::1]:1234", "::1", 1234},
        {"::1", "::1", std::nullopt},
        {"rtl_tcp://h:99", "h", 99},
        // beyond the brief's table
        {"tcp://raspberrypi.local", "raspberrypi.local", std::nullopt},
        {"\t127.0.0.1:1234\r\n", "127.0.0.1", 1234},
        {"[2001:db8::7]", "2001:db8::7", std::nullopt},
        {"2001:db8:0:0:0:0:0:1", "2001:db8:0:0:0:0:0:1", std::nullopt},
        {"::ffff:192.0.2.1", "::ffff:192.0.2.1", std::nullopt},
        {"h:1", "h", 1},
        {"h:65535", "h", 65535},
        {"RTL_TCP://Pi-4.lan:01234", "Pi-4.lan", 1234},
    };
    for (const auto& a : accepted) {
        SCOPED_TRACE(a.text);
        auto e = zeesdr::parseRtlTcpEndpoint(a.text);
        EXPECT_TRUE(e.ok) << e.error;
        EXPECT_EQ(e.host, a.host);
        EXPECT_EQ(e.port, a.port);
        EXPECT_TRUE(e.error.empty());
    }

    std::string longName;
    while (longName.size() < 300) longName += "abcdefghij.";
    longName.resize(300);
    longName.back() = 'x';
    const std::string label64(64, 'a');
    const std::string label63(63, 'a');
    ASSERT_TRUE(zeesdr::parseRtlTcpEndpoint(label63 + ".local").ok);

    const std::string rejected[] = {
        "", "a b", "h:0", "h:70000", "h:abc", longName, "http://x/y", "h;rm", label64 + ".local",
        // beyond the brief's table
        "   ", "host:99999", "http://x/", "h:", ":1234", "[::1", "[::1]x", "[::1]:0", "[h]:1", "a..b", ".a", "a.",
        "a:b:c", "1:2:3:4:5:6:7:8:9", "::1::", "rtl_tcp://", "h:12345678901234567890", "h:-1", "h:+1", "1.2.3.256",
        "1.2.3", "1234", "192.168.001.020", "010.0.0.1", "1.2.3.00", "::ffff:192.168.001.1", std::string("h\0x", 3), "h\xC3\xA9", "h:1:2", "[::1]:1:2", "[fe80::1%eth0]", "h/x",
        std::string(100000, 'a'),
    };
    const std::string expectedError =
        "Type a computer name or IP address, like 192.168.1.20 or raspberrypi.local (optionally followed by :1234).";
    for (const auto& r : rejected) {
        SCOPED_TRACE(r.size() > 80 ? r.substr(0, 80) + "..." : r);
        auto e = zeesdr::parseRtlTcpEndpoint(r);
        EXPECT_FALSE(e.ok) << "host=" << e.host;
        EXPECT_EQ(e.error, expectedError);
    }
}

// ===============================================================================================================
// Protocol

TEST(RtlTcpProto, GreetingValid) {
    auto g = greetingBytes(5, 29);
    auto r = zeesdr::parseGreeting(g.data(), g.size());
    ASSERT_TRUE(r.has_value());
    EXPECT_EQ(r->tunerType, 5u);
    EXPECT_EQ(r->gainCount, 29u);

    auto big = greetingBytes(0x01020304u, 0xFFFFFFFFu);  // big-endian fields; a hostile gain count is clamped to 64
    r = zeesdr::parseGreeting(big.data(), big.size());
    ASSERT_TRUE(r.has_value());
    EXPECT_EQ(r->tunerType, 0x01020304u);
    EXPECT_EQ(r->gainCount, 64u);
}

TEST(RtlTcpProto, GreetingBadMagic) {
    const uint8_t http[12] = {'H', 'T', 'T', 'P', '/', '1', '.', '1', ' ', '2', '0', '0'};
    EXPECT_FALSE(zeesdr::parseGreeting(http, sizeof http).has_value());
    auto g = greetingBytes(5, 29);
    g[3] = '1';
    EXPECT_FALSE(zeesdr::parseGreeting(g.data(), g.size()).has_value());
}

TEST(RtlTcpProto, GreetingShort) {
    auto g = greetingBytes(5, 29);
    EXPECT_FALSE(zeesdr::parseGreeting(g.data(), 11).has_value());
    EXPECT_FALSE(zeesdr::parseGreeting(g.data(), 0).has_value());
    EXPECT_FALSE(zeesdr::parseGreeting(nullptr, 12).has_value());
    g.push_back(0);
    EXPECT_FALSE(zeesdr::parseGreeting(g.data(), g.size()).has_value());  // exactly 12 bytes
}

TEST(RtlTcpProto, CommandIsBigEndian) {
    auto c = zeesdr::encodeCommand(1, 100000000);
    const std::array<uint8_t, 5> expected = {0x01, 0x05, 0xF5, 0xE1, 0x00};
    EXPECT_EQ(c, expected);
    auto d = zeesdr::encodeCommand(0x0D, 0xFFFFFF9Cu);  // a negative gain as uint32
    const std::array<uint8_t, 5> expected2 = {0x0D, 0xFF, 0xFF, 0xFF, 0x9C};
    EXPECT_EQ(d, expected2);
}

TEST(RtlTcpProto, GainDbToIndexPerTuner) {
    constexpr uint32_t kE4000 = 1, kFC0012 = 2, kFC0013 = 3, kFC2580 = 4, kR820T = 5, kR828D = 6;
    const auto& r820t = zeesdr::tunerGainTable(kR820T);
    ASSERT_EQ(r820t.size(), 29u);
    EXPECT_EQ(r820t.front(), 0);
    EXPECT_EQ(r820t.back(), 496);
    EXPECT_EQ(zeesdr::gainIndexForDb(kR820T, 0.0), 0);
    EXPECT_EQ(zeesdr::gainIndexForDb(kR820T, 49.6), 28);
    EXPECT_EQ(zeesdr::gainIndexForDb(kR820T, 30.0), 16);  // 29.7 dB is the nearest step
    EXPECT_EQ(r820t[16], 297);
    EXPECT_EQ(zeesdr::gainIndexForDb(kR820T, -20.0), 0);   // below the table
    EXPECT_EQ(zeesdr::gainIndexForDb(kR820T, 100.0), 28);  // above the table
    EXPECT_EQ(zeesdr::gainIndexForDb(kR820T, std::nan("")), 0);

    // An unknown tuner uses the R820T table.
    EXPECT_EQ(&zeesdr::tunerGainTable(0), &r820t);
    EXPECT_EQ(&zeesdr::tunerGainTable(99), &r820t);
    EXPECT_EQ(zeesdr::gainIndexForDb(99, 49.6), 28);
    EXPECT_EQ(zeesdr::gainIndexForDb(0, 30.0), 16);

    EXPECT_EQ(zeesdr::tunerGainTable(kR828D), r820t);
    EXPECT_EQ(zeesdr::tunerGainTable(kE4000).size(), 14u);
    EXPECT_EQ(zeesdr::tunerGainTable(kE4000).front(), -10);
    EXPECT_EQ(zeesdr::tunerGainTable(kE4000).back(), 420);
    EXPECT_EQ(zeesdr::gainIndexForDb(kE4000, 42.0), 13);
    EXPECT_EQ(zeesdr::tunerGainTable(kFC0012).size(), 5u);
    EXPECT_EQ(zeesdr::gainIndexForDb(kFC0012, 18.0), 3);  // 17.9 dB
    EXPECT_EQ(zeesdr::tunerGainTable(kFC0013).size(), 23u);
    EXPECT_EQ(zeesdr::tunerGainTable(kFC0013).back(), 197);
    EXPECT_EQ(zeesdr::tunerGainTable(kFC2580).size(), 1u);
    EXPECT_EQ(zeesdr::gainIndexForDb(kFC2580, 30.0), 0);
}

TEST(RtlTcpProto, OddByteCountKeepsPairs) {
    {
        zeesdr::IqConverter conv;
        dsp::complex_t out[3]{};
        const uint8_t a[] = {0, 255, 128};
        ASSERT_EQ(conv.convert(a, 3, out), 1u);
        EXPECT_FLOAT_EQ(out[0].re, -1.0f);
        EXPECT_FLOAT_EQ(out[0].im, 1.0f);
        const uint8_t b[] = {127};
        ASSERT_EQ(conv.convert(b, 1, out), 1u);
        EXPECT_NEAR(out[0].re, 0.0039f, 1e-4);
        EXPECT_NEAR(out[0].im, -0.0039f, 1e-4);
        EXPECT_FLOAT_EQ(out[0].re, 0.5f / 127.5f);
        EXPECT_EQ(conv.convert(nullptr, 0, out), 0u);
    }

    // 10 000 random splits of a known buffer: every split yields exactly the samples of the whole buffer, and no
    // call writes more than n/2 + 1 samples (a sentinel after that bound must survive).
    std::mt19937 rng(20261119);
    std::vector<uint8_t> data(1001);
    for (auto& b : data) b = static_cast<uint8_t>(rng());
    std::vector<dsp::complex_t> reference(data.size() / 2);
    for (size_t i = 0; i < reference.size(); i++)
        reference[i] = {(data[2 * i] - 127.5f) / 127.5f, (data[2 * i + 1] - 127.5f) / 127.5f};

    const dsp::complex_t sentinel{12345.0f, -12345.0f};
    for (int iter = 0; iter < 10000; iter++) {
        zeesdr::IqConverter conv;
        std::vector<dsp::complex_t> got;
        got.reserve(reference.size());
        size_t pos = 0;
        while (pos < data.size()) {
            size_t n = std::min<size_t>(data.size() - pos, rng() % 9);  // 0..8 bytes, often odd
            std::vector<dsp::complex_t> out(n / 2 + 2, sentinel);
            size_t k = conv.convert(data.data() + pos, n, out.data());
            ASSERT_LE(k, n / 2 + 1);
            ASSERT_EQ(out[n / 2 + 1].re, sentinel.re) << "wrote past n/2 + 1";
            got.insert(got.end(), out.begin(), out.begin() + k);
            pos += n;
        }
        ASSERT_EQ(got.size(), reference.size()) << "iteration " << iter;
        for (size_t i = 0; i < got.size(); i++) {
            ASSERT_EQ(got[i].re, reference[i].re) << "iteration " << iter << " sample " << i;
            ASSERT_EQ(got[i].im, reference[i].im) << "iteration " << iter << " sample " << i;
        }
    }

    // reset() drops a pending odd byte.
    zeesdr::IqConverter conv;
    dsp::complex_t out[2]{};
    const uint8_t odd[] = {7};
    EXPECT_EQ(conv.convert(odd, 1, out), 0u);
    conv.reset();
    const uint8_t pair[] = {255, 0};
    ASSERT_EQ(conv.convert(pair, 2, out), 1u);
    EXPECT_FLOAT_EQ(out[0].re, 1.0f);
    EXPECT_FLOAT_EQ(out[0].im, -1.0f);
}

TEST(RtlTcpProto, MaxReadBytesFitsStreamBuffer) {
    EXPECT_LE(zeesdr::maxReadBytes(3.2e6), size_t(2) * (STREAM_BUFFER_SIZE - 1));
    EXPECT_EQ(zeesdr::maxReadBytes(3.2e6), 32000u);
    EXPECT_EQ(zeesdr::maxReadBytes(1.024e6), 10240u);
    EXPECT_EQ(zeesdr::maxReadBytes(1e12), size_t(2) * (STREAM_BUFFER_SIZE - 1));  // capped
    EXPECT_GE(zeesdr::maxReadBytes(0.0), 2u);                                       // never a zero-size buffer
    EXPECT_GE(zeesdr::maxReadBytes(-5.0), 2u);
    EXPECT_GE(zeesdr::maxReadBytes(std::nan("")), 2u);
    EXPECT_LE(zeesdr::maxReadBytes(std::nan("")), size_t(2) * (STREAM_BUFFER_SIZE - 1));
}

TEST(RtlTcpProto, ErrorCopyIsExact) {
    using zeesdr::TcpError;
    EXPECT_EQ(zeesdr::tcpErrorText(TcpError::BadName, "pi.local", 1234),
              "Couldn't find the computer \xE2\x80\x9Cpi.local\xE2\x80\x9D. Check the name, or use its IP address "
              "(for example 192.168.1.20).");
    EXPECT_EQ(zeesdr::tcpErrorText(TcpError::NameTimeout, "pi.local", 1234),
              "Looking up \xE2\x80\x9Cpi.local\xE2\x80\x9D took too long. Check your network connection, or use the "
              "IP address instead.");
    EXPECT_EQ(zeesdr::tcpErrorText(TcpError::Refused, "10.0.0.2", 1234),
              "10.0.0.2 answered, but nothing is listening on port 1234. Is rtl_tcp running there? Start it with: "
              "rtl_tcp -a 0.0.0.0");
    const std::string noAnswer = "No answer from 10.0.0.2:1235 within 5 seconds. Check that the computer is on and on "
                                 "your network, and that its firewall allows port 1235.";
    EXPECT_EQ(zeesdr::tcpErrorText(TcpError::ConnectTimeout, "10.0.0.2", 1235), noAnswer);
    EXPECT_EQ(zeesdr::tcpErrorText(TcpError::Unreachable, "10.0.0.2", 1235), noAnswer);
    EXPECT_EQ(zeesdr::greetingTimeoutText("10.0.0.2", 1234),
              "10.0.0.2:1234 accepted the connection but sent nothing. Is rtl_tcp running there, and is another "
              "program already connected to it?");
    EXPECT_EQ(zeesdr::notRtlTcpText("10.0.0.2", 80),
              "10.0.0.2:80 isn't an rtl_tcp server (it didn't introduce itself as one). Check the port number.");
    // An IPv6 host is bracketed where a port follows it, so the address stays readable.
    EXPECT_EQ(zeesdr::notRtlTcpText("::1", 80),
              "[::1]:80 isn't an rtl_tcp server (it didn't introduce itself as one). Check the port number.");
    for (auto e : {TcpError::Closed, TcpError::Stalled, TcpError::Io})
        EXPECT_FALSE(zeesdr::tcpErrorText(e, "h", 1).empty());
}

// ===============================================================================================================
// Bounded TCP

TEST(BoundedTcp, ConnectsToLoopbackListener) {
    std::promise<std::vector<uint8_t>> received;
    LoopbackServer server([&](SOCKET c, const std::atomic<bool>& stop) {
        serverSend(c, greetingBytes(5, 29));
        received.set_value(serverRead(c, 5, stop));
        while (!stop) std::this_thread::sleep_for(10ms);
    });
    ASSERT_TRUE(server.ok());

    zeesdr::BoundedTcp tcp;
    auto t0 = Clock::now();
    ASSERT_EQ(tcp.connect("127.0.0.1", server.port(), 5000ms, 5000ms), zeesdr::TcpError::None);
    EXPECT_LE(secondsSince(t0), 5.0);
    EXPECT_TRUE(tcp.isOpen());

    std::array<uint8_t, 12> greeting{};
    ASSERT_EQ(tcp.recvExact(greeting.data(), greeting.size(), 3000ms), zeesdr::TcpError::None);
    auto g = zeesdr::parseGreeting(greeting.data(), greeting.size());
    ASSERT_TRUE(g.has_value());
    EXPECT_EQ(g->tunerType, 5u);

    auto cmd = zeesdr::encodeCommand(1, 100000000);
    ASSERT_TRUE(tcp.sendAll(cmd.data(), cmd.size()));
    auto fut = received.get_future();
    ASSERT_EQ(fut.wait_for(15s), std::future_status::ready);
    auto got = fut.get();
    EXPECT_EQ(got, std::vector<uint8_t>(cmd.begin(), cmd.end()));

    tcp.close();
    EXPECT_FALSE(tcp.isOpen());
    EXPECT_FALSE(tcp.sendAll(cmd.data(), cmd.size()));
    uint8_t b;
    EXPECT_LT(tcp.recvSome(&b, 1, 100ms), 0);
}

TEST(BoundedTcp, LocalhostNameResolves) {
    LoopbackServer server;
    ASSERT_TRUE(server.ok());
    zeesdr::BoundedTcp tcp;
    // "localhost" may resolve to ::1 first (refused on this IPv4-only listener), then 127.0.0.1.
    EXPECT_EQ(tcp.connect("localhost", server.port(), 5000ms, 10000ms), zeesdr::TcpError::None);
}

TEST(BoundedTcp, RefusedIsFast) {
    int port = closedLoopbackPort();
    ASSERT_NE(port, 0);
    zeesdr::BoundedTcp tcp;
    auto t0 = Clock::now();
    EXPECT_EQ(tcp.connect("127.0.0.1", port, 5000ms, 5000ms), zeesdr::TcpError::Refused);
    EXPECT_LE(secondsSince(t0), 5.0);
    EXPECT_FALSE(tcp.isOpen());
}

TEST(BoundedTcp, UnroutableTimesOutWithinBudget) {
    zeesdr::BoundedTcp tcp;
    auto t0 = Clock::now();
    auto err = tcp.connect("192.0.2.1", 1234, 5000ms, 5000ms);
    double elapsed = secondsSince(t0);
    if (err == zeesdr::TcpError::Unreachable) SUCCEED() << "unreachable after " << elapsed << " s";
    else {
        EXPECT_EQ(err, zeesdr::TcpError::ConnectTimeout) << "elapsed " << elapsed << " s";
        EXPECT_GE(elapsed, 4.5);
        EXPECT_LE(elapsed, 15.0);
    }
    EXPECT_FALSE(tcp.isOpen());
}

TEST(BoundedTcp, InvalidNameFailsWithinBudget) {
    zeesdr::BoundedTcp tcp;
    auto t0 = Clock::now();
    auto err = tcp.connect("nonexistent.invalid", 1234, 5000ms, 5000ms);
    double elapsed = secondsSince(t0);
    EXPECT_TRUE(err == zeesdr::TcpError::BadName || err == zeesdr::TcpError::NameTimeout)
        << "error " << static_cast<int>(err) << " after " << elapsed << " s";
    EXPECT_LE(elapsed, 15.0);
}

TEST(BoundedTcp, InvalidInputIsRejectedWithoutNetwork) {
    zeesdr::BoundedTcp tcp;
    EXPECT_EQ(tcp.connect("", 1234, 1000ms, 1000ms), zeesdr::TcpError::BadName);
    EXPECT_EQ(tcp.connect("a b", 1234, 1000ms, 1000ms), zeesdr::TcpError::BadName);
    EXPECT_EQ(tcp.connect(std::string(300, 'a'), 1234, 1000ms, 1000ms), zeesdr::TcpError::BadName);
    EXPECT_EQ(tcp.connect("127.0.0.1", 0, 1000ms, 1000ms), zeesdr::TcpError::Io);
    EXPECT_EQ(tcp.connect("127.0.0.1", 70000, 1000ms, 1000ms), zeesdr::TcpError::Io);
}

TEST(BoundedTcp, CloseUnblocksRecv) {
    LoopbackServer server;  // accepts and stays silent
    ASSERT_TRUE(server.ok());
    zeesdr::BoundedTcp tcp;
    ASSERT_EQ(tcp.connect("127.0.0.1", server.port(), 5000ms, 5000ms), zeesdr::TcpError::None);

    std::atomic<int> result{1000};
    std::atomic<bool> done{false};
    Clock::time_point returnedAt{};
    std::thread worker([&] {
        uint8_t buf[64];
        result = tcp.recvSome(buf, sizeof buf, 30000ms);
        returnedAt = Clock::now();
        done = true;
    });
    std::this_thread::sleep_for(200ms);
    EXPECT_FALSE(done) << "recvSome returned " << result << " before cancel on a silent server";
    auto cancelledAt = Clock::now();
    tcp.cancel();
    auto deadline = Clock::now() + 5s;
    while (!done && Clock::now() < deadline) std::this_thread::sleep_for(5ms);
    ASSERT_TRUE(done) << "recvSome still blocked 5 s after cancel()";
    worker.join();
    EXPECT_LT(result.load(), 0);
    EXPECT_LE(std::chrono::duration<double>(returnedAt - cancelledAt).count(), 5.0);

    // Cancellation is sticky until close(): nothing else blocks either.
    uint8_t b;
    EXPECT_LT(tcp.recvSome(&b, 1, 30000ms), 0);
    EXPECT_EQ(tcp.recvExact(&b, 1, 30000ms), zeesdr::TcpError::Closed);
    EXPECT_FALSE(tcp.sendAll(&b, 1));
    tcp.close();
    EXPECT_FALSE(tcp.isOpen());
    tcp.cancel();  // harmless after close
    tcp.close();   // idempotent
}

TEST(BoundedTcp, ConnectSliceShares) {
    using zeesdr::connectSliceMs;
    EXPECT_EQ(connectSliceMs(5000, 1), 5000);   // last address gets everything
    EXPECT_EQ(connectSliceMs(5000, 2), 2500);   // even share, so a dead IPv6 address leaves time for IPv4
    EXPECT_EQ(connectSliceMs(5000, 4), 1500);   // 1250 raised to the floor
    EXPECT_EQ(connectSliceMs(1000, 4), 1000);   // never more than remains
    EXPECT_EQ(connectSliceMs(0, 2), 0);
    EXPECT_EQ(connectSliceMs(-5, 2), 0);
    EXPECT_EQ(connectSliceMs(5000, 0), 5000);   // nonsense count treated as one
    EXPECT_LT(connectSliceMs(5000, 2), 5000);
}

TEST(BoundedTcp, CloseDuringConnect) {
    auto tcp = std::make_unique<zeesdr::BoundedTcp>();
    std::atomic<bool> done{false};
    zeesdr::TcpError err = zeesdr::TcpError::None;
    Clock::time_point returnedAt{};
    std::thread worker([&] {
        err = tcp->connect("192.0.2.1", 1234, 5000ms, 30000ms);
        returnedAt = Clock::now();
        done = true;
    });
    std::this_thread::sleep_for(100ms);
    const bool wasRunning = !done;
    auto cancelledAt = Clock::now();
    tcp->cancel();
    auto deadline = Clock::now() + 5s;
    while (!done && Clock::now() < deadline) std::this_thread::sleep_for(5ms);
    ASSERT_TRUE(done) << "connect still blocked 5 s after cancel()";
    worker.join();
    if (!wasRunning) GTEST_SKIP() << "connect finished before cancel() (" << static_cast<int>(err) << "); nothing cancelled";
    EXPECT_EQ(err, zeesdr::TcpError::Closed);
    EXPECT_LE(std::chrono::duration<double>(returnedAt - cancelledAt).count(), 5.0);
    EXPECT_FALSE(tcp->isOpen());
    tcp.reset();  // destroying it after the cancel must not crash
}

TEST(BoundedTcp, CancelDuringNameLookup) {
    // The lookup of a name that may never resolve is cancelled: connect returns promptly and the object can be
    // destroyed while the system may still be finishing the lookup (its state is held apart, R11).
    for (int i = 0; i < 3; i++) {
        auto tcp = std::make_unique<zeesdr::BoundedTcp>();
        std::atomic<bool> done{false};
        zeesdr::TcpError err = zeesdr::TcpError::None;
        std::thread worker([&] {
            err = tcp->connect("cancel-test-" + std::to_string(i) + ".nonexistent.invalid", 1234, 30000ms, 5000ms);
            done = true;
        });
        std::this_thread::sleep_for(20ms);
        const bool wasRunning = !done;
        tcp->cancel();
        auto deadline = Clock::now() + 5s;
        while (!done && Clock::now() < deadline) std::this_thread::sleep_for(5ms);
        ASSERT_TRUE(done) << "connect still blocked 5 s after cancel()";
        worker.join();
        if (!wasRunning) GTEST_SKIP() << "the lookup finished before cancel() (" << static_cast<int>(err) << "); nothing cancelled";
        EXPECT_EQ(err, zeesdr::TcpError::Closed);
        tcp.reset();
    }
}

TEST(BoundedTcp, SilentServerStallsWithinBudget) {
    // A server that sends 5 of the 12 greeting bytes and then nothing: recvExact reports Stalled at its budget.
    LoopbackServer server([](SOCKET c, const std::atomic<bool>& stop) {
        serverSend(c, {'R', 'T', 'L', '0', 0});
        while (!stop) std::this_thread::sleep_for(10ms);
    });
    ASSERT_TRUE(server.ok());
    zeesdr::BoundedTcp tcp;
    ASSERT_EQ(tcp.connect("127.0.0.1", server.port(), 5000ms, 5000ms), zeesdr::TcpError::None);
    std::array<uint8_t, 12> greeting{};
    auto t0 = Clock::now();
    EXPECT_EQ(tcp.recvExact(greeting.data(), greeting.size(), 2000ms), zeesdr::TcpError::Stalled);
    double elapsed = secondsSince(t0);
    EXPECT_GE(elapsed, 1.5);
    EXPECT_LE(elapsed, 12.0);
    uint8_t b;
    t0 = Clock::now();
    EXPECT_EQ(tcp.recvSome(&b, 1, 500ms), 0);  // a timeout is 0, not an error
    EXPECT_GE(secondsSince(t0), 0.4);
}

TEST(BoundedTcp, ServerCloseIsReported) {
    // The server sends 7 bytes (an odd count) and closes: the client gets every byte, then "closed".
    LoopbackServer server([](SOCKET c, const std::atomic<bool>&) {
        serverSend(c, {1, 2, 3, 4, 5, 6, 7});
        ::shutdown(c, SD_SEND);
    });
    ASSERT_TRUE(server.ok());
    zeesdr::BoundedTcp tcp;
    ASSERT_EQ(tcp.connect("127.0.0.1", server.port(), 5000ms, 5000ms), zeesdr::TcpError::None);
    std::vector<uint8_t> got;
    auto deadline = Clock::now() + 10s;
    int r = 1;
    while (Clock::now() < deadline) {
        uint8_t buf[3];
        r = tcp.recvSome(buf, sizeof buf, 5000ms);
        if (r <= 0) break;
        ASSERT_LE(r, 3);
        got.insert(got.end(), buf, buf + r);
    }
    EXPECT_LT(r, 0);
    EXPECT_EQ(got, (std::vector<uint8_t>{1, 2, 3, 4, 5, 6, 7}));
    uint8_t b[4];
    EXPECT_EQ(tcp.recvExact(b, 4, 1000ms), zeesdr::TcpError::Closed);
}

TEST(BoundedTcp, ShortGreetingThenCloseIsClosed) {
    LoopbackServer server([](SOCKET c, const std::atomic<bool>&) {
        serverSend(c, {'R', 'T', 'L'});
        ::shutdown(c, SD_SEND);
    });
    ASSERT_TRUE(server.ok());
    zeesdr::BoundedTcp tcp;
    ASSERT_EQ(tcp.connect("127.0.0.1", server.port(), 5000ms, 5000ms), zeesdr::TcpError::None);
    std::array<uint8_t, 12> greeting{};
    EXPECT_EQ(tcp.recvExact(greeting.data(), greeting.size(), 3000ms), zeesdr::TcpError::Closed);
}

TEST(BoundedTcp, LargeStreamArrivesIntact) {
    // 4 MiB of patterned data through recvSome with a bounded buffer: nothing lost, nothing reordered.
    constexpr size_t kTotal = 4u << 20;
    LoopbackServer server([](SOCKET c, const std::atomic<bool>& stop) {
        std::vector<uint8_t> chunk(65536);
        size_t sent = 0;
        while (sent < kTotal && !stop) {
            size_t n = std::min(chunk.size(), kTotal - sent);
            for (size_t i = 0; i < n; i++) chunk[i] = static_cast<uint8_t>((sent + i) * 31u);
            int r = ::send(c, reinterpret_cast<const char*>(chunk.data()), static_cast<int>(n), 0);
            if (r <= 0) break;  // the client closed (a failed test): stop instead of blocking
            sent += static_cast<size_t>(r);
        }
        ::shutdown(c, SD_SEND);
        while (!stop) std::this_thread::sleep_for(10ms);
    });
    ASSERT_TRUE(server.ok());
    zeesdr::BoundedTcp tcp;
    ASSERT_EQ(tcp.connect("127.0.0.1", server.port(), 5000ms, 5000ms), zeesdr::TcpError::None);
    std::vector<uint8_t> buf(zeesdr::maxReadBytes(1.024e6));
    size_t total = 0;
    bool intact = true;
    auto deadline = Clock::now() + 30s;
    while (Clock::now() < deadline) {
        int r = tcp.recvSome(buf.data(), buf.size(), 10000ms);
        if (r <= 0) break;
        for (int i = 0; i < r && intact; i++) intact = buf[i] == static_cast<uint8_t>((total + i) * 31u);
        total += static_cast<size_t>(r);
    }
    EXPECT_EQ(total, kTotal);
    EXPECT_TRUE(intact);
}
