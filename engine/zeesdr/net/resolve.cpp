// SPDX-License-Identifier: GPL-3.0-or-later
#include "resolve.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <algorithm>
#include <cstring>
#include "listener.h"
#include "policy.h"
#include "udp_sender.h"

namespace zeesdr::net {

namespace {

using Clock = std::chrono::steady_clock;
using namespace std::chrono;

constexpr DWORD kLookupCancelWaitMs = 2000;
constexpr milliseconds kLookupBudget{5000};
constexpr milliseconds kConnectBudget{5000};
constexpr size_t kMaxAddresses = 8;

void ensureWinsock() {
    static const bool ok = [] {
        WSADATA d;
        return WSAStartup(MAKEWORD(2, 2), &d) == 0;
    }();
    (void)ok;
}

struct LookupState {
    OVERLAPPED ov{};
    ADDRINFOEXW* result = nullptr;
    HANDLE cancelHandle = nullptr;
    ADDRINFOEXW hints{};
    std::wstring host, port;
    ~LookupState() {
        if (result) FreeAddrInfoExW(result);
        if (ov.hEvent) CloseHandle(ov.hEvent);
    }
};

std::string numericOf(const sockaddr* a) {
    char ip[INET6_ADDRSTRLEN] = {};
    if (a->sa_family == AF_INET) inet_ntop(AF_INET, &reinterpret_cast<const sockaddr_in*>(a)->sin_addr, ip, sizeof ip);
    else inet_ntop(AF_INET6, &reinterpret_cast<const sockaddr_in6*>(a)->sin6_addr, ip, sizeof ip);
    return ip;
}

std::wstring widen(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<size_t>(std::max(n, 0)), L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

bool isCancelled(const std::atomic<bool>* c) { return c && c->load(); }

// ::ffff:a.b.c.d becomes the IPv4 address a.b.c.d (same port)
void unmapV4(ResolvedAddress& a) {
    if (a.family != AF_INET6) return;
    const auto* s6 = reinterpret_cast<const sockaddr_in6*>(a.addr);
    if (!IN6_IS_ADDR_V4MAPPED(&s6->sin6_addr)) return;
    sockaddr_in s4{};
    s4.sin_family = AF_INET;
    s4.sin_port = s6->sin6_port;
    std::memcpy(&s4.sin_addr, &s6->sin6_addr.s6_addr[12], 4);
    std::memset(a.addr, 0, sizeof a.addr);
    std::memcpy(a.addr, &s4, sizeof s4);
    a.len = sizeof s4;
    a.family = AF_INET;
}

}  // namespace

ResolveResult resolveBounded(const std::string& hostIn, int port, int socktype, milliseconds budget,
                             std::vector<ResolvedAddress>& out, const std::atomic<bool>* cancel) {
    out.clear();
    ensureWinsock();
    std::string host = hostIn;
    if (host.size() >= 2 && host.front() == '[' && host.back() == ']') host = host.substr(1, host.size() - 2);
    if (host.empty() || host.size() > 253 || host.find('\0') != std::string::npos) return ResolveResult::NotFound;

    auto st = std::make_unique<LookupState>();
    st->host = widen(host);
    st->port = std::to_wstring(port);
    st->hints.ai_family = AF_UNSPEC;
    st->hints.ai_socktype = socktype;
    st->hints.ai_protocol = socktype == SOCK_DGRAM ? IPPROTO_UDP : IPPROTO_TCP;
    st->ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!st->ov.hEvent) return ResolveResult::Error;

    INT rc = GetAddrInfoExW(st->host.c_str(), st->port.c_str(), NS_ALL, nullptr, &st->hints, &st->result, nullptr,
                            &st->ov, nullptr, &st->cancelHandle);
    if (rc == WSA_IO_PENDING) {
        const auto deadline = Clock::now() + std::clamp(budget, milliseconds(0), milliseconds(60000));
        ResolveResult why = ResolveResult::Timeout;
        bool done = false;
        while (!done) {
            if (isCancelled(cancel)) {
                why = ResolveResult::Cancelled;
                break;
            }
            const auto left = duration_cast<milliseconds>(deadline - Clock::now()).count();
            if (left <= 0) break;
            const DWORD w = WaitForSingleObject(st->ov.hEvent, static_cast<DWORD>(std::min<long long>(left, 50)));
            if (w == WAIT_OBJECT_0) done = true;
            else if (w != WAIT_TIMEOUT) {
                why = ResolveResult::Error;
                break;
            }
        }
        if (!done) {
            GetAddrInfoExCancel(&st->cancelHandle);
            if (WaitForSingleObject(st->ov.hEvent, kLookupCancelWaitMs) != WAIT_OBJECT_0) (void)st.release();  // leak on purpose
            return why;
        }
        rc = GetAddrInfoExOverlappedResult(&st->ov);
    }
    if (rc != NO_ERROR) return rc == WSA_NOT_ENOUGH_MEMORY || rc == WSAENOBUFS ? ResolveResult::Error : ResolveResult::NotFound;

