// SPDX-License-Identifier: GPL-3.0-or-later
// ZeeSDR addition (not upstream): see bounded_tcp.h.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include "bounded_tcp.h"
#include "endpoint.h"

#include <utils/flog.h>

#include <algorithm>
#include <climits>
#include <memory>

namespace zeesdr {

namespace {

using Clock = std::chrono::steady_clock;

constexpr int kMaxAddresses = 4;
constexpr DWORD kLookupCancelWaitMs = 2000;  // after GetAddrInfoExCancel, how long to wait for the completion (R11)
constexpr int64_t kSendBudgetMs = 3000;
constexpr DWORD kSendPollMs = 10;

// WSAStartup once per process (never cleaned up: other code in the process may still use Winsock at exit).
bool winsockReady() {
    static const bool ok = [] {
        WSADATA wsa{};
        return WSAStartup(MAKEWORD(2, 2), &wsa) == 0;
    }();
    return ok;
}

int64_t remainingMs(Clock::time_point deadline) {
    auto r = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
    return r < 0 ? 0 : static_cast<int64_t>(r);
}

DWORD toWaitMs(int64_t ms) {
    if (ms <= 0) return 0;
    return static_cast<DWORD>(std::min<int64_t>(ms, 0x7FFFFFFE));  // never INFINITE
}

Clock::time_point deadlineAfter(std::chrono::milliseconds budget) {
    auto b = std::max(budget, std::chrono::milliseconds(0));
    b = std::min<std::chrono::milliseconds>(b, std::chrono::hours(24));  // no overflow on absurd budgets
    return Clock::now() + b;
}

std::string hostPort(std::string_view host, int port) {
    std::string h(host);
    if (h.find(':') != std::string::npos) h = "[" + h + "]";  // IPv6
    return h + ":" + std::to_string(port);
}

// The name lookup's state lives on the heap, apart from the BoundedTcp, because the system writes into it until the
// lookup completes. After a cancel it is freed only once the completion event has fired; if that never happens
// within kLookupCancelWaitMs, it is leaked on purpose (a few hundred bytes) rather than freed under the system.
struct LookupState {
    OVERLAPPED ov{};
    ADDRINFOEXW* result = nullptr;
    HANDLE cancelHandle = nullptr;
    ADDRINFOEXW hints{};
    std::wstring host;
    std::wstring port;

