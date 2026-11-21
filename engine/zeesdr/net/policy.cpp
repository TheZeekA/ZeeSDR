// SPDX-License-Identifier: GPL-3.0-or-later
#include "policy.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <optional>
#include <vector>

namespace zeesdr::net {

namespace {

bool iequals(std::string_view a, std::string_view b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
           });
}

// Strict dotted quad: four decimal octets 0..255, 1-3 digits each, nothing else.
std::optional<std::array<int, 4>> parseIpv4(std::string_view s) {
    std::array<int, 4> o{};
    size_t i = 0;
    for (int k = 0; k < 4; k++) {
        if (k > 0) {
            if (i >= s.size() || s[i] != '.') return std::nullopt;
            i++;
        }
        size_t start = i;
        int v = 0;
        while (i < s.size() && std::isdigit(static_cast<unsigned char>(s[i])) && i - start < 3) v = v * 10 + (s[i++] - '0');
        if (i == start || v > 255) return std::nullopt;
        o[static_cast<size_t>(k)] = v;
    }
    if (i != s.size()) return std::nullopt;
    return o;
}

std::string_view unbracket(std::string_view h) {
    if (h.size() >= 2 && h.front() == '[' && h.back() == ']') return h.substr(1, h.size() - 2);
    return h;
}

// "::ffff:a.b.c.d" (a v4-mapped IPv6 address) is judged as a.b.c.d (security review M2)
std::string_view unmapped(std::string_view h) {
    h = unbracket(h);
    if (h.size() > 7 && iequals(h.substr(0, 7), "::ffff:") && parseIpv4(h.substr(7))) return h.substr(7);
    return h;
}

}  // namespace

const char* bindAddress(Scope s) { return s == Scope::Network ? "0.0.0.0" : "127.0.0.1"; }

bool isLoopbackHost(std::string_view host) {
    if (iequals(host, "localhost")) return true;
    const std::string_view h = unmapped(host);
    if (h == "::1") return true;
    const auto ip = parseIpv4(h);
    return ip && (*ip)[0] == 127;
}

bool isBroadcastOrMulticast(std::string_view host) {
    const std::string_view h = unmapped(host);
    if (const auto ip = parseIpv4(h)) {
        if ((*ip)[0] == 255 && (*ip)[1] == 255 && (*ip)[2] == 255 && (*ip)[3] == 255) return true;
        return (*ip)[0] >= 224 && (*ip)[0] <= 239;
    }
    // IPv6 multicast: ff00::/8 (the first group is ffXX)
    if (h.find(':') == std::string_view::npos || h.size() < 2) return false;
    return std::tolower(static_cast<unsigned char>(h[0])) == 'f' && std::tolower(static_cast<unsigned char>(h[1])) == 'f' &&
           (h.size() <= 4 || h.find(':') <= 4);
}

std::string destinationProblem(std::string_view host, bool allowLan) {
    if (host.empty()) return "Type the address of the computer to send to.";
    for (unsigned char ch : host)
        if (ch < 0x20 || ch == 0x7F || ch == ' ') return "Type the address without spaces or control characters.";
    if (isBroadcastOrMulticast(host)) return "ZeeSDR doesn't send to broadcast or multicast addresses. Type the address of one computer.";
    if (!allowLan && !isLoopbackHost(host))
        return "To send to another computer, turn on \xE2\x80\x9C" "Allow other computers\xE2\x80\x9D first.";
    return "";
}

bool portValid(int port, int minPort) { return port >= minPort && port <= 65535; }

std::string portInUseText(int port) {
    return "Port " + std::to_string(port) + " is already used by another program. Pick another port, or close that program.";
}

std::string bindFailedText(int port, int wsaError) {
    return "ZeeSDR couldn't open port " + std::to_string(port) + " (" + std::to_string(wsaError) + "). Try another port.";
}

std::string fullText(int maxConnections) {
    return "A program tried to connect, but " + std::to_string(maxConnections) + " are already connected.";
}

std::string lanTurnedOnEarlierText() { return "Other computers can connect (turned on earlier)."; }

std::string statusOff() { return "Off."; }

std::string statusLocal(std::string_view address) { return "Listening on this computer only (" + std::string(address) + ")."; }

std::string statusNetwork(int port) {
    return "Listening for other computers on port " + std::to_string(port) + ". Anyone on your network can connect.";
}

std::string bandwidthText(double bps) {
    if (!std::isfinite(bps) || bps < 0) bps = 0;
    char b[96];
    if (bps >= 1e6) std::snprintf(b, sizeof b, "about %.1f MB/s (%.0f Mbit/s)", bps / 1e6, std::floor(bps * 8 / 1e6 + 0.5));
    else std::snprintf(b, sizeof b, "about %.0f kB/s (%.0f kbit/s)", std::floor(bps / 1e3 + 0.5), std::floor(bps * 8 / 1e3 + 0.5));
    return b;
}

}  // namespace zeesdr::net
