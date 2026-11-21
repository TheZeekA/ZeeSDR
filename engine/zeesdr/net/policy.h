// SPDX-License-Identifier: GPL-3.0-or-later
// zeesdr_net: the localhost-first rules every ZeeSDR listener and sender follows (Phase 3b Security baseline), as pure
// functions. Unit-tested in engine/tests/test_net_policy.cpp.
#pragma once
#include <string>
#include <string_view>

namespace zeesdr::net {

// Who may connect: this computer only (127.0.0.1) or other computers too (0.0.0.0), from a module's allowLan setting.
enum class Scope { ThisComputer, Network };

// "127.0.0.1" or "0.0.0.0". Pure: what the policy says. TcpListener binds this, except that a ZEESDR_TESTING build may
// override the Network address with ZEESDR_TEST_NETWORK_BIND (ruling B4: tests never bind a non-loopback address).
const char* bindAddress(Scope s);

// localhost (any case), 127.0.0.0/8 in dotted-quad form, ::1 (also "[::1]").
bool isLoopbackHost(std::string_view host);
// 255.255.255.255, 224.0.0.0/4, ff00::/8. A subnet broadcast (x.x.x.255) is not judged (it needs the netmask).
bool isBroadcastOrMulticast(std::string_view host);
// "" when a sender may send to `host`, else the sentence: spaces and control characters are refused;
// broadcast/multicast is always refused; anything but loopback
// needs allowLan.
std::string destinationProblem(std::string_view host, bool allowLan);
// minPort..65535 (listeners use 1024, destinations 1).
bool portValid(int port, int minPort);

// The common sentences (exact; Phase 3b Shared contracts).
std::string portInUseText(int port);
std::string bindFailedText(int port, int wsaError);
std::string fullText(int maxConnections);  // notice when a connection is refused because all slots are taken
// Ruling I2: the notice when a tool starts by itself (at launch, or a sink chosen again) with "Allow other computers" on.
std::string lanTurnedOnEarlierText();
std::string statusOff();
std::string statusLocal(std::string_view address);  // "Listening on this computer only (127.0.0.1:4532)."
std::string statusNetwork(int port);
// "about 4.8 MB/s (38 Mbit/s)"; below 1 MB/s "about 96 kB/s (768 kbit/s)".
std::string bandwidthText(double bytesPerSecond);

}  // namespace zeesdr::net
