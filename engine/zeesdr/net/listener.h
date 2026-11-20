// SPDX-License-Identifier: GPL-3.0-or-later
// zeesdr_net: a bounded TCP listener for ZeeSDR's network tools (Phase 3b). Upstream's utils/networking.h is not used.
//
// - The accept loop polls every 200 ms, so stop() is prompt.
// - Each accepted connection gets its own thread running the handler; at most maxConnections run at once. A further
//   client is accepted and closed at once, and onNotice gets fullText(max).
// - Accepted sockets get SO_SNDTIMEO 3 s, TCP_NODELAY and, when asked, SO_KEEPALIVE. The listen socket gets
//   SO_EXCLUSIVEADDRUSE, so a second program cannot share the port silently.
// - Cancelling a connection shuts it down (never closesocket under a running read); its thread closes the socket when
//   the handler returns. Connections the server ends are closed abortively (SO_LINGER {1, 0}; ruling I1), so the port
//   can be bound again at once.
// - Scope::Network binds bindAddress(Scope::Network) ("0.0.0.0"). Only in a ZEESDR_TESTING build, the environment
//   variable ZEESDR_TEST_NETWORK_BIND (e.g. 127.0.0.2) replaces that address, so tests never bind a non-loopback address
//   or cause a firewall prompt (ruling B4).
#pragma once
#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <list>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "policy.h"

namespace zeesdr::net {

struct ListenerLimits {
    int maxConnections = 4;                                // extra accepts are closed at once
    std::chrono::milliseconds idleTimeout{0};              // nothing received for this long -> closed (0 = none)
    std::chrono::milliseconds firstByteTimeout{0};         // nothing received this long after connecting -> closed
    bool keepAlive = false;
};

struct ConnectionInfo {
    std::string peer;  // "127.0.0.1:54321"
    int64_t sinceMs;   // Unix time of the connect, ms
    uint64_t bytesIn, bytesOut;
};

class Connection {
public:
    const std::string& peer() const { return peer_; }
    // > 0 bytes read, 0 the timeout passed, < 0 the peer closed, the connection was cancelled, the idle or first-byte
    // timeout ended it, or an error. Waits in slices of at most 200 ms, so a cancel is noticed promptly.
    int recvSome(uint8_t* buf, size_t n, std::chrono::milliseconds timeout);
    // Sends everything within a 3 s budget; false = gave up (cancelled, closed, or stalled).
    bool sendAll(const uint8_t* buf, size_t n);
    void cancel();           // any thread; idempotent
    bool cancelled() const;  // ruling B2

    // Internal (TcpListener)
    Connection(uintptr_t sock, std::string peer, ListenerLimits limits);
    ~Connection();
    ConnectionInfo info() const;

private:
    uintptr_t sock_;
    std::string peer_;
    ListenerLimits limits_;
    std::atomic<bool> cancelled_{false};
    int64_t sinceMs_;
    std::chrono::steady_clock::time_point connectedAt_, lastRecv_;
    bool gotBytes_ = false;
    std::atomic<uint64_t> in_{0}, out_{0};
};

class TcpListener {
public:
    using Handler = std::function<void(Connection&)>;  // runs on the connection's own thread; returning closes it
    struct Started {
        bool ok = false;
        int boundPort = 0;
        std::string error;    // portInUseText / bindFailedText
        std::string address;  // "127.0.0.1:4532"
    };
    TcpListener() = default;
    TcpListener(const TcpListener&) = delete;
    TcpListener& operator=(const TcpListener&) = delete;
    ~TcpListener() { stop(); }

    // port 0 picks a free port (tests). Not while started (stop first).
    Started start(Scope scope, int port, ListenerLimits limits, Handler handler,
                  std::function<void(const std::string& notice)> onNotice);
    // Closes the socket, cancels every connection and joins the accept and connection threads. Idempotent; never call it
    // from a handler thread.
    void stop();
    // Cancels every connection (the handlers end on their own); the listener keeps accepting. Any thread.
    void cancelAll();
    std::vector<ConnectionInfo> connections() const;
    int count() const;
    bool running() const { return running_; }

private:
    struct Slot {
        std::shared_ptr<Connection> conn;
        std::thread thread;
        std::atomic<bool> done{false};
    };
    void acceptLoop();
    void reapLocked();

    uintptr_t listenSock_ = ~uintptr_t(0);
    std::atomic<bool> running_{false}, stop_{false};
    std::thread acceptThread_;
    ListenerLimits limits_;
    Handler handler_;
    std::function<void(const std::string&)> onNotice_;
    mutable std::mutex mtx_;  // guards slots_
    std::list<Slot> slots_;
};

// The address TcpListener binds for a scope (bindAddress, or the ZEESDR_TESTING override for Scope::Network).
std::string effectiveBindAddress(Scope s);
// True in a ZEESDR_TESTING build (tests that need the Network scope skip otherwise).
bool testBindOverrideCompiled();

}  // namespace zeesdr::net
