// SPDX-License-Identifier: GPL-3.0-or-later
// The SetupAPI side of zeesdr-driver-helper.exe. Exercised only by the owner's [HW] check: no automated test installs
// a driver, and no test runs the helper without --dry-run.
#pragma once

#include <string>
#include <vector>

namespace zeesdr::helper {

// What SetupAPI reports for one device instance, read by the helper itself (never taken from the caller).
struct DeviceIds {
    std::vector<std::wstring> hardwareIds;   // SPDRP_HARDWAREID
    std::vector<std::wstring> compatibleIds; // SPDRP_COMPATIBLEIDS
    std::wstring service;                    // SPDRP_SERVICE (empty when none)
};

// True when the instance is present now (CM_Locate_DevNodeW with CM_LOCATE_DEVNODE_NORMAL).
bool isDevicePresent(const std::wstring& instanceId);

// Reads the ids of a present instance. False when the instance can't be opened.
bool readDeviceIds(const std::wstring& instanceId, DeviceIds& out);

// Installs the Microsoft inbox winusb.inf on the instance (Task 5 steps 1-7). Returns kExitInstalled,
// kExitInstalledRebootRequired, kExitNoInboxDriver or kExitInstallFailed; also kExitDeviceNotPresent or
// kExitNotRtlInterface0 when the R1 check, repeated on the element it opens, no longer holds (nothing changed).
// On 6 and 7 the device's class GUID is what it was before (R4).
int installWinUsb(const std::wstring& instanceId);

}  // namespace zeesdr::helper