    ~LookupState() {
        if (result != nullptr) FreeAddrInfoExW(result);
        if (ov.hEvent != nullptr) CloseHandle(ov.hEvent);
    }
};

struct Address {
    sockaddr_storage addr{};
    int len = 0;
    int family = 0;
};

TcpError mapLookupError(INT rc) {
    switch (rc) {
    case WSANOTINITIALISED:
    case WSA_NOT_ENOUGH_MEMORY:
    case WSAENOBUFS: return TcpError::Io;
    default: return TcpError::BadName;  // WSAHOST_NOT_FOUND, WSANO_DATA, WSATRY_AGAIN, WSANO_RECOVERY, ...
    }
}

TcpError mapConnectError(int e) {
    switch (e) {
    case WSAECONNREFUSED: return TcpError::Refused;
    case WSAENETUNREACH:
    case WSAEHOSTUNREACH:
    case WSAENETDOWN:
    case WSAEHOSTDOWN: return TcpError::Unreachable;
    case WSAETIMEDOUT: return TcpError::ConnectTimeout;
    default: return TcpError::Io;
    }
}

// When several addresses fail differently, report the most telling failure: a host that answered (Refused) says
// more than one that could not be reached, which says more than silence.
int failureRank(TcpError e) {
    switch (e) {
    case TcpError::Refused: return 4;
    case TcpError::Unreachable: return 3;
    case TcpError::ConnectTimeout: return 2;
    default: return 1;
    }
}

}  // namespace

// ----------------------------------------------------------------------------------------------------------------
// Copy

std::string tcpErrorText(TcpError error, std::string_view host, int port) {
    const std::string h(host);
    const std::string p = std::to_string(port);
    const char* lq = "\xE2\x80\x9C";  // left double quotation mark
    const char* rq = "\xE2\x80\x9D";  // right double quotation mark
    switch (error) {
    case TcpError::None: return {};
    case TcpError::BadName:
        return std::string("Couldn't find the computer ") + lq + h + rq +
               ". Check the name, or use its IP address (for example 192.168.1.20).";
    case TcpError::NameTimeout:
        return std::string("Looking up ") + lq + h + rq +
               " took too long. Check your network connection, or use the IP address instead.";
    case TcpError::Refused:
        return h + " answered, but nothing is listening on port " + p +
               ". Is rtl_tcp running there? Start it with: rtl_tcp -a 0.0.0.0";
    case TcpError::ConnectTimeout:
    case TcpError::Unreachable:
        return "No answer from " + hostPort(host, port) +
               " within 5 seconds. Check that the computer is on and on your network, and that its firewall allows "
               "port " + p + ".";
    case TcpError::Closed: return hostPort(host, port) + " closed the connection.";
    case TcpError::Stalled: return hostPort(host, port) + " stopped sending data.";
    case TcpError::Io:
    default:
        return "Couldn't connect to " + hostPort(host, port) +
               " because of a network error. Check your network connection and try again.";
    }
}

std::string greetingTimeoutText(std::string_view host, int port) {
    return hostPort(host, port) +
           " accepted the connection but sent nothing. Is rtl_tcp running there, and is another program already "
           "connected to it?";
}

std::string notRtlTcpText(std::string_view host, int port) {
    return hostPort(host, port) +
           " isn't an rtl_tcp server (it didn't introduce itself as one). Check the port number.";
}

std::string setupFailedText(std::string_view host, int port) {
    return hostPort(host, port) + " stopped answering while ZeeSDR was setting it up. Try Start again.";
}

// ----------------------------------------------------------------------------------------------------------------
// BoundedTcp

BoundedTcp::BoundedTcp() : sock_(INVALID_SOCKET), sockEvent_(nullptr), cancelEvent_(nullptr) {
    winsockReady();
    WSAEVENT se = WSACreateEvent();
    sockEvent_ = se == WSA_INVALID_EVENT ? nullptr : se;
    cancelEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
}

BoundedTcp::~BoundedTcp() {
    close();
    if (sockEvent_ != nullptr) WSACloseEvent(static_cast<WSAEVENT>(sockEvent_));
    if (cancelEvent_ != nullptr) CloseHandle(static_cast<HANDLE>(cancelEvent_));
}

bool BoundedTcp::cancelled() const {
    return cancelEvent_ == nullptr || WaitForSingleObject(static_cast<HANDLE>(cancelEvent_), 0) == WAIT_OBJECT_0;
}

bool BoundedTcp::isOpen() const {
    std::lock_guard<std::mutex> lock(sockMutex_);
    return sock_ != INVALID_SOCKET;
}

void BoundedTcp::cancel() {
    if (cancelEvent_ != nullptr) SetEvent(static_cast<HANDLE>(cancelEvent_));
    std::lock_guard<std::mutex> lock(sockMutex_);
    if (sock_ != INVALID_SOCKET) ::shutdown(static_cast<SOCKET>(sock_), SD_BOTH);  // never closesocket here (R11)
}

void BoundedTcp::closeSocketLocked() {
    if (sock_ != INVALID_SOCKET) {
        ::closesocket(static_cast<SOCKET>(sock_));
        sock_ = INVALID_SOCKET;
    }
    if (sockEvent_ != nullptr) WSAResetEvent(static_cast<WSAEVENT>(sockEvent_));
}

void BoundedTcp::close() {
    std::lock_guard<std::mutex> sendLock(sendMutex_);
    std::lock_guard<std::mutex> lock(sockMutex_);
    closeSocketLocked();
    if (cancelEvent_ != nullptr) ResetEvent(static_cast<HANDLE>(cancelEvent_));  // the object can connect again
}

BoundedTcp::Wait BoundedTcp::waitSocket(int64_t timeoutMs) {
    WSAEVENT events[2] = {static_cast<WSAEVENT>(sockEvent_), static_cast<WSAEVENT>(cancelEvent_)};
    DWORD w = WSAWaitForMultipleEvents(2, events, FALSE, toWaitMs(timeoutMs), FALSE);
    if (w == WSA_WAIT_EVENT_0) {
        WSANETWORKEVENTS ne{};
        // Resets the event; the caller retries its recv/connect check, which sees the real state.
        WSAEnumNetworkEvents(static_cast<SOCKET>(sock_), static_cast<WSAEVENT>(sockEvent_), &ne);
        return Wait::Ready;
    }
    if (w == WSA_WAIT_EVENT_0 + 1) return Wait::Cancelled;
    if (w == WSA_WAIT_TIMEOUT) return Wait::Timeout;
    return Wait::Failed;
}

TcpError BoundedTcp::connect(const std::string& host, int port, std::chrono::milliseconds resolveBudget,
                             std::chrono::milliseconds connectBudget) {
    // The host must already be a bare, valid host (what parseRtlTcpEndpoint returns); nothing else reaches the
    // resolver.
    const RtlTcpEndpoint ep = parseRtlTcpEndpoint(host);
    if (!ep.ok || ep.port.has_value() || ep.host != host) return TcpError::BadName;
    if (port < 1 || port > 65535) return TcpError::Io;
    if (!winsockReady() || sockEvent_ == nullptr || cancelEvent_ == nullptr) return TcpError::Io;
    if (isOpen()) return TcpError::Io;
    if (cancelled()) return TcpError::Closed;

    // ---- Name lookup (GetAddrInfoExW, overlapped, bounded by resolveBudget) ----
    Address addrs[kMaxAddresses];
    int addrCount = 0;
    {
        auto st = std::make_unique<LookupState>();
        st->host.assign(host.begin(), host.end());  // validated ASCII
        st->port = std::to_wstring(port);
        st->hints.ai_family = AF_UNSPEC;
        st->hints.ai_socktype = SOCK_STREAM;
        st->hints.ai_protocol = IPPROTO_TCP;
        st->ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (st->ov.hEvent == nullptr) return TcpError::Io;

        INT rc = GetAddrInfoExW(st->host.c_str(), st->port.c_str(), NS_ALL, nullptr, &st->hints, &st->result,
                                nullptr, &st->ov, nullptr, &st->cancelHandle);
        if (rc == WSA_IO_PENDING) {
            HANDLE waits[2] = {st->ov.hEvent, static_cast<HANDLE>(cancelEvent_)};
            const Clock::time_point lookupDeadline = deadlineAfter(resolveBudget);
            DWORD w = WaitForMultipleObjects(2, waits, FALSE, toWaitMs(remainingMs(lookupDeadline)));
            if (w == WAIT_OBJECT_0) {
                rc = GetAddrInfoExOverlappedResult(&st->ov);
            } else {
                GetAddrInfoExCancel(&st->cancelHandle);
                if (WaitForSingleObject(st->ov.hEvent, kLookupCancelWaitMs) != WAIT_OBJECT_0) {
                    flog::warn("rtl_tcp: the name lookup of {0} did not finish {1} ms after it was cancelled; its "
                               "state is left allocated so the system can still complete it",
                               host, (int)kLookupCancelWaitMs);
                    (void)st.release();  // deliberate leak (R11)
                }
                if (w == WAIT_OBJECT_0 + 1) return TcpError::Closed;
                if (w == WAIT_TIMEOUT) return TcpError::NameTimeout;
                return TcpError::Io;
            }
        }
        if (rc != NO_ERROR) return mapLookupError(rc);
        for (ADDRINFOEXW* ai = st->result; ai != nullptr && addrCount < kMaxAddresses; ai = ai->ai_next) {
            if ((ai->ai_family != AF_INET && ai->ai_family != AF_INET6) || ai->ai_addr == nullptr ||
                ai->ai_addrlen == 0 || ai->ai_addrlen > sizeof(sockaddr_storage))
                continue;
            Address& a = addrs[addrCount++];
            memcpy(&a.addr, ai->ai_addr, ai->ai_addrlen);
            a.len = static_cast<int>(ai->ai_addrlen);
            a.family = ai->ai_family;
        }
    }
    if (addrCount == 0) return TcpError::BadName;

    // ---- Connect: at most 4 addresses, non-blocking, all within connectBudget ----
    const Clock::time_point deadline = deadlineAfter(connectBudget);
    TcpError failure = TcpError::ConnectTimeout;
    auto fail = [&](TcpError e) {
        if (failureRank(e) > failureRank(failure) || failure == TcpError::ConnectTimeout) failure = e;
        std::lock_guard<std::mutex> lock(sockMutex_);
        closeSocketLocked();
    };
    bool anyTried = false;
    for (int i = 0; i < addrCount; i++) {
        if (cancelled()) return TcpError::Closed;
        if (remainingMs(deadline) <= 0) break;
        SOCKET s = WSASocketW(addrs[i].family, SOCK_STREAM, IPPROTO_TCP, nullptr, 0,
                              WSA_FLAG_OVERLAPPED | WSA_FLAG_NO_HANDLE_INHERIT);
        if (s == INVALID_SOCKET) {
            if (!anyTried) failure = TcpError::Io;
            continue;
        }
        anyTried = true;
        {
            std::lock_guard<std::mutex> lock(sockMutex_);
            sock_ = s;  // published, so cancel() can shut it down
        }
        WSAResetEvent(static_cast<WSAEVENT>(sockEvent_));
        if (WSAEventSelect(s, static_cast<WSAEVENT>(sockEvent_), FD_CONNECT) != 0) {  // also makes s non-blocking
            fail(TcpError::Io);
            continue;
        }
        if (cancelled()) {  // a cancel() between the check above and the publish missed this socket
            fail(TcpError::Closed);
            return TcpError::Closed;
        }

        // This address gets a slice of what is left, so a dead first address cannot starve the others.
        const Clock::time_point sliceDeadline = std::min(
            deadline, deadlineAfter(std::chrono::milliseconds(connectSliceMs(remainingMs(deadline), addrCount - i))));
        TcpError result = TcpError::None;
        bool done = false;
        if (::connect(s, reinterpret_cast<const sockaddr*>(&addrs[i].addr), addrs[i].len) != 0) {
            int e = WSAGetLastError();
            if (e != WSAEWOULDBLOCK) {
                result = mapConnectError(e);
                done = true;
            }
        } else {
            done = true;  // connected at once
        }
        while (!done) {
            WSAEVENT events[2] = {static_cast<WSAEVENT>(sockEvent_), static_cast<WSAEVENT>(cancelEvent_)};
            DWORD w = WSAWaitForMultipleEvents(2, events, FALSE, toWaitMs(remainingMs(sliceDeadline)), FALSE);
            if (w == WSA_WAIT_EVENT_0) {
                WSANETWORKEVENTS ne{};
                if (WSAEnumNetworkEvents(s, static_cast<WSAEVENT>(sockEvent_), &ne) != 0) {
                    result = TcpError::Io;
                    done = true;
                } else if (ne.lNetworkEvents & FD_CONNECT) {
                    int e = ne.iErrorCode[FD_CONNECT_BIT];
                    result = e == 0 ? TcpError::None : mapConnectError(e);
                    done = true;
                }
                // else: spurious wake, wait again for what is left of the budget
            } else if (w == WSA_WAIT_EVENT_0 + 1) {
                fail(TcpError::Closed);
                return TcpError::Closed;
            } else if (w == WSA_WAIT_TIMEOUT) {
                result = TcpError::ConnectTimeout;  // this address's slice ran out: try the next one if time is
                done = true;                        // left (an earlier Refused still says more than this)
            } else {
                result = TcpError::Io;
                done = true;
            }
        }
        if (result != TcpError::None) {
            fail(result);
            continue;
        }

        // Connected: reads wait on FD_READ | FD_CLOSE from now on; sends are bounded by SO_SNDTIMEO (and sendAll's
        // own deadline, since an event-selected socket is non-blocking).
        if (WSAEventSelect(s, static_cast<WSAEVENT>(sockEvent_), FD_READ | FD_CLOSE) != 0) {
            fail(TcpError::Io);
            continue;
        }
        DWORD sndTimeout = static_cast<DWORD>(kSendBudgetMs);
        setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&sndTimeout), sizeof sndTimeout);
        BOOL noDelay = TRUE;  // commands are 5 bytes: send them now
        setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&noDelay), sizeof noDelay);
        if (cancelled()) {
            fail(TcpError::Closed);
            return TcpError::Closed;
        }
        return TcpError::None;
    }
    if (cancelled()) return TcpError::Closed;
    return failure;
}

