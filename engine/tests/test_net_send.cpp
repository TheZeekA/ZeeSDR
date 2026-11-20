// SPDX-License-Identifier: GPL-3.0-or-later
// zeesdr_net data path (Phase 3c, rulings I6/I7): ByteRing (engine/zeesdr/net/byte_ring.h), the bounded byte ring a DSP
// thread pushes into without blocking, allocating or making a system call; and UdpSender (udp_sender.h), the
// non-blocking datagram sender. Every socket is on the loopback interface; nothing binds a non-loopback address.
#include <gtest/gtest.h>
#include "support/free_port.h"
#include <zeesdr/net/byte_ring.h>
#include <zeesdr/net/udp_sender.h>
#include <atomic>
#include <chrono>
#include <cstring>
#include <numeric>
#include <thread>
#include <vector>

using namespace zeesdr::net;
using namespace std::chrono_literals;

namespace {

std::vector<uint8_t> seq(size_t n, uint8_t start = 0) {
    std::vector<uint8_t> v(n);
    std::iota(v.begin(), v.end(), start);
    return v;
}

// A UDP socket bound to 127.0.0.1:<free port> with a receive timeout.
struct UdpReceiver {
    SOCKET s = INVALID_SOCKET;
    int port = 0;
    UdpReceiver() {
        zeesdr::test::freePort();  // starts Winsock
        s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        bind(s, reinterpret_cast<sockaddr*>(&a), sizeof a);
        int len = sizeof a;
        getsockname(s, reinterpret_cast<sockaddr*>(&a), &len);
        port = ntohs(a.sin_port);
        DWORD tmo = 1000;
        setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&tmo), sizeof tmo);
    }
    ~UdpReceiver() { closesocket(s); }
    // One datagram, or empty after the timeout. `from` gets the sender's address.
    std::vector<uint8_t> recv(sockaddr_in* from = nullptr) {
        std::vector<uint8_t> b(65536);
        sockaddr_in f{};
        int fl = sizeof f;
        const int n = recvfrom(s, reinterpret_cast<char*>(b.data()), static_cast<int>(b.size()), 0, reinterpret_cast<sockaddr*>(&f), &fl);
        if (from) *from = f;
        b.resize(n > 0 ? static_cast<size_t>(n) : 0);
        return b;
    }
};

}  // namespace

TEST(ByteRing, PopsWhatWasPushedInOrder) {
    ByteRing r(64);
    const auto a = seq(10), b = seq(20, 10);
    r.push(a.data(), a.size());
    r.push(b.data(), b.size());
    EXPECT_EQ(r.size(), 30u);
    std::vector<uint8_t> out(64);
    ASSERT_EQ(r.pop(out.data(), out.size()), 30u);
    out.resize(30);
    EXPECT_EQ(out, seq(30));
    EXPECT_EQ(r.size(), 0u);
    EXPECT_EQ(r.droppedBytes(), 0u);
}

TEST(ByteRing, WrapsAround) {
    ByteRing r(16);
    std::vector<uint8_t> out(16);
    for (int round = 0; round < 10; round++) {
        const auto a = seq(11, static_cast<uint8_t>(round * 11));
        r.push(a.data(), a.size());
        ASSERT_EQ(r.pop(out.data(), 16), 11u);
        EXPECT_TRUE(std::equal(a.begin(), a.end(), out.begin())) << round;
    }
}

TEST(ByteRing, FullDropsTheOldestAndCountsThem) {
    ByteRing r(16);
    const auto a = seq(12), b = seq(8, 12);
    r.push(a.data(), a.size());
    r.push(b.data(), b.size());  // 20 > 16: the oldest 4 go
    EXPECT_EQ(r.droppedBytes(), 4u);
    std::vector<uint8_t> out(16);
    ASSERT_EQ(r.pop(out.data(), 16), 16u);
    EXPECT_EQ(out, seq(16, 4));
}

TEST(ByteRing, AnOversizedPushKeepsItsNewestBytes) {
    ByteRing r(8);
    const auto a = seq(3);
    r.push(a.data(), a.size());
    const auto big = seq(20, 100);
    r.push(big.data(), big.size());
    EXPECT_EQ(r.droppedBytes(), 3u + 12u);
    std::vector<uint8_t> out(8);
    ASSERT_EQ(r.pop(out.data(), 8), 8u);
    EXPECT_EQ(out, seq(8, 112));
}

// Frames (e.g. 4-byte stereo int16) are never split: drops and pops are whole units, so a TCP byte stream stays aligned.
TEST(ByteRing, DropsAndPopsWholeUnits) {
    ByteRing r(10, 4);  // capacity rounds down to 8
    EXPECT_EQ(r.capacity(), 8u);
    const auto a = seq(8), b = seq(4, 8);
    r.push(a.data(), a.size());
    r.push(b.data(), b.size());
    EXPECT_EQ(r.droppedBytes(), 4u);
    std::vector<uint8_t> out(8);
    EXPECT_EQ(r.pop(out.data(), 7), 4u);  // 7 rounds down to one unit
    EXPECT_EQ(out[0], 4);
    EXPECT_EQ(r.pop(out.data(), 8), 4u);
    EXPECT_EQ(out[0], 8);
}

