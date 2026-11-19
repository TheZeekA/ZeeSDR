// SPDX-License-Identifier: GPL-3.0-or-later
// The pure decisions of zeesdr-driver-helper.exe (helper_logic.h). Nothing here runs the helper or touches SetupAPI.
#include <gtest/gtest.h>

#include <algorithm>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "helper_logic.h"
#include "rtl_ids.h"

#ifndef ZEESDR_ID_CASES_FILE
#error "ZEESDR_ID_CASES_FILE must name tests/id_cases.txt"
#endif

using namespace zeesdr::helper;

namespace {

const std::vector<std::wstring> kIf0Hw = {L"USB\\VID_0BDA&PID_2838&REV_0100&MI_00", L"USB\\VID_0BDA&PID_2838&MI_00"};
const std::vector<std::wstring> kIf0Compat = {L"USB\\Class_FF&SubClass_FF&Prot_FF", L"USB\\Class_FF&SubClass_FF",
                                              L"USB\\Class_FF"};
const std::vector<std::wstring> kParentHw = {L"USB\\VID_0BDA&PID_2838&REV_0100", L"USB\\VID_0BDA&PID_2838"};
const std::vector<std::wstring> kParentCompat = {L"USB\\COMPOSITE", L"USB\\Class_00"};

std::wstring lower(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(), [](wchar_t c) { return (c >= L'A' && c <= L'Z') ? c + 32 : c; });
    return s;
}

std::vector<std::wstring> lowerAll(std::vector<std::wstring> v) {
    for (auto& s : v) s = lower(s);
    return v;
}

std::wstring widen(const std::string& s) {
    return std::wstring(s.begin(), s.end());  // the table is ASCII
}

std::string trim(const std::string& s) {
    const auto b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return {};
    const auto e = s.find_last_not_of(" \t\r\n");
    return s.substr(b, e - b + 1);
}

std::vector<std::string> split(const std::string& s, char sep) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : s) {
        if (c == sep) {
            out.push_back(cur);
            cur.clear();
        } else {
            cur += c;
        }
    }
    out.push_back(cur);
    return out;
}

std::vector<std::wstring> idList(const std::string& field) {
    std::vector<std::wstring> out;
    const std::string t = trim(field);
    if (t.empty()) return out;
    for (const auto& part : split(t, ';')) out.push_back(widen(trim(part)));
    return out;
}

}  // namespace

// ---- arguments ----

TEST(HelperArgs, ParsesInstallAndDryRun) {
    auto a = parseArgs(L"zeesdr-driver-helper.exe --install-winusb USB\\VID_0BDA&PID_2838&MI_00\\6&1&0&0000");
    ASSERT_TRUE(a.has_value());
    EXPECT_FALSE(a->dryRun);
    EXPECT_EQ(a->instanceId, L"USB\\VID_0BDA&PID_2838&MI_00\\6&1&0&0000");

    auto d = parseArgs(L"\"C:\\Program Files\\ZeeSDR\\zeesdr-driver-helper.exe\" --dry-run --install-winusb X");
    ASSERT_TRUE(d.has_value());
    EXPECT_TRUE(d->dryRun);
    EXPECT_EQ(d->instanceId, L"X");
}

TEST(HelperArgs, RejectsUnknownMissingOrExtra) {
    EXPECT_FALSE(parseArgs(nullptr).has_value());
    EXPECT_FALSE(parseArgs(L"").has_value());
    EXPECT_FALSE(parseArgs(L"helper.exe").has_value());
    EXPECT_FALSE(parseArgs(L"helper.exe --install-winusb").has_value());
    EXPECT_FALSE(parseArgs(L"helper.exe --install-winusb \"\"").has_value());
    EXPECT_FALSE(parseArgs(L"helper.exe --dry-run").has_value());
    EXPECT_FALSE(parseArgs(L"helper.exe --dry-run --install-winusb").has_value());
    EXPECT_FALSE(parseArgs(L"helper.exe --install-winusb A B").has_value());
    EXPECT_FALSE(parseArgs(L"helper.exe --install-winusb A --dry-run").has_value());
    EXPECT_FALSE(parseArgs(L"helper.exe --dry-run --dry-run --install-winusb A").has_value());
    EXPECT_FALSE(parseArgs(L"helper.exe --uninstall A").has_value());
    EXPECT_FALSE(parseArgs(L"helper.exe /install-winusb A").has_value());
    EXPECT_FALSE(parseArgs(L"helper.exe --INSTALL-WINUSB A").has_value());
    EXPECT_FALSE(parseArgs(L"helper.exe A --install-winusb").has_value());
}

