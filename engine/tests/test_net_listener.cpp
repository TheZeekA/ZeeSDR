// SPDX-License-Identifier: GPL-3.0-or-later
// zeesdr_net TcpListener (engine/zeesdr/net/listener.h) over real loopback sockets. Ports come from freePort(); nothing
// binds a non-loopback address (the Network scope is tested through the ZEESDR_TESTING override, ruling B4).
#include <gtest/gtest.h>
#include "support/free_port.h"
#include <zeesdr/net/listener.h>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace zeesdr::net;
using namespace std::chrono_literals;

namespace {

// A blocking test client with a receive timeout.
struct Client {
    SOCKET s = INVALID_SOCKET;
    Client(const char* ip, int port) {
        zeesdr::test::freePort();  // makes sure Winsock is started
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
    // Abortive close: a test that connects a thousand times must not leave a thousand client ports in TIME_WAIT
    ~Client() {
        if (s == INVALID_SOCKET) return;
        linger l{1, 0};
        setsockopt(s, SOL_SOCKET, SO_LINGER, reinterpret_cast<const char*>(&l), sizeof l);
        closesocket(s);
    }
    bool ok() const { return s != INVALID_SOCKET; }
    bool send(const std::string& d) { return ::send(s, d.data(), static_cast<int>(d.size()), 0) == static_cast<int>(d.size()); }
    // > 0 bytes, 0 the server closed, -1 timeout or error
    int recvWait(std::string& out, std::chrono::milliseconds timeout) {
        WSAPOLLFD p{s, POLLRDNORM, 0};
        const int r = WSAPoll(&p, 1, static_cast<INT>(timeout.count()));
        if (r <= 0) return -1;
        char buf[4096];
        const int got = recv(s, buf, sizeof buf, 0);
        if (got > 0) out.append(buf, static_cast<size_t>(got));
        return got < 0 ? 0 : got;  // a reset counts as closed
    }
    // True when the server closed within the timeout (EOF or reset)
    bool closedWithin(std::chrono::milliseconds timeout) {
        const auto end = std::chrono::steady_clock::now() + timeout;
        std::string sink;
        while (std::chrono::steady_clock::now() < end) {
            const int r = recvWait(sink, 50ms);
            if (r == 0) return true;
        }
        return false;
    }
};

ListenerLimits limits(int max = 4) {
    ListenerLimits l;
    l.maxConnections = max;
    return l;
}

void echo(Connection& c) {
    uint8_t buf[1024];
    for (;;) {
        const int n = c.recvSome(buf, sizeof buf, 1s);
        if (n < 0) return;
        if (n > 0 && !c.sendAll(buf, static_cast<size_t>(n))) return;
    }
}

bool waitFor(const std::function<bool()>& pred, std::chrono::milliseconds timeout = 2s) {
    const auto end = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < end) {
        if (pred()) return true;
        std::this_thread::sleep_for(5ms);
    }
    return pred();
}

}  // namespace

TEST(NetListener, AcceptsAndEchoes) {
    TcpListener l;
    auto st = l.start(Scope::ThisComputer, 0, limits(), echo, {});
    ASSERT_TRUE(st.ok) << st.error;
    Client c("127.0.0.1", st.boundPort);
    ASSERT_TRUE(c.ok());
    ASSERT_TRUE(c.send("hello"));
    std::string got;
    while (got.size() < 5 && c.recvWait(got, 2s) > 0) {}
    EXPECT_EQ(got, "hello");
    ASSERT_TRUE(waitFor([&] { return l.count() == 1; }));
    // The handler counts its bytes after send() returns, which can be just after the client already has them: wait
    // for the counter (this raced under parallel load)
    ASSERT_TRUE(waitFor([&] {
        auto cs = l.connections();
        return cs.size() == 1 && cs[0].bytesOut == 5;
    }));
    auto conns = l.connections();
    ASSERT_EQ(conns.size(), 1u);
    EXPECT_EQ(conns[0].peer.rfind("127.0.0.1:", 0), 0u) << conns[0].peer;
    EXPECT_EQ(conns[0].bytesIn, 5u);
    EXPECT_EQ(conns[0].bytesOut, 5u);
    EXPECT_GT(conns[0].sinceMs, 0);
}

