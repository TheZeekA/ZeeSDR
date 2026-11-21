// SPDX-License-Identifier: GPL-3.0-or-later
// ZeeSDR addition (not upstream): one TCP connection to an rtl_tcp server where every wait is bounded and every
// failure maps to a plain-language sentence. Free of SDR++ GUI code and of Winsock types in the header, so the
// module and the tests (engine/tests/test_rtl_tcp.cpp) include it alike. Windows only.
//
// Threading (R11):
//  - connect, recvExact, recvSome and close belong to the owner (the module's start path and its reader thread,
//    one at a time). sendAll may run on another thread at the same time as a read.
//  - cancel() is safe from any thread at any time while the object lives. It wakes every wait (name lookup,
//    connect, read, send) and shuts the socket down, but never closes it, so a thread still inside a call can never
//    find its socket handle closed or reused underneath it.
//  - close() is for the owner only, after the thread that reads has joined. The destructor calls it.
//  - Cancellation is sticky: after cancel(), every call fails at once until close().
#pragma once
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>

namespace zeesdr {

enum class TcpError { None, BadName, NameTimeout, Refused, ConnectTimeout, Unreachable, Closed, Stalled, Io };

// Plain-language copy for a failed connect (Task 3 shows it as the Start error). {host} is the host as typed;
// where a port follows an IPv6 host it is bracketed ("[::1]:1234").
std::string tcpErrorText(TcpError error, std::string_view host, int port);
// The server accepted but sent no greeting within its budget.
std::string greetingTimeoutText(std::string_view host, int port);
// The server's first 12 bytes were not an rtl_tcp greeting.
std::string notRtlTcpText(std::string_view host, int port);
// A command send failed after the greeting (Task 3, R34).
std::string setupFailedText(std::string_view host, int port);

// How long one address may take to connect: an even share of what is left (remaining / addrsLeft), but at least
// kMinConnectSliceMs and never more than remaining. Keeps a blackholed first address (often IPv6) from eating the
// whole budget before the next one is tried. Pure, so the tests can check it.
constexpr int64_t kMinConnectSliceMs = 1500;
inline int64_t connectSliceMs(int64_t remainingMs, int addrsLeft) {
    if (remainingMs <= 0) return 0;
    if (addrsLeft < 1) addrsLeft = 1;
    int64_t slice = remainingMs / addrsLeft;
    if (slice < kMinConnectSliceMs) slice = kMinConnectSliceMs;
    return slice < remainingMs ? slice : remainingMs;
}

class BoundedTcp {
public:
    BoundedTcp();
    ~BoundedTcp();
    BoundedTcp(const BoundedTcp&) = delete;
    BoundedTcp& operator=(const BoundedTcp&) = delete;

    // Resolves `host` (at most resolveBudget) and connects to at most 4 of its addresses, all within connectBudget.
    // A host that fails parseRtlTcpEndpoint's host rules is BadName; a port outside 1..65535, an open connection
    // or a Winsock failure is Io; cancel() makes it return Closed. Never throws.
    TcpError connect(const std::string& host, int port, std::chrono::milliseconds resolveBudget,
                     std::chrono::milliseconds connectBudget);

    // Reads exactly n bytes within `budget`: None, Stalled (the budget ran out), Closed (the peer closed or
    // cancel()) or Io (a socket error). n == 0 is None.
    TcpError recvExact(uint8_t* buf, size_t n, std::chrono::milliseconds budget);

    // Reads what is available, waiting at most `timeout`: > 0 bytes, 0 when the timeout ran out, < 0 when the peer
    // closed, on a socket error or after cancel(). Reads at most min(n, INT_MAX) bytes; n == 0 returns 0 at once.
    int recvSome(uint8_t* buf, size_t n, std::chrono::milliseconds timeout);

    // Sends every byte, bounded by 3 s in total (SO_SNDTIMEO and an explicit deadline). False on timeout, error,
    // cancel() or when not connected.
    bool sendAll(const uint8_t* buf, size_t n);

    void cancel();
    void close();
    bool isOpen() const;

private:
    enum class Wait { Ready, Timeout, Cancelled, Failed };
    Wait waitSocket(int64_t timeoutMs);
    bool cancelled() const;
    void closeSocketLocked();

    uintptr_t sock_;      // SOCKET; INVALID_SOCKET when closed
    void* sockEvent_;     // WSAEVENT for WSAEventSelect (FD_CONNECT, then FD_READ | FD_CLOSE)
    void* cancelEvent_;   // manual-reset event set by cancel()
    mutable std::mutex sockMutex_;  // guards sock_ between cancel() (shutdown) and the owner (publish / close)
    std::mutex sendMutex_;          // held by sendAll; close() takes it so a send never sees its socket closed
};

}  // namespace zeesdr