TEST(HelperArgs, QuotedIdWithAmpersands) {
    auto a = parseArgs(L"helper.exe --install-winusb \"USB\\VID_0BDA&PID_2838&MI_00\\6&1A2B3C4D&0&0000\"");
    ASSERT_TRUE(a.has_value());
    EXPECT_EQ(a->instanceId, L"USB\\VID_0BDA&PID_2838&MI_00\\6&1A2B3C4D&0&0000");

    // A quoted id with a space is one argument (and then refused by isSafeInstanceId, exit 2).
    auto s = parseArgs(L"helper.exe --dry-run --install-winusb \"USB\\VID_0BDA&PID_2838&MI_00\\a b\"");
    ASSERT_TRUE(s.has_value());
    EXPECT_EQ(s->instanceId, L"USB\\VID_0BDA&PID_2838&MI_00\\a b");
    EXPECT_FALSE(isSafeInstanceId(s->instanceId));
}

TEST(HelperArgs, PreflightExitCodes) {
    HelperArgs a;
    EXPECT_EQ(preflight(L"helper.exe", a), kExitBadArguments);
    EXPECT_EQ(preflight(L"helper.exe --install-winusb \"x\"", a), kExitBadArguments);
    EXPECT_EQ(preflight(L"helper.exe --install-winusb USB\\VID_0BDA&PID_2838\\00000001", a), kExitBadArguments);
    EXPECT_EQ(preflight(L"helper.exe --install-winusb USB\\VID_046D&PID_C52B&MI_00\\7&1&0&0000", a),
              kExitNotRtlInterface0);
    EXPECT_EQ(preflight(L"helper.exe --dry-run --install-winusb \"USB\\VID_0BDA&PID_2838&MI_00\\FAKE\"", a), 0);
    EXPECT_TRUE(a.dryRun);
    EXPECT_EQ(a.instanceId, L"USB\\VID_0BDA&PID_2838&MI_00\\FAKE");
}

// ---- ids (R1) ----

TEST(HelperIds, AcceptsKnownRtlInterface0) {
    for (const wchar_t* service : {L"WinUSB", L"", L"RTL2832UBDA"}) {
        EXPECT_TRUE(isRtlInterface0(kIf0Hw, kIf0Compat, service)) << "service '" << std::wstring(service).size() << "'";
    }
    EXPECT_TRUE(isRtlInterface0(lowerAll(kIf0Hw), lowerAll(kIf0Compat), L"winusb"));
    EXPECT_TRUE(isRtlInterface0({L"USB\\VID_0BDA&PID_2838&MI_00"}, {}, L""));
    EXPECT_TRUE(acceptDevice(L"USB\\VID_0BDA&PID_2838&MI_00\\6&1A2B3C4D&0&0000", kIf0Hw, kIf0Compat, L"WinUSB"));
}

TEST(HelperIds, RejectsCompositeParent) {
    EXPECT_FALSE(isRtlInterface0(kParentHw, kParentCompat, L"usbccgp"));
    EXPECT_FALSE(isRtlInterface0(kParentHw, kParentCompat, L""));
    EXPECT_FALSE(isRtlInterface0(kParentHw, {}, L"usbccgp"));
    EXPECT_FALSE(isRtlInterface0({L"USB\\VID_0BDA&PID_2838"}, {}, L""));
    // Even an MI_00 id next to the parent's bare id, a composite compatible id or the usbccgp service is refused.
    EXPECT_FALSE(isRtlInterface0({L"USB\\VID_0BDA&PID_2838&MI_00", L"USB\\VID_0BDA&PID_2838"}, {}, L""));
    EXPECT_FALSE(isRtlInterface0({L"USB\\VID_0BDA&PID_2838&MI_00"}, {L"USB\\COMPOSITE"}, L""));
    EXPECT_FALSE(isRtlInterface0({L"USB\\VID_0BDA&PID_2838&MI_00"}, {}, L"usbccgp"));
    EXPECT_FALSE(isRtlInterface0({L"USB\\VID_0BDA&PID_2838&MI_00"}, {}, L"UsbCcgp"));
    EXPECT_FALSE(isSafeInstanceId(L"USB\\VID_0BDA&PID_2838\\00000001"));
    EXPECT_FALSE(acceptDevice(L"USB\\VID_0BDA&PID_2838\\00000001", kParentHw, kParentCompat, L"usbccgp"));
}

