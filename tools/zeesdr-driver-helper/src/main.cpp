// SPDX-License-Identifier: GPL-3.0-or-later
// zeesdr-driver-helper.exe: binds the Microsoft inbox WinUSB driver to one RTL-SDR interface-0 instance.
//
//   zeesdr-driver-helper.exe --install-winusb "<instance id>"
//   zeesdr-driver-helper.exe --dry-run --install-winusb "<instance id>"   (validate and look up only)
//
// ZeeSDR starts it only through ShellExecuteEx "runas" right after the user clicks Install driver. Its exit codes
// (helper_logic.h ExitCode, 0-8) and these arguments are frozen. Order of checks:
//   1. parse (2), instance-id syntax (2), known VID:PID (3)
//   2. --dry-run: presence (5) and the hardware-id check (3), then exit 0; nothing is changed
//   3. elevation (4)
//   4. the Global\ZeeSDR.DriverHelper mutex (8)
//   5. presence (5) and the hardware-id re-check from SetupAPI, read here and never taken from the caller (3)
//   6. install (0/1/6/7)
// No window, no files read, nothing written except the driver change.
#include <windows.h>

#include <delayimp.h>

#include <cstring>
#include <string>

#include "helper_logic.h"

extern "C" IMAGE_DOS_HEADER __ImageBase;
#include "install_winusb.h"

using namespace zeesdr::helper;

namespace {

bool isElevated() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    TOKEN_ELEVATION elevation{};
    DWORD size = 0;
    const BOOL ok = GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &size);
    CloseHandle(token);
    return ok && size == sizeof(elevation) && elevation.TokenIsElevated != 0;
}

// The DLL name exactly as this image's delay-import table spells it (the linker keeps the import library's
// spelling, e.g. "CFGMGR32.dll", and __HrLoadAllImportsForDll compares it case-sensitively), or null.
const char* delayImportName(const char* dll) {
    const auto* base = reinterpret_cast<const BYTE*>(&__ImageBase);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + __ImageBase.e_lfanew);
    const IMAGE_DATA_DIRECTORY& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT];
    if (dir.VirtualAddress == 0) return nullptr;
    for (const auto* d = reinterpret_cast<const IMAGE_DELAYLOAD_DESCRIPTOR*>(base + dir.VirtualAddress);
         d->DllNameRVA != 0; ++d) {
        const char* name = reinterpret_cast<const char*>(base + d->DllNameRVA);
        if (_stricmp(name, dll) == 0) return name;
    }
    return nullptr;
}

// Resolves every import of a delay-loaded system DLL now, so a load failure is a clean exit before any change
// instead of a delay-load exception in the middle of an install.
bool resolveDelayLoaded(const char* dll) {
    const char* name = delayImportName(dll);
    return name != nullptr && SUCCEEDED(__HrLoadAllImportsForDll(name));
}

// The device is present and is an RTL-SDR interface 0, by what SetupAPI says about it (R1).
int checkDevice(const std::wstring& instanceId) {
    if (!isDevicePresent(instanceId)) return kExitDeviceNotPresent;
    DeviceIds ids;
    if (!readDeviceIds(instanceId, ids)) return kExitDeviceNotPresent;
    if (!acceptDevice(instanceId, ids.hardwareIds, ids.compatibleIds, ids.service)) return kExitNotRtlInterface0;
    return 0;
}

// One install at a time, across sessions. Any unprivileged process can create or hold Global\ZeeSDR.DriverHelper first
// (named kernel objects in Global\ aren't reserved), which makes every install exit with "already running" (8). That
// is a denial of service only: squatting the name gives no control over what this elevated process does, and the user
// still has the Zadig steps. Accepted; not worth a private namespace or a restrictive DACL here.
class SingleInstance {
public:
    SingleInstance() : mutex_(CreateMutexW(nullptr, FALSE, L"Global\\ZeeSDR.DriverHelper")) {
        if (mutex_ == nullptr) return;  // can't create or open it: treat as held by another install
        const DWORD wait = WaitForSingleObject(mutex_, 0);
        owned_ = wait == WAIT_OBJECT_0 || wait == WAIT_ABANDONED;
    }
    ~SingleInstance() {
        if (owned_) ReleaseMutex(mutex_);
        if (mutex_ != nullptr) CloseHandle(mutex_);
    }
    SingleInstance(const SingleInstance&) = delete;
    SingleInstance& operator=(const SingleInstance&) = delete;
    bool owned() const { return owned_; }

private:
    HANDLE mutex_;
    bool owned_ = false;
};

int run() {
    HelperArgs args;
    if (const int rc = preflight(GetCommandLineW(), args); rc != 0) return rc;

    if (!resolveDelayLoaded("cfgmgr32.dll")) return kExitInstallFailed;  // nothing changed

    if (args.dryRun) return checkDevice(args.instanceId);

    if (!isElevated()) return kExitNotElevated;

    SingleInstance single;
    if (!single.owned()) return kExitAlreadyRunning;

    if (const int rc = checkDevice(args.instanceId); rc != 0) return rc;

    if (!resolveDelayLoaded("newdev.dll")) return kExitInstallFailed;  // nothing changed
    return installWinUsb(args.instanceId);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    // First: every later LoadLibrary (including the delay-loaded cfgmgr32.dll and newdev.dll) searches System32
    // only. Static imports are already restricted by /DEPENDENTLOADFLAG:0x800 (R10).
    if (!SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32)) return kExitInstallFailed;
    HeapSetInformation(nullptr, HeapEnableTerminationOnCorruption, nullptr, 0);
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    return run();
}
