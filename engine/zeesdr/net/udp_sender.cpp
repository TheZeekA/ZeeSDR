// SPDX-License-Identifier: GPL-3.0-or-later
#include "udp_sender.h"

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

std::string numericHost(const sockaddr* a) {
    char ip[INET6_ADDRSTRLEN] = {};
    if (a->sa_family == AF_INET) inet_ntop(AF_INET, &reinterpret_cast<const sockaddr_in*>(a)->sin_addr, ip, sizeof ip);
    else inet_ntop(AF_INET6, &reinterpret_cast<const sockaddr_in6*>(a)->sin6_addr, ip, sizeof ip);
    return ip;
}

std::string unbracketed(const std::string& h) {
    if (h.size() >= 2 && h.front() == '[' && h.back() == ']') return h.substr(1, h.size() - 2);
    return h;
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

    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_DGRAM;
    hints.ai_protocol = IPPROTO_UDP;
    addrinfo* res = nullptr;
    const std::string name = unbracketed(host);
    if (getaddrinfo(name.c_str(), std::to_string(port).c_str(), &hints, &res) != 0 || !res) return hostNotFoundText(host);

    // IPv4 first, then IPv6; the first address the policy allows
    std::vector<const addrinfo*> order;
    for (const addrinfo* ai = res; ai; ai = ai->ai_next)
        if (ai->ai_family == AF_INET) order.push_back(ai);
    for (const addrinfo* ai = res; ai; ai = ai->ai_next)
        if (ai->ai_family == AF_INET6) order.push_back(ai);
    const addrinfo* chosen = nullptr;
    std::string problem;
    for (const addrinfo* ai : order) {
        const std::string p = destinationProblem(numericHost(ai->ai_addr), allowLan);
        if (p.empty()) {
            chosen = ai;
            break;
        }
        if (problem.empty()) problem = p;
    }
    if (!chosen) {
        freeaddrinfo(res);
        return problem.empty() ? hostNotFoundText(host) : problem;
    }

    const int family = chosen->ai_family;
    const std::string numeric = numericHost(chosen->ai_addr);
    const bool loopback = isLoopbackHost(numeric);
    std::memcpy(addr_, chosen->ai_addr, std::min<size_t>(chosen->ai_addrlen, sizeof addr_));
    addrLen_ = static_cast<int>(chosen->ai_addrlen);
    freeaddrinfo(res);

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