TEST(ByteRing, ClearEmptiesButKeepsTheCount) {
    ByteRing r(8);
    const auto a = seq(12);
    r.push(a.data(), a.size());
    r.clear();
    EXPECT_EQ(r.size(), 0u);
    EXPECT_EQ(r.droppedBytes(), 4u);
    r.resetCounters();
    EXPECT_EQ(r.droppedBytes(), 0u);
}

// One producer and one consumer at full speed: every byte that is not counted as dropped arrives, in order.
TEST(ByteRing, ConcurrentProducerAndConsumerKeepOrder) {
    ByteRing r(4096, 4);
    std::atomic<bool> done{false};
    uint64_t received = 0;
    bool inOrder = true;
    std::thread consumer([&] {
        std::vector<uint8_t> out(1024);
        uint32_t last = 0;
        bool first = true;
        for (;;) {
            const bool finished = done.load();
            const size_t n = r.pop(out.data(), out.size());
            for (size_t i = 0; i + 4 <= n; i += 4) {
                uint32_t v;
                std::memcpy(&v, &out[i], 4);
                if (!first && v <= last) inOrder = false;
                last = v;
                first = false;
            }
            received += n;
            if (n == 0 && finished) break;
        }
    });
    uint32_t counter = 0;
    std::vector<uint32_t> chunk(100);
    const auto end = std::chrono::steady_clock::now() + 300ms;
    uint64_t pushed = 0;
    while (std::chrono::steady_clock::now() < end) {
        for (auto& v : chunk) v = ++counter;
        r.push(reinterpret_cast<const uint8_t*>(chunk.data()), chunk.size() * 4);
        pushed += chunk.size() * 4;
    }
    done = true;
    consumer.join();
    EXPECT_TRUE(inOrder);
    EXPECT_EQ(received + r.droppedBytes(), pushed);
    EXPECT_GT(received, 0u);
}

TEST(UdpSender, SendsDatagramsToLoopbackFromALoopbackAddress) {
    UdpReceiver rx;
    UdpSender tx;
    ASSERT_EQ(tx.open("127.0.0.1", rx.port, false), "");
    EXPECT_TRUE(tx.isOpen());
    EXPECT_EQ(tx.destination(), "127.0.0.1:" + std::to_string(rx.port));
    const auto a = seq(1024);
    ASSERT_TRUE(tx.send(a.data(), a.size()));
    sockaddr_in from{};
    EXPECT_EQ(rx.recv(&from), a);
    EXPECT_EQ(ntohl(from.sin_addr.s_addr), INADDR_LOOPBACK) << "ruling I6: bound to 127.0.0.1, not the wildcard";
}

TEST(UdpSender, LocalhostResolvesToLoopback) {
    UdpReceiver rx;
    UdpSender tx;
    ASSERT_EQ(tx.open("localhost", rx.port, false), "");
    const auto a = seq(16);
    ASSERT_TRUE(tx.send(a.data(), a.size()));
    EXPECT_EQ(rx.recv(), a);
}

TEST(UdpSender, RefusesOtherComputersWithoutAllowLan) {
    UdpSender tx;
    EXPECT_EQ(tx.open("192.168.1.20", 7355, false), destinationProblem("192.168.1.20", false));
    EXPECT_FALSE(tx.isOpen());
    EXPECT_FALSE(tx.open("example.invalid", 7355, false).empty()) << "a name that is not localhost is refused before any lookup";
    EXPECT_FALSE(tx.isOpen());
}

TEST(UdpSender, RefusesBroadcastAndMulticastEvenWithAllowLan) {
    UdpSender tx;
    EXPECT_EQ(tx.open("255.255.255.255", 7355, true), destinationProblem("255.255.255.255", true));
    EXPECT_EQ(tx.open("239.1.2.3", 7355, true), destinationProblem("239.1.2.3", true));
    EXPECT_FALSE(tx.isOpen());
}

TEST(UdpSender, RefusesBadPortAndEmptyHost) {
    UdpSender tx;
    EXPECT_FALSE(tx.open("127.0.0.1", 0, false).empty());
    EXPECT_FALSE(tx.open("127.0.0.1", 70000, false).empty());
    EXPECT_FALSE(tx.open("", 7355, false).empty());
    EXPECT_FALSE(tx.isOpen());
}

// SIO_UDP_CONNRESET is off: an ICMP "port unreachable" from a closed port does not make later sends fail.
TEST(UdpSender, AClosedPortDoesNotBreakLaterSends) {
    int port = 0;
    {
        UdpReceiver gone;
        port = gone.port;
    }
    UdpSender tx;
    ASSERT_EQ(tx.open("127.0.0.1", port, false), "");
    const auto a = seq(32);
    for (int i = 0; i < 20; i++) {
        EXPECT_TRUE(tx.send(a.data(), a.size())) << i;
        std::this_thread::sleep_for(5ms);
    }
}

TEST(UdpSender, CloseIsIdempotentAndSendAfterCloseFails) {
    UdpReceiver rx;
    UdpSender tx;
    ASSERT_EQ(tx.open("127.0.0.1", rx.port, false), "");
    tx.close();
    tx.close();
    const auto a = seq(8);
    EXPECT_FALSE(tx.send(a.data(), a.size()));
    EXPECT_FALSE(tx.isOpen());
}
