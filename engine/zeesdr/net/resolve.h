// SPDX-License-Identifier: GPL-3.0-or-later
// zeesdr_net: a name lookup with a deadline (GetAddrInfoExW, overlapped), so a slow DNS server can never hold the
// caller (often the API thread, under the engine's API mutex) for longer than the budget. The same scheme as the
// rtl_tcp source's BoundedTcp: on timeout or cancel the lookup is cancelled, and if the system has not finished with
// its state 2 s later that state is leaked on purpose (a few hundred bytes) rather than freed under the system.
// Also the outgoing TCP connection with the same bounds and the destination policy checked on every resolved address.
#pragma once
#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace zeesdr::net {

struct ResolvedAddress {
    alignas(8) unsigned char addr[128] = {};  // sockaddr_storage
    int len = 0;
    int family = 0;       // AF_INET / AF_INET6
    std::string numeric;  // "127.0.0.1", "::1"
};

// Ruling M2 (security review): the policy judged on the socket address itself, not its text. A v4-mapped IPv6 address
// (::ffff:a.b.c.d) is judged, and used, as the IPv4 address (resolveBounded converts it). Unspecified addresses (0.0.0.0,
// ::), broadcast 255.255.255.255 and multicast (224.0.0.0/4, ff00::/8) are always refused; anything but loopback
// (127.0.0.0/8, ::1) needs allowLan. "" or the sentence.
std::string addressProblem(const ResolvedAddress& a, bool allowLan);

enum class ResolveResult { Ok, NotFound, Timeout, Cancelled, Error };

// IPv4 addresses first, then IPv6 (at most 8). `socktype` is SOCK_DGRAM or SOCK_STREAM. `cancel`, when given, is
// checked every 50 ms.
ResolveResult resolveBounded(const std::string& host, int port, int socktype, std::chrono::milliseconds budget,
                             std::vector<ResolvedAddress>& out, const std::atomic<bool>* cancel = nullptr);

class Connection;

struct Connected {
    std::shared_ptr<Connection> conn;  // null on failure
    std::string error;                 // the sentence for the user
    std::string peer;                  // "127.0.0.1:1234"
};

// "Couldn't reach {host}:{port}. Is the program that receives it running?"
std::string unreachableText(const std::string& host, int port);

// Connects to host:port: the typed host and every resolved address are checked with destinationProblem (the first
// address that passes is used), the lookup takes at most 5 s and the connect at most 5 s. The socket then behaves like
// an accepted one (Connection: sendAll's 3 s budget, recvSome); `cancel` (checked every 50 ms) aborts the attempt.
Connected connectTcp(const std::string& host, int port, bool allowLan, const std::atomic<bool>* cancel = nullptr);

}  // namespace zeesdr::net