TEST(NetListener, BindsLoopbackOnlyByDefault) {
    TcpListener l;
    auto st = l.start(Scope::ThisComputer, 0, limits(), echo, {});
    ASSERT_TRUE(st.ok) << st.error;
    EXPECT_EQ(st.address, "127.0.0.1:" + std::to_string(st.boundPort));
}

// Ruling B4: the Network scope binds 0.0.0.0, except that a ZEESDR_TESTING build may override it with a loopback
// address, which every live test uses.
TEST(NetListener, NetworkScopeUsesTestOverride) {
    if (!testBindOverrideCompiled()) GTEST_SKIP() << "not a ZEESDR_TESTING build; would bind 0.0.0.0";
    SetEnvironmentVariableA("ZEESDR_TEST_NETWORK_BIND", "127.0.0.2");
    TcpListener l;
    auto st = l.start(Scope::Network, 0, limits(), echo, {});
    SetEnvironmentVariableA("ZEESDR_TEST_NETWORK_BIND", nullptr);
    ASSERT_TRUE(st.ok) << st.error;
    EXPECT_EQ(st.address, "127.0.0.2:" + std::to_string(st.boundPort));
    Client c("127.0.0.2", st.boundPort);
    EXPECT_TRUE(c.ok());
    EXPECT_EQ(effectiveBindAddress(Scope::Network), "0.0.0.0") << "without the variable the policy address is used";
}

TEST(NetListener, ExtraConnectionsClosed) {
    std::mutex m;
    std::vector<std::string> notices;
    TcpListener l;
    auto st = l.start(Scope::ThisComputer, 0, limits(2), echo, [&](const std::string& n) {
        std::lock_guard<std::mutex> lk(m);
        notices.push_back(n);
    });
    ASSERT_TRUE(st.ok) << st.error;
    Client a("127.0.0.1", st.boundPort), b("127.0.0.1", st.boundPort);
    ASSERT_TRUE(waitFor([&] { return l.count() == 2; }));
    Client c("127.0.0.1", st.boundPort);
    ASSERT_TRUE(c.ok()) << "the third connect is accepted, then closed";
    EXPECT_TRUE(c.closedWithin(1s));
    EXPECT_EQ(l.count(), 2);
    EXPECT_TRUE(waitFor([&] {
        std::lock_guard<std::mutex> lk(m);
        return !notices.empty();
    }));
    std::lock_guard<std::mutex> lk(m);
    ASSERT_EQ(notices.size(), 1u);
    EXPECT_EQ(notices[0], "A program tried to connect, but 2 are already connected.");
}

TEST(NetListener, IdleTimeoutCloses) {
    TcpListener l;
    auto lim = limits();
    lim.idleTimeout = 300ms;
    auto st = l.start(Scope::ThisComputer, 0, lim, echo, {});
    ASSERT_TRUE(st.ok);
    Client c("127.0.0.1", st.boundPort);
    ASSERT_TRUE(c.ok());
    const auto t0 = std::chrono::steady_clock::now();
    EXPECT_TRUE(c.closedWithin(1500ms));
    EXPECT_GE(std::chrono::steady_clock::now() - t0, 250ms);
}

TEST(NetListener, FirstByteTimeoutCloses) {
    TcpListener l;
    auto lim = limits();
    lim.firstByteTimeout = 300ms;
    auto st = l.start(Scope::ThisComputer, 0, lim, echo, {});
    ASSERT_TRUE(st.ok);
    Client quiet("127.0.0.1", st.boundPort);
    EXPECT_TRUE(quiet.closedWithin(1500ms));
    Client talker("127.0.0.1", st.boundPort);
    ASSERT_TRUE(talker.send("x"));
    std::string got;
    EXPECT_GT(talker.recvWait(got, 1s), 0);
    std::this_thread::sleep_for(500ms);
    EXPECT_TRUE(talker.send("y")) << "a client that sent in time stays connected";
    got.clear();
    EXPECT_GT(talker.recvWait(got, 1s), 0);
}

TEST(NetListener, PortInUseSentence) {
    TcpListener a, b;
    auto st = a.start(Scope::ThisComputer, 0, limits(), echo, {});
    ASSERT_TRUE(st.ok);
    auto st2 = b.start(Scope::ThisComputer, st.boundPort, limits(), echo, {});
    EXPECT_FALSE(st2.ok);
    EXPECT_EQ(st2.error, portInUseText(st.boundPort));
}

