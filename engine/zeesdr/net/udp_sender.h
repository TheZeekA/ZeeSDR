// SPDX-License-Identifier: GPL-3.0-or-later
// zeesdr_net: a non-blocking UDP datagram sender (Phase 3c, ruling I6).
//
// - The destination is checked twice: the typed host (destinationProblem: broadcast and multicast are always refused,
//   anything but loopback needs allowLan; without allowLan a name other than "localhost" is refused before any lookup),
//   then every address it resolves to. The first resolved address that passes is used (IPv4 first).
// - The socket binds explicitly: to the loopback address (127.0.0.1:0 or [::1]:0) when the destination is on this
//   computer, else to the wildcard with port 0 (only reachable with allowLan). It is never connected; datagrams go out
//   with sendto. SIO_UDP_CONNRESET is turned off, so an ICMP "port unreachable" from a program that is not listening
//   yet does not make later sends fail.
// - send() never blocks: a full socket buffer drops the datagram (false).
// - Not thread-safe: open/close while no send is running (the owner's sender thread is stopped).
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include "policy.h"

namespace zeesdr::net {

class UdpSender {
public:
    UdpSender() = default;
    UdpSender(const UdpSender&) = delete;
    UdpSender& operator=(const UdpSender&) = delete;
    ~UdpSender() { close(); }

    // "" when open, else the sentence for the user. Closes a previous destination first.
    std::string open(const std::string& host, int port, bool allowLan);
    bool send(const uint8_t* data, size_t n);
    void close();
    bool isOpen() const { return sock_ != kInvalid; }
    // "127.0.0.1:7355" ("[::1]:7355" for IPv6), "" when closed.
    const std::string& destination() const { return dest_; }
    // True when the destination is on this computer (a loopback address).
    bool toThisComputer() const { return loopback_; }

private:
    static constexpr uintptr_t kInvalid = ~uintptr_t(0);
    uintptr_t sock_ = kInvalid;
    alignas(8) unsigned char addr_[128] = {};  // sockaddr_storage
    int addrLen_ = 0;
    std::string dest_;
    bool loopback_ = false;
};

// "Couldn't find the computer “{host}”. Check the address." (a name that does not resolve)
std::string hostNotFoundText(const std::string& host);

}  // namespace zeesdr::net