TEST(HelperIds, RejectsInterface1) {
    EXPECT_FALSE(isRtlInterface0({L"USB\\VID_0BDA&PID_2838&REV_0100&MI_01", L"USB\\VID_0BDA&PID_2838&MI_01"},
                                 kIf0Compat, L"WinUSB"));
    EXPECT_FALSE(isRtlInterface0({L"USB\\VID_0BDA&PID_2838&MI_00", L"USB\\VID_0BDA&PID_2838&MI_01"}, {}, L""));
    EXPECT_FALSE(isSafeInstanceId(L"USB\\VID_0BDA&PID_2838&MI_01\\6&1A2B3C4D&0&0001"));
}

TEST(HelperIds, RejectsUnknownVidPid) {
    EXPECT_FALSE(isRtlInterface0({L"USB\\VID_046D&PID_C52B&MI_00"}, {}, L""));
    EXPECT_FALSE(isKnownRtl(0x046d, 0xc52b));
    EXPECT_TRUE(isKnownRtl(0x0bda, 0x2838));
    const auto vp = parseVidPid(L"usb\\vid_046d&pid_c52b&mi_00");
    ASSERT_TRUE(vp.has_value());
    EXPECT_EQ(vp->first, 0x046d);
    EXPECT_EQ(vp->second, 0xc52b);
    EXPECT_FALSE(parseVidPid(L"USB\\VID_046&PID_C52B").has_value());
    EXPECT_FALSE(parseVidPid(L"HID\\VID_046D&PID_C52B").has_value());
    EXPECT_FALSE(parseVidPid(L"USB\\VID_046G&PID_C52B").has_value());
}

TEST(HelperIds, InstanceMustMatchHardwareIds) {
    EXPECT_TRUE(instanceIdMatchesHardwareIds(L"USB\\VID_0BDA&PID_2838&MI_00\\6&1&0&0000", kIf0Hw));
    EXPECT_TRUE(instanceIdMatchesHardwareIds(L"usb\\vid_0bda&pid_2838&mi_00\\6&1&0&0000", kIf0Hw));
    EXPECT_FALSE(instanceIdMatchesHardwareIds(L"USB\\VID_0BDA&PID_2832&MI_00\\6&1&0&0000", kIf0Hw));
    EXPECT_FALSE(instanceIdMatchesHardwareIds(L"no-backslash", kIf0Hw));
    EXPECT_FALSE(acceptDevice(L"USB\\VID_0BDA&PID_2832&MI_00\\6&1&0&0000", kIf0Hw, kIf0Compat, L""));
}

TEST(HelperIds, SharedCaseTable) {
    std::ifstream in(ZEESDR_ID_CASES_FILE);
    ASSERT_TRUE(in.good()) << "cannot open " << ZEESDR_ID_CASES_FILE;
    std::string line;
    int lineNo = 0, accepts = 0, rejects = 0;
    while (std::getline(in, line)) {
        ++lineNo;
        const std::string t = trim(line);
        if (t.empty() || t[0] == '#') continue;
        const auto f = split(t, '|');
        ASSERT_EQ(f.size(), 5u) << "line " << lineNo << ": expected 5 fields: " << t;
        const std::string expected = trim(f[0]);
        ASSERT_TRUE(expected == "accept" || expected == "reject") << "line " << lineNo;
        const std::wstring instanceId = widen(trim(f[1]));
        const bool got = acceptDevice(instanceId, idList(f[2]), idList(f[3]), widen(trim(f[4])));
        EXPECT_EQ(got, expected == "accept") << "line " << lineNo << ": " << t;
        (expected == "accept" ? accepts : rejects)++;
    }
    EXPECT_GE(accepts, 5);
    EXPECT_GE(rejects, 10);
}

