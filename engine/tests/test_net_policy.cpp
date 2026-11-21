// SPDX-License-Identifier: GPL-3.0-or-later
// zeesdr_net policy (engine/zeesdr/net/policy.h): the localhost-first rules and the common sentences.
#include <gtest/gtest.h>
#include <zeesdr/net/policy.h>

using namespace zeesdr::net;

TEST(NetPolicy, BindAddressFollowsAllowLan) {
    EXPECT_STREQ(bindAddress(Scope::ThisComputer), "127.0.0.1");
    EXPECT_STREQ(bindAddress(Scope::Network), "0.0.0.0");
}

TEST(NetPolicy, LoopbackHostRules) {
    for (const char* h : {"localhost", "LOCALHOST", "LocalHost", "127.0.0.1", "127.5.6.7", "127.255.255.255", "::1", "[::1]"})
        EXPECT_TRUE(isLoopbackHost(h)) << h;
    for (const char* h : {"127.0.0.1.evil.com", "0.0.0.0", "192.168.1.2", "pi.local", "", "127.0.0", "127.0.0.256",
                          "127.0.0.01x", "localhost.", " 127.0.0.1", "::2", "128.0.0.1"})
        EXPECT_FALSE(isLoopbackHost(h)) << h;
}

TEST(NetPolicy, BroadcastAndMulticastRefused) {
    for (const char* h : {"255.255.255.255", "224.0.0.1", "239.255.255.250", "ff02::1", "FF05::2", "[ff02::1]"}) {
        EXPECT_TRUE(isBroadcastOrMulticast(h)) << h;
        EXPECT_NE(destinationProblem(h, true), "") << h << ": refused even with allowLan";
    }
    for (const char* h : {"192.168.1.255", "223.1.1.1", "240.0.0.1", "fe80::1", "127.0.0.1"}) EXPECT_FALSE(isBroadcastOrMulticast(h)) << h;
}

TEST(NetPolicy, DestinationNeedsAllowLan) {
    EXPECT_EQ(destinationProblem("192.168.1.2", false),
              "To send to another computer, turn on \xE2\x80\x9C" "Allow other computers\xE2\x80\x9D first.");
    EXPECT_EQ(destinationProblem("192.168.1.2", true), "");
    EXPECT_EQ(destinationProblem("127.0.0.1", false), "");
    EXPECT_EQ(destinationProblem("localhost", false), "");
    EXPECT_NE(destinationProblem("", true), "");
}

TEST(NetPolicy, PortRules) {
    EXPECT_FALSE(portValid(1023, 1024)) << "listeners start at 1024";
    EXPECT_TRUE(portValid(1024, 1024));
    EXPECT_TRUE(portValid(1, 1)) << "any destination port";
    EXPECT_FALSE(portValid(0, 1));
    EXPECT_FALSE(portValid(65536, 1));
    EXPECT_TRUE(portValid(65535, 1024));
}

TEST(NetPolicy, BandwidthText) {
    EXPECT_EQ(bandwidthText(2.4e6 * 2), "about 4.8 MB/s (38 Mbit/s)");
    EXPECT_EQ(bandwidthText(96000), "about 96 kB/s (768 kbit/s)");
    EXPECT_EQ(bandwidthText(-1), "about 0 kB/s (0 kbit/s)");
}

TEST(NetPolicy, CommonSentences) {
    EXPECT_EQ(portInUseText(4532), "Port 4532 is already used by another program. Pick another port, or close that program.");
    EXPECT_EQ(bindFailedText(4532, 10049), "ZeeSDR couldn't open port 4532 (10049). Try another port.");
    EXPECT_EQ(fullText(4), "A program tried to connect, but 4 are already connected.");
    EXPECT_EQ(statusOff(), "Off.");
    EXPECT_EQ(statusLocal("127.0.0.1:4532"), "Listening on this computer only (127.0.0.1:4532).");
    EXPECT_EQ(statusNetwork(4532), "Listening for other computers on port 4532. Anyone on your network can connect.");
}

// Security review (network sink): spaces and control characters never reach a resolver; a v4-mapped address is judged
// as its IPv4 part.
TEST(NetPolicy, ControlCharactersAndV4MappedText) {
    EXPECT_NE(destinationProblem("127.0.0.1\r\n", true), "");
    EXPECT_NE(destinationProblem("local host", true), "");
    EXPECT_NE(destinationProblem(std::string_view("127.0.0.1\0x", 11), true), "");
    EXPECT_TRUE(isLoopbackHost("::ffff:127.0.0.1"));
    EXPECT_TRUE(isLoopbackHost("[::FFFF:127.1.2.3]"));
    EXPECT_TRUE(isBroadcastOrMulticast("::ffff:224.0.0.1"));
    EXPECT_FALSE(isLoopbackHost("::ffff:192.168.1.2"));
    EXPECT_EQ(lanTurnedOnEarlierText(), "Other computers can connect (turned on earlier).");
}