namespace {
constexpr int kRecvClosed = -1;  // peer closed, connection reset or cancel()
constexpr int kRecvError = -2;   // any other socket error
}  // namespace

// > 0 bytes, 0 when the timeout ran out, kRecvClosed or kRecvError. Waits only through waitSocket (socket event +
// cancel event), never in a bare blocking recv or select (R11).
int BoundedTcp::recvSome(uint8_t* buf, size_t n, std::chrono::milliseconds timeout) {
    if (n == 0) return 0;
    if (buf == nullptr) return -1;
    const Clock::time_point deadline = deadlineAfter(timeout);
    SOCKET s;
    {
        std::lock_guard<std::mutex> lock(sockMutex_);
        s = static_cast<SOCKET>(sock_);
    }
    if (s == INVALID_SOCKET) return -1;
    const int want = static_cast<int>(std::min<size_t>(n, INT_MAX));
    while (true) {
        if (cancelled()) return kRecvClosed;
        int r = ::recv(s, reinterpret_cast<char*>(buf), want, 0);
        if (r > 0) return r;
        if (r == 0) return kRecvClosed;
        int e = WSAGetLastError();
        if (e != WSAEWOULDBLOCK) {
            if (e == WSAESHUTDOWN || e == WSAECONNRESET || e == WSAECONNABORTED || e == WSAENOTCONN ||
                e == WSAENETRESET)
                return kRecvClosed;
            return kRecvError;
        }
        int64_t rem = remainingMs(deadline);
        if (rem <= 0) return 0;
        switch (waitSocket(rem)) {
        case Wait::Ready: continue;
        case Wait::Timeout: return 0;
        case Wait::Cancelled: return kRecvClosed;
        case Wait::Failed:
        default: return kRecvError;
        }
    }
}

