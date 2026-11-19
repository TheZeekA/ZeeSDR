// SPDX-License-Identifier: GPL-3.0-or-later
// The pure, tested decisions of zeesdr-driver-helper.exe: argument parsing and the RTL-SDR interface-0 rules (R1).
// No SetupAPI here. Compiled into both the helper (/MT) and zeesdr_driver_helper_tests (/MD), never shared as a
// library (R28).
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace zeesdr::helper {

// Exit codes, frozen for Phase 1e and later (Task 7's ElevatedDriverInstaller maps them).
enum ExitCode : int {
    kExitInstalled = 0,
    kExitInstalledRebootRequired = 1,
    kExitBadArguments = 2,
    kExitNotRtlInterface0 = 3,
    kExitNotElevated = 4,
    kExitDeviceNotPresent = 5,
    kExitNoInboxDriver = 6,
    kExitInstallFailed = 7,
    kExitAlreadyRunning = 8,
};

struct HelperArgs {
    bool dryRun = false;
    std::wstring instanceId;
};

// The whole command line, program name first (GetCommandLineW), split with CommandLineToArgvW. Accepts exactly
//   <exe> --install-winusb <id>
//   <exe> --dry-run --install-winusb <id>
// with a non-empty id. Anything else (unknown, missing or extra arguments) is nullopt.
std::optional<HelperArgs> parseArgs(const wchar_t* commandLine);

// The same rule as C# DriverInstanceId.IsSafe:
//   ^USB\\VID_[0-9A-F]{4}&PID_[0-9A-F]{4}&MI_00\\[A-Za-z0-9&_.#{}-]{1,160}$  (case-insensitive), and no "..".
// &MI_00 is required, so the composite parent's instance id (USB\VID_v&PID_p\serial) is refused (R1).
bool isSafeInstanceId(std::wstring_view id);

// VID:PID of "USB\VID_vvvv&PID_pppp..." (a hardware id or an instance id), case-insensitive.
std::optional<std::pair<std::uint16_t, std::uint16_t>> parseVidPid(std::wstring_view id);

// The pair is in kRtlIds (rtl_ids.h).
bool isKnownRtl(std::uint16_t vid, std::uint16_t pid);

// R1: true only when
//   - some hardware id is exactly USB\VID_vvvv&PID_pppp&MI_00 (case-insensitive) with a known pair, and
//   - no hardware id is the bare USB\VID_vvvv&PID_pppp (the composite parent's id) or names another interface
//     (&MI_nn with nn != 00), and
//   - no compatible id is USB\COMPOSITE, and
//   - the service isn't usbccgp.
bool isRtlInterface0(const std::vector<std::wstring>& hardwareIds, const std::vector<std::wstring>& compatibleIds,
                     std::wstring_view service);

// The device part of the instance id (everything before its last backslash) equals one of the hardware ids
// (case-insensitive): the ids read from SetupAPI belong to the instance the caller named.
bool instanceIdMatchesHardwareIds(std::wstring_view instanceId, const std::vector<std::wstring>& hardwareIds);

// The full accept rule the elevated helper applies to what it reads itself after elevation, and the rule of
// tests/id_cases.txt: isSafeInstanceId && isRtlInterface0 && instanceIdMatchesHardwareIds.
bool acceptDevice(std::wstring_view instanceId, const std::vector<std::wstring>& hardwareIds,
                  const std::vector<std::wstring>& compatibleIds, std::wstring_view service);

// Step 1 of the exit-code order: parse (2), id syntax (2), VID:PID known (3). Returns 0 and fills `out` when the
// helper may go on.
int preflight(const wchar_t* commandLine, HelperArgs& out);

// Splits a REG_MULTI_SZ buffer (count wchar_t, may lack its terminators) into strings; empty strings end the list.
std::vector<std::wstring> splitMultiSz(const wchar_t* buffer, std::size_t count);

bool equalsIgnoreCase(std::wstring_view a, std::wstring_view b);

}  // namespace zeesdr::helper