    std::vector<ResolvedAddress> all;
    for (ADDRINFOEXW* ai = st->result; ai && all.size() < 32; ai = ai->ai_next) {
        if ((ai->ai_family != AF_INET && ai->ai_family != AF_INET6) || !ai->ai_addr || ai->ai_addrlen == 0 ||
            ai->ai_addrlen > sizeof(ResolvedAddress::addr))
            continue;
        ResolvedAddress a;
        std::memcpy(a.addr, ai->ai_addr, ai->ai_addrlen);
        a.len = static_cast<int>(ai->ai_addrlen);
        a.family = ai->ai_family;
        unmapV4(a);
        a.numeric = numericOf(reinterpret_cast<const sockaddr*>(a.addr));
        all.push_back(std::move(a));
    }
    for (int fam : {AF_INET, AF_INET6})
        for (auto& a : all)
            if (a.family == fam && out.size() < kMaxAddresses) out.push_back(a);
    return out.empty() ? ResolveResult::NotFound : ResolveResult::Ok;
}

std::string addressProblem(const ResolvedAddress& a, bool allowLan) {
    const char* refused = "ZeeSDR doesn't send to broadcast or multicast addresses. Type the address of one computer.";
    bool loopback = false;
    if (a.family == AF_INET) {
        const auto* s4 = reinterpret_cast<const sockaddr_in*>(a.addr);
        const uint32_t ip = ntohl(s4->sin_addr.s_addr);
        if (ip == 0) return "That address doesn't name a computer. Type the address of one computer.";
        if (ip == 0xFFFFFFFFu || (ip >> 28) == 0xE) return refused;
        loopback = (ip >> 24) == 127;
    }
    else if (a.family == AF_INET6) {
        const auto* s6 = reinterpret_cast<const sockaddr_in6*>(a.addr);
        if (IN6_IS_ADDR_UNSPECIFIED(&s6->sin6_addr)) return "That address doesn't name a computer. Type the address of one computer.";
        if (IN6_IS_ADDR_MULTICAST(&s6->sin6_addr)) return refused;
        if (IN6_IS_ADDR_V4MAPPED(&s6->sin6_addr)) {  // not unmapped by the caller: judge the IPv4 part
            ResolvedAddress v = a;
            unmapV4(v);
            return addressProblem(v, allowLan);
        }
        loopback = IN6_IS_ADDR_LOOPBACK(&s6->sin6_addr);
    }
    else return "That address doesn't name a computer. Type the address of one computer.";
    if (!allowLan && !loopback) return destinationProblem("other.computer", false);
    return "";
}

std::string unreachableText(const std::string& host, int port) {
    return "Couldn't reach " + host + ":" + std::to_string(port) + ". Is the program that receives it running?";
}

Connected connectTcp(const std::string& host, int port, bool allowLan, const std::atomic<bool>* cancel) {
    Connected r;
    if (!portValid(port, 1)) {
        r.error = "Pick a port from 1 to 65535.";
        return r;
    }
    if (std::string p = destinationProblem(host, allowLan); !p.empty()) {
        r.error = p;
        return r;
    }
    std::vector<ResolvedAddress> addrs;
    const ResolveResult rr = resolveBounded(host, port, SOCK_STREAM, kLookupBudget, addrs, cancel);
    if (rr == ResolveResult::Cancelled) {
        r.error = "Cancelled.";
        return r;
    }
    if (rr != ResolveResult::Ok) {
        r.error = rr == ResolveResult::Timeout ? unreachableText(host, port) : hostNotFoundText(host);
        return r;
    }
    const auto deadline = Clock::now() + kConnectBudget;
    std::string problem;
    bool tried = false;
    for (const auto& a : addrs) {
        if (std::string p = addressProblem(a, allowLan); !p.empty()) {
            if (problem.empty()) problem = p;
            continue;
        }
        tried = true;
        SOCKET s = WSASocketW(a.family, SOCK_STREAM, IPPROTO_TCP, nullptr, 0, WSA_FLAG_NO_HANDLE_INHERIT);
        if (s == INVALID_SOCKET) continue;
        if (a.family == AF_INET6) {
            DWORD v6only = 1;  // M2: never a dual-stack socket
            setsockopt(s, IPPROTO_IPV6, IPV6_V6ONLY, reinterpret_cast<const char*>(&v6only), sizeof v6only);
        }
        u_long nb = 1;
        ioctlsocket(s, FIONBIO, &nb);
        bool ok = false;
        if (::connect(s, reinterpret_cast<const sockaddr*>(a.addr), a.len) == 0) ok = true;
        else if (WSAGetLastError() == WSAEWOULDBLOCK) {
            while (!isCancelled(cancel)) {
                const auto left = duration_cast<milliseconds>(deadline - Clock::now()).count();
                if (left <= 0) break;
                WSAPOLLFD p{s, POLLWRNORM, 0};
                const int pr = WSAPoll(&p, 1, static_cast<INT>(std::min<long long>(left, 50)));
                if (pr < 0) break;
                if (pr == 0) continue;
                int err = 0, len = sizeof err;
                getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&err), &len);
                ok = err == 0 && !(p.revents & (POLLERR | POLLHUP));
                break;
            }
        }
        if (!ok) {
            closesocket(s);
            if (isCancelled(cancel)) {
                r.error = "Cancelled.";
                return r;
            }
            continue;
        }
        nb = 0;
        ioctlsocket(s, FIONBIO, &nb);
        const DWORD sndTimeout = 3000;
        setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&sndTimeout), sizeof sndTimeout);
        const BOOL yes = TRUE;
        setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&yes), sizeof yes);
        setsockopt(s, SOL_SOCKET, SO_KEEPALIVE, reinterpret_cast<const char*>(&yes), sizeof yes);
        const int portNum = port;
        r.peer = (a.family == AF_INET6 ? "[" + a.numeric + "]" : a.numeric) + ":" + std::to_string(portNum);
        r.conn = std::make_shared<Connection>(static_cast<uintptr_t>(s), r.peer, ListenerLimits{});
        return r;
    }
    r.error = !tried && !problem.empty() ? problem : unreachableText(host, port);
    return r;
}

}  // namespace zeesdr::net
