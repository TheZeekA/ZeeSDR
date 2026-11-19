// SPDX-License-Identifier: GPL-3.0-or-later
#include "listener.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <mstcpip.h>
#include <algorithm>
#include <cstdlib>
#include <exception>

namespace zeesdr::net {

namespace {

using namespace std::chrono;

constexpr milliseconds kSlice{200};
constexpr milliseconds kSendBudget{3000};

void ensureWinsock() {
    static const bool ok = [] {
        WSADATA d;
        return WSAStartup(MAKEWORD(2, 2), &d) == 0;
    }();
    (void)ok;
}

SOCKET s(uintptr_t v) { return static_cast<SOCKET>(v); }

int64_t unixMs() { return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count(); }

void abortiveClose(SOCKET sock) {
    linger l{1, 0};
    setsockopt(sock, SOL_SOCKET, SO_LINGER, reinterpret_cast<const char*>(&l), sizeof l);
    closesocket(sock);
}

std::string peerOf(const sockaddr_in& a) {
    char ip[INET_ADDRSTRLEN] = {};
    inet_ntop(AF_INET, &a.sin_addr, ip, sizeof ip);
    return std::string(ip) + ":" + std::to_string(ntohs(a.sin_port));
}

}  // namespace

std::string effectiveBindAddress(Scope sc) {
#ifdef ZEESDR_TESTING
    if (sc == Scope::Network) {
        char buf[64] = {};
        const DWORD n = GetEnvironmentVariableA("ZEESDR_TEST_NETWORK_BIND", buf, sizeof buf);
        if (n > 0 && n < sizeof buf) return buf;
    }
#endif
    return bindAddress(sc);
}

bool testBindOverrideCompiled() {
#ifdef ZEESDR_TESTING
    return true;
#else
    return false;
#endif
}

// ---- Connection ----

Connection::Connection(uintptr_t sock, std::string peer, ListenerLimits limits)
    : sock_(sock), peer_(std::move(peer)), limits_(limits), sinceMs_(unixMs()), connectedAt_(steady_clock::now()),
      lastRecv_(connectedAt_) {}

Connection::~Connection() {
    if (s(sock_) == INVALID_SOCKET) return;
    if (cancelled_) abortiveClose(s(sock_));  // ended by the server: no TIME_WAIT on our side (ruling I1)
    else closesocket(s(sock_));
}

void Connection::cancel() {
    if (!cancelled_.exchange(true)) shutdown(s(sock_), SD_BOTH);
}

bool Connection::cancelled() const { return cancelled_; }

ConnectionInfo Connection::info() const { return ConnectionInfo{peer_, sinceMs_, in_.load(), out_.load()}; }

int Connection::recvSome(uint8_t* buf, size_t n, milliseconds timeout) {
    const auto deadline = steady_clock::now() + timeout;
    for (;;) {
        if (cancelled_) return -1;
        const auto now = steady_clock::now();
        auto wait = deadline > now ? duration_cast<milliseconds>(deadline - now) : milliseconds(0);
        if (limits_.firstByteTimeout.count() > 0 && !gotBytes_) {
            const auto end = connectedAt_ + limits_.firstByteTimeout;
            if (now >= end) {
                cancel();
                return -1;
            }
            wait = std::min(wait, duration_cast<milliseconds>(end - now) + milliseconds(1));
        }
        if (limits_.idleTimeout.count() > 0) {
            const auto end = lastRecv_ + limits_.idleTimeout;
            if (now >= end) {
                cancel();
                return -1;
            }
            wait = std::min(wait, duration_cast<milliseconds>(end - now) + milliseconds(1));
        }
        WSAPOLLFD p{s(sock_), POLLRDNORM, 0};
        const int r = WSAPoll(&p, 1, static_cast<INT>(std::min(wait, kSlice).count()));
        if (r < 0) return -1;
        if (r == 0) {
            if (steady_clock::now() >= deadline) return 0;  // an expired idle or first-byte limit is caught on the next call
            continue;
        }
        const int got = recv(s(sock_), reinterpret_cast<char*>(buf), static_cast<int>(std::min<size_t>(n, 1 << 20)), 0);
        if (got <= 0) return -1;
        gotBytes_ = true;
        lastRecv_ = steady_clock::now();
        in_ += static_cast<uint64_t>(got);
        return got;
    }
}

bool Connection::sendAll(const uint8_t* buf, size_t n) {
    const auto deadline = steady_clock::now() + kSendBudget;
    while (n > 0) {
        if (cancelled_) return false;
        const auto now = steady_clock::now();
        if (now >= deadline) return false;
        WSAPOLLFD p{s(sock_), POLLWRNORM, 0};
        const int r = WSAPoll(&p, 1, static_cast<INT>(std::min(duration_cast<milliseconds>(deadline - now), kSlice).count()));
        if (r < 0) return false;
        if (r == 0) continue;
        if (p.revents & (POLLERR | POLLHUP | POLLNVAL)) return false;
        const int sent = send(s(sock_), reinterpret_cast<const char*>(buf), static_cast<int>(std::min<size_t>(n, 1 << 20)), 0);
        if (sent <= 0) return false;
        buf += sent;
        n -= static_cast<size_t>(sent);
        out_ += static_cast<uint64_t>(sent);
    }
    return true;
}

// ---- TcpListener ----

TcpListener::Started TcpListener::start(Scope scope, int port, ListenerLimits limits, Handler handler,
                                        std::function<void(const std::string&)> onNotice) {
    Started st;
    if (running_) {
        st.error = "The listener is already running.";
        return st;
    }
    ensureWinsock();
    if (port < 0 || port > 65535) {
        st.error = bindFailedText(port, WSAEINVAL);
        return st;
    }
    SOCKET ls = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (ls == INVALID_SOCKET) {
        st.error = bindFailedText(port, WSAGetLastError());
        return st;
    }
    const BOOL yes = TRUE;
    setsockopt(ls, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&yes), sizeof yes);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(static_cast<u_short>(port));
    const std::string addr = effectiveBindAddress(scope);
    if (inet_pton(AF_INET, addr.c_str(), &a.sin_addr) != 1) {
        closesocket(ls);
        st.error = bindFailedText(port, WSAEINVAL);
        return st;
    }
    if (bind(ls, reinterpret_cast<sockaddr*>(&a), sizeof a) != 0 || listen(ls, SOMAXCONN) != 0) {
        const int e = WSAGetLastError();
        closesocket(ls);
        st.error = (e == WSAEADDRINUSE || e == WSAEACCES) ? portInUseText(port) : bindFailedText(port, e);
        return st;
    }
    sockaddr_in bound{};
    int len = sizeof bound;
    getsockname(ls, reinterpret_cast<sockaddr*>(&bound), &len);
    st.boundPort = ntohs(bound.sin_port);
    st.address = addr + ":" + std::to_string(st.boundPort);
    st.ok = true;