TEST(HelperIds, TableHasNoDuplicatesAndIncludesCommonSticks) {
    std::set<std::pair<int, int>> seen;
    for (const auto& id : kRtlIds) {
        EXPECT_TRUE(seen.insert({id.vid, id.pid}).second) << std::hex << id.vid << ":" << id.pid;
    }
    EXPECT_GE(std::size(kRtlIds), 30u);
    EXPECT_TRUE(seen.count({0x0bda, 0x2838}));
    EXPECT_TRUE(seen.count({0x0bda, 0x2832}));
}

TEST(HelperIds, InstanceIdSyntax) {
    EXPECT_TRUE(isSafeInstanceId(L"USB\\VID_0BDA&PID_2838&MI_00\\6&1A2B3C4D&0&0000"));
    EXPECT_TRUE(isSafeInstanceId(L"usb\\vid_0bda&pid_2838&mi_00\\6&1a2b3c4d&0&0000"));
    EXPECT_TRUE(isSafeInstanceId(L"USB\\VID_0BDA&PID_2838&MI_00\\FAKE"));
    EXPECT_TRUE(isSafeInstanceId(L"USB\\VID_0BDA&PID_2838&MI_00\\a-b_c.d#{e}"));
    EXPECT_TRUE(isSafeInstanceId(L"USB\\VID_0BDA&PID_2838&MI_00\\" + std::wstring(160, L'A')));

    EXPECT_FALSE(isSafeInstanceId(L"x"));
    EXPECT_FALSE(isSafeInstanceId(L""));
    EXPECT_FALSE(isSafeInstanceId(L"\"USB\\VID_0BDA&PID_2838&MI_00\\6&1A2B3C4D&0&0000\""));
    EXPECT_FALSE(isSafeInstanceId(L"USB\\VID_0BDA&PID_2838&MI_00\\6&1A2B 3C4D"));
    EXPECT_FALSE(isSafeInstanceId(L"USB\\VID_0BDA&PID_2838&MI_00\\..\\x"));
    EXPECT_FALSE(isSafeInstanceId(L"USB\\VID_0BDA&PID_2838&MI_00\\a..b"));
    EXPECT_FALSE(isSafeInstanceId(L"USB\\VID_0BDA&PID_2838&MI_00\\" + std::wstring(161, L'A')));
    EXPECT_FALSE(isSafeInstanceId(L"USB\\VID_0BDA&PID_2838&MI_00\\" + std::wstring(372, L'A')));  // 400 chars
    EXPECT_FALSE(isSafeInstanceId(L"USB\\VID_0BDA&PID_2838\\6&1A2B3C4D&0&0000"));  // no &MI_00
    EXPECT_FALSE(isSafeInstanceId(L"USB\\VID_0BDA&PID_2838&MI_00"));               // no instance part
    EXPECT_FALSE(isSafeInstanceId(L"USB\\VID_0BDA&PID_2838&MI_00\\"));
    EXPECT_FALSE(isSafeInstanceId(L"USB\\VID_0BDA&PID_2838&MI_00\\a\\b"));
    EXPECT_FALSE(isSafeInstanceId(L"USB\\VID_0BDA&PID_2838&MI_00\\a/b"));
    EXPECT_FALSE(isSafeInstanceId(L"USB\\VID_0BDA&PID_2838&MI_00\\a\x00e9"));  // non-ASCII
    EXPECT_FALSE(isSafeInstanceId(L"HID\\VID_0BDA&PID_2838&MI_00\\6&1"));
    EXPECT_FALSE(isSafeInstanceId(L"USB\\VID_0BDG&PID_2838&MI_00\\6&1"));
    EXPECT_FALSE(isSafeInstanceId(std::wstring(L"USB\\VID_0BDA&PID_2838&MI_00\\6&1\0x", 33)));  // embedded NUL
}

TEST(HelperIds, SplitsMultiSz) {
    const wchar_t buf[] = L"a\0bc\0\0";
    EXPECT_EQ(splitMultiSz(buf, 6), (std::vector<std::wstring>{L"a", L"bc"}));
    EXPECT_TRUE(splitMultiSz(L"\0", 1).empty());
    EXPECT_TRUE(splitMultiSz(nullptr, 0).empty());
    const wchar_t unterminated[] = {L'x', L'y'};
    EXPECT_EQ(splitMultiSz(unterminated, 2), (std::vector<std::wstring>{L"xy"}));
}