TcpError BoundedTcp::recvExact(uint8_t* buf, size_t n, std::chrono::milliseconds budget) {
    if (n == 0) return TcpError::None;
    if (buf == nullptr) return TcpError::Io;
    if (!isOpen() || cancelled()) return TcpError::Closed;
    const Clock::time_point deadline = deadlineAfter(budget);
    size_t got = 0;
    while (got < n) {
        int64_t rem = remainingMs(deadline);
        if (rem <= 0) return TcpError::Stalled;
        int r = recvSome(buf + got, n - got, std::chrono::milliseconds(rem));
        if (r > 0) got += static_cast<size_t>(r);
        else if (r == 0) return TcpError::Stalled;
        else if (r == kRecvClosed) return TcpError::Closed;
        else return TcpError::Io;
    }
    return TcpError::None;
}

bool BoundedTcp::sendAll(const uint8_t* buf, size_t n) {
    if (buf == nullptr && n != 0) return false;
    std::lock_guard<std::mutex> sendLock(sendMutex_);  // close() waits for this send to end
    SOCKET s;
    {
        std::lock_guard<std::mutex> lock(sockMutex_);
        s = static_cast<SOCKET>(sock_);
    }
    if (s == INVALID_SOCKET || cancelled()) return false;
    const Clock::time_point deadline = Clock::now() + std::chrono::milliseconds(kSendBudgetMs);
    size_t sent = 0;
    while (sent < n) {
        if (cancelled()) return false;
        const int chunk = static_cast<int>(std::min<size_t>(n - sent, 1u << 20));
        int r = ::send(s, reinterpret_cast<const char*>(buf + sent), chunk, 0);
        if (r > 0) {
            sent += static_cast<size_t>(r);
            continue;
        }
        if (r == SOCKET_ERROR && WSAGetLastError() == WSAEWOULDBLOCK) {
            // The send buffer is full. FD_WRITE is not selected (the reader owns the socket event), so poll the
            // cancel event briefly until the 3 s budget runs out.
            int64_t rem = remainingMs(deadline);
            if (rem <= 0) return false;
            WaitForSingleObject(static_cast<HANDLE>(cancelEvent_), toWaitMs(std::min<int64_t>(rem, kSendPollMs)));
            continue;
        }
        return false;
    }
    return true;
}

}  // namespace zeesdr