TEST(NetListener, StopWithBlockedHandlersReturnsFast) {
    TcpListener l;
    std::atomic<int> inRecv{0};
    auto st = l.start(Scope::ThisComputer, 0, limits(4), [&](Connection& c) {
        uint8_t b[16];
        inRecv++;
        c.recvSome(b, sizeof b, 60s);
    }, {});
    ASSERT_TRUE(st.ok);
    std::vector<std::unique_ptr<Client>> cs;
    for (int i = 0; i < 4; i++) cs.push_back(std::make_unique<Client>("127.0.0.1", st.boundPort));
    ASSERT_TRUE(waitFor([&] { return inRecv == 4; }));
    const auto t0 = std::chrono::steady_clock::now();
    l.stop();
    EXPECT_LT(std::chrono::steady_clock::now() - t0, 1s);
    for (auto& c : cs) EXPECT_TRUE(c->closedWithin(1s));
}

// Ruling B2: cancel() is visible through cancelled() and ends a blocked recvSome.
TEST(NetListener, CancelEndsRecvAndIsVisible) {
    TcpListener l;
    std::atomic<bool> sawCancelled{false};
    std::atomic<int> result{1};
    auto st = l.start(Scope::ThisComputer, 0, limits(), [&](Connection& c) {
        uint8_t b[16];
        result = c.recvSome(b, sizeof b, 60s);
        sawCancelled = c.cancelled();
    }, {});
    ASSERT_TRUE(st.ok);
    Client c("127.0.0.1", st.boundPort);
    ASSERT_TRUE(waitFor([&] { return l.count() == 1; }));
    l.cancelAll();
    ASSERT_TRUE(waitFor([&] { return l.count() == 0; }));
    EXPECT_LT(result.load(), 0);
    EXPECT_TRUE(sawCancelled.load());
    EXPECT_TRUE(l.running()) << "cancelAll keeps listening";
    Client again("127.0.0.1", st.boundPort);
    EXPECT_TRUE(again.ok());
}

// Ruling I1: connections the server closed do not keep the port in TIME_WAIT; the same port binds again at once.
TEST(NetListener, RebindRightAfterServerClosedClients) {
    TcpListener l;
    auto st = l.start(Scope::ThisComputer, 0, limits(), echo, {});
    ASSERT_TRUE(st.ok);
    {
        Client a("127.0.0.1", st.boundPort), b("127.0.0.1", st.boundPort);
        ASSERT_TRUE(a.send("x") && b.send("y"));
        std::string s1, s2;
        a.recvWait(s1, 1s);
        b.recvWait(s2, 1s);
        l.stop();  // the server ends both connections
        EXPECT_TRUE(a.closedWithin(1s));
    }
    const auto t0 = std::chrono::steady_clock::now();
    TcpListener again;
    TcpListener::Started st2;
    while (std::chrono::steady_clock::now() - t0 < 100ms && !(st2 = again.start(Scope::ThisComputer, st.boundPort, limits(), echo, {})).ok)
        std::this_thread::sleep_for(5ms);
    EXPECT_TRUE(st2.ok) << st2.error;
}

TEST(NetListener, ThousandConnectsBounded) {
    TcpListener l;
    auto st = l.start(Scope::ThisComputer, 0, limits(4), echo, {});
    ASSERT_TRUE(st.ok);
    DWORD before = 0, after = 0;
    {
        Client warm("127.0.0.1", st.boundPort);
    }
    waitFor([&] { return l.count() == 0; });
    GetProcessHandleCount(GetCurrentProcess(), &before);
    for (int i = 0; i < 1000; i++) {
        Client c("127.0.0.1", st.boundPort);
        ASSERT_TRUE(c.ok()) << i;
    }
    ASSERT_TRUE(waitFor([&] { return l.count() == 0; }, 5s));
    std::this_thread::sleep_for(400ms);  // the accept loop reaps finished threads
    GetProcessHandleCount(GetCurrentProcess(), &after);
    EXPECT_LE(static_cast<long>(after) - static_cast<long>(before), 20) << before << " -> " << after;
}
