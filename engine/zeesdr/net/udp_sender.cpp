// SPDX-License-Identifier: GPL-3.0-or-later
#include "udp_sender.h"
#include "resolve.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <mstcpip.h>
#include <mswsock.h>
#include <algorithm>
#include <cstring>
#include <vector>

namespace zeesdr::net {

namespace {

void ensureWinsock() {
    static const bool ok = [] {
        WSADATA d;
        return WSAStartup(MAKEWORD(2, 2), &d) == 0;
    }();
    (void)ok;
}

}  // namespace

std::string hostNotFoundText(const std::string& host) {
    return "Couldn't find the computer \xE2\x80\x9C" + host + "\xE2\x80\x9D. Check the address.";
}

std::string UdpSender::open(const std::string& host, int port, bool allowLan) {
    close();
    if (!portValid(port, 1)) return "Pick a port from 1 to 65535.";
    if (std::string p = destinationProblem(host, allowLan); !p.empty()) return p;
    ensureWinsock();
    // Bounded lookup (at most 5 s; a slow DNS server must not hold the API thread), then the policy on every address
    std::vector<ResolvedAddress> addrs;
    const ResolveResult rr = resolveBounded(host, port, SOCK_DGRAM, std::chrono::milliseconds(5000), addrs);
    if (rr == ResolveResult::Timeout) return "Looking up “" + host + "” took too long. Check the address, or type its numbers instead.";
    if (rr != ResolveResult::Ok) return hostNotFoundText(host);
    const ResolvedAddress* chosen = nullptr;
    std::string problem;
    for (const auto& a : addrs) {
        const std::string p = addressProblem(a, allowLan);
        if (p.empty()) {
            chosen = &a;
            break;
        }
        if (problem.empty()) problem = p;
    }
    if (!chosen) return problem.empty() ? hostNotFoundText(host) : problem;

    const int family = chosen->family;
    const std::string numeric = chosen->numeric;
    const bool loopback = isLoopbackHost(numeric);
    std::memcpy(addr_, chosen->addr, std::min<size_t>(static_cast<size_t>(chosen->len), sizeof addr_));
    addrLen_ = chosen->len;

    SOCKET s = socket(family, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) return "ZeeSDR couldn't open a network socket (" + std::to_string(WSAGetLastError()) + ").";
    // Ruling I6: an explicit local address; the loopback one when the destination is on this computer
    int rc;
    if (family == AF_INET) {
        sockaddr_in local{};
        local.sin_family = AF_INET;
        local.sin_addr.s_addr = htonl(loopback ? INADDR_LOOPBACK : INADDR_ANY);
        rc = bind(s, reinterpret_cast<sockaddr*>(&local), sizeof local);
    }
    else {
        DWORD v6only = 1;  // M2: never a dual-stack socket
        setsockopt(s, IPPROTO_IPV6, IPV6_V6ONLY, reinterpret_cast<const char*>(&v6only), sizeof v6only);
        sockaddr_in6 local{};
        local.sin6_family = AF_INET6;
        local.sin6_addr = loopback ? in6addr_loopback : in6addr_any;
        rc = bind(s, reinterpret_cast<sockaddr*>(&local), sizeof local);
    }
    if (rc != 0) {
        const int err = WSAGetLastError();
        closesocket(s);
        return "ZeeSDR couldn't open a network socket (" + std::to_string(err) + ").";
    }
    BOOL off = FALSE;
    DWORD ret = 0;
    WSAIoctl(s, SIO_UDP_CONNRESET, &off, sizeof off, nullptr, 0, &ret, nullptr, nullptr);
    u_long nonBlocking = 1;
    ioctlsocket(s, FIONBIO, &nonBlocking);
    int sndBuf = 1 << 20;
    setsockopt(s, SOL_SOCKET, SO_SNDBUF, reinterpret_cast<const char*>(&sndBuf), sizeof sndBuf);

    sock_ = static_cast<uintptr_t>(s);
    loopback_ = loopback;
    dest_ = (family == AF_INET6 ? "[" + numeric + "]" : numeric) + ":" + std::to_string(port);
    return "";
}

bool UdpSender::send(const uint8_t* data, size_t n) {
    if (sock_ == kInvalid || n > 65507) return false;
    const int sent = sendto(static_cast<SOCKET>(sock_), reinterpret_cast<const char*>(data), static_cast<int>(n), 0,
                            reinterpret_cast<const sockaddr*>(addr_), addrLen_);
    return sent == static_cast<int>(n);
}

void UdpSender::close() {
    if (sock_ == kInvalid) return;
    closesocket(static_cast<SOCKET>(sock_));
    sock_ = kInvalid;
    addrLen_ = 0;
    dest_.clear();
}

}  // namespace zeesdr::net