    // Non-blocking, so a connection that vanishes between the poll and accept() cannot block the loop (security review)
    u_long nonBlocking = 1;
    ioctlsocket(ls, FIONBIO, &nonBlocking);
    listenSock_ = static_cast<uintptr_t>(ls);
    limits_ = limits;
    if (limits_.maxConnections < 1) limits_.maxConnections = 1;
    handler_ = std::move(handler);
    onNotice_ = std::move(onNotice);
    stop_ = false;
    running_ = true;
    acceptThread_ = std::thread([this] { acceptLoop(); });
    return st;
}

void TcpListener::reapLocked() {
    for (auto it = slots_.begin(); it != slots_.end();) {
        if (it->done) {
            if (it->thread.joinable()) it->thread.join();
            it = slots_.erase(it);
        }
        else ++it;
    }
}

void TcpListener::acceptLoop() {
    while (!stop_) {
        WSAPOLLFD p{s(listenSock_), POLLRDNORM, 0};
        const int r = WSAPoll(&p, 1, static_cast<INT>(kSlice.count()));
        {
            std::lock_guard<std::mutex> lk(mtx_);
            reapLocked();
        }
        if (r < 0) {
            std::this_thread::sleep_for(kSlice);  // a poll error must not spin (security review)
            continue;
        }
        if (r == 0 || stop_) continue;
        sockaddr_in peer{};
        int len = sizeof peer;
        SOCKET c = accept(s(listenSock_), reinterpret_cast<sockaddr*>(&peer), &len);
        if (c == INVALID_SOCKET) {
            std::this_thread::sleep_for(kSlice);
            continue;
        }
        u_long blocking = 0;  // accepted sockets inherit non-blocking mode; recvSome/sendAll poll first anyway
        ioctlsocket(c, FIONBIO, &blocking);
        bool full;
        {
            std::lock_guard<std::mutex> lk(mtx_);
            full = static_cast<int>(slots_.size()) >= limits_.maxConnections;
        }
        if (full) {
            if (onNotice_) {
                try {
                    onNotice_(fullText(limits_.maxConnections));
                }
                catch (...) {
                }
            }
            shutdown(c, SD_BOTH);
            abortiveClose(c);
            continue;
        }
        const DWORD sndTimeout = 3000;
        setsockopt(c, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&sndTimeout), sizeof sndTimeout);
        const BOOL yes = TRUE;
        setsockopt(c, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&yes), sizeof yes);
        if (limits_.keepAlive) setsockopt(c, SOL_SOCKET, SO_KEEPALIVE, reinterpret_cast<const char*>(&yes), sizeof yes);
        std::lock_guard<std::mutex> lk(mtx_);
        Slot& slot = slots_.emplace_back();
        slot.conn = std::make_shared<Connection>(static_cast<uintptr_t>(c), peerOf(peer), limits_);
        Slot* sp = &slot;
        try {
            slot.thread = std::thread([this, sp] {
                try {
                    handler_(*sp->conn);
                }
                catch (...) {
                }
                sp->done = true;
            });
        }
        catch (...) {
            // No thread (out of resources): drop the slot; the connection closes abortively (security review)
            sp->conn->cancel();
            slots_.pop_back();
        }
    }
}

void TcpListener::stop() {
    if (!running_) return;
    stop_ = true;
    if (acceptThread_.joinable()) acceptThread_.join();
    closesocket(s(listenSock_));
    listenSock_ = ~uintptr_t(0);
    std::list<Slot> slots;
    {
        std::lock_guard<std::mutex> lk(mtx_);
        for (auto& sl : slots_) sl.conn->cancel();
        slots.splice(slots.end(), slots_);
    }
    for (auto& sl : slots)
        if (sl.thread.joinable()) sl.thread.join();
    slots.clear();  // closes the sockets (abortively: they were cancelled)
    running_ = false;
}

void TcpListener::cancelAll() {
    std::lock_guard<std::mutex> lk(mtx_);
    for (auto& sl : slots_) sl.conn->cancel();
}

std::vector<ConnectionInfo> TcpListener::connections() const {
    std::lock_guard<std::mutex> lk(mtx_);
    std::vector<ConnectionInfo> out;
    for (const auto& sl : slots_)
        if (!sl.done) out.push_back(sl.conn->info());
    return out;
}

int TcpListener::count() const {
    std::lock_guard<std::mutex> lk(mtx_);
    int n = 0;
    for (const auto& sl : slots_) n += sl.done ? 0 : 1;
    return n;
}

}  // namespace zeesdr::net
