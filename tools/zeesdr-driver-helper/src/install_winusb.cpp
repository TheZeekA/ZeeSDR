// SPDX-License-Identifier: GPL-3.0-or-later
// Installs the Microsoft-signed inbox winusb.inf on one RTL-SDR interface-0 instance (Task 5 install steps 1-7).
// The WinUSB node is chosen by INF path and the USB\MS_COMP_WINUSB hardware id, never by a localized display string
// (R3). The device's class GUID is written only after the node has been found, and is restored on any later
// failure (R4). cfgmgr32.dll and newdev.dll are delay-loaded (R10); main.cpp resolves them before any change.
#include "install_winusb.h"

#include <windows.h>

#include <cfgmgr32.h>
#include <newdev.h>
#include <setupapi.h>

#include <cstddef>
#include <cstdint>
#include <cwchar>
#include <string>
#include <vector>

#include "helper_logic.h"

namespace zeesdr::helper {
namespace {

// GUID_DEVCLASS_USBDEVICE ("USBDevice", the class of winusb.inf), spelled out so devguid.h/initguid.h and ole32's
// GUID formatting aren't needed.
constexpr GUID kUsbDeviceClass = {0x88bae032, 0x5a81, 0x49f0, {0xbc, 0x3d, 0xa4, 0xff, 0x13, 0x82, 0x16, 0xd6}};
constexpr wchar_t kUsbDeviceClassString[] = L"{88BAE032-5A81-49f0-BC3D-A4FF138216D6}";
constexpr wchar_t kWinUsbHardwareId[] = L"USB\\MS_COMP_WINUSB";
constexpr DWORD kMaxPropertyBytes = 64 * 1024;

class DevInfoSet {
public:
    explicit DevInfoSet(HDEVINFO h) : h_(h) {}
    ~DevInfoSet() {
        if (valid()) SetupDiDestroyDeviceInfoList(h_);
    }
    DevInfoSet(const DevInfoSet&) = delete;
    DevInfoSet& operator=(const DevInfoSet&) = delete;
    bool valid() const { return h_ != INVALID_HANDLE_VALUE && h_ != nullptr; }
    HDEVINFO get() const { return h_; }

private:
    HDEVINFO h_;
};

// <GetSystemWindowsDirectoryW>\INF\winusb.inf, or empty when it doesn't fit DriverPath (MAX_PATH).
std::wstring inboxWinUsbInfPath() {
    wchar_t dir[MAX_PATH] = {};
    const UINT n = GetSystemWindowsDirectoryW(dir, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return {};
    std::wstring path(dir, n);
    if (!path.empty() && path.back() == L'\\') path.pop_back();
    path += L"\\INF\\winusb.inf";
    if (path.size() >= MAX_PATH) return {};
    return path;
}

// Makes driver searches on (set, dev) look only at the one INF (dev may be null: the set's global class list).
bool useSingleInf(HDEVINFO set, PSP_DEVINFO_DATA dev, const std::wstring& infPath) {
    SP_DEVINSTALL_PARAMS_W params{};
    params.cbSize = sizeof(params);
    if (!SetupDiGetDeviceInstallParamsW(set, dev, &params)) return false;
    params.Flags |= DI_ENUMSINGLEINF;
    params.FlagsEx |= DI_FLAGSEX_ALLOWEXCLUDEDDRVS;
    if (wcscpy_s(params.DriverPath, MAX_PATH, infPath.c_str()) != 0) return false;
    return SetupDiSetDeviceInstallParamsW(set, dev, &params) != FALSE;
}

// Finds the node whose InfFileName is the inbox winusb.inf and whose ids include USB\MS_COMP_WINUSB. Description
// and ProviderName are localized and never compared (R3).
bool findWinUsbNode(HDEVINFO set, PSP_DEVINFO_DATA dev, const std::wstring& infPath, SP_DRVINFO_DATA_W& found) {
    for (DWORD i = 0;; ++i) {
        SP_DRVINFO_DATA_W drv{};
        drv.cbSize = sizeof(drv);
        if (!SetupDiEnumDriverInfoW(set, dev, SPDIT_CLASSDRIVER, i, &drv)) return false;  // ERROR_NO_MORE_ITEMS

        DWORD need = 0;
        SetupDiGetDriverInfoDetailW(set, dev, &drv, nullptr, 0, &need);
        if (need < sizeof(SP_DRVINFO_DETAIL_DATA_W) || need > kMaxPropertyBytes) continue;
        std::vector<std::uint64_t> storage((need + sizeof(std::uint64_t) - 1) / sizeof(std::uint64_t));
        auto* detail = reinterpret_cast<PSP_DRVINFO_DETAIL_DATA_W>(storage.data());
        detail->cbSize = sizeof(SP_DRVINFO_DETAIL_DATA_W);
        if (!SetupDiGetDriverInfoDetailW(set, dev, &drv, detail, need, nullptr)) continue;

        const std::size_t infLen = wcsnlen(detail->InfFileName, MAX_PATH);
        if (!equalsIgnoreCase(std::wstring_view(detail->InfFileName, infLen), infPath)) continue;

        // HardwareID holds the node's hardware id (when CompatIDsOffset > 1) followed by its compatible ids.
        const std::size_t idChars = (need - offsetof(SP_DRVINFO_DETAIL_DATA_W, HardwareID)) / sizeof(wchar_t);
        std::vector<std::wstring> ids;
        if (detail->CompatIDsOffset > 1 && detail->CompatIDsOffset <= idChars) {
            ids = splitMultiSz(detail->HardwareID, detail->CompatIDsOffset);
        }
        if (detail->CompatIDsLength > 0 && detail->CompatIDsOffset < idChars) {
            const std::size_t avail = idChars - detail->CompatIDsOffset;
            const std::size_t len = detail->CompatIDsLength < avail ? detail->CompatIDsLength : avail;
            for (auto& id : splitMultiSz(detail->HardwareID + detail->CompatIDsOffset, len)) ids.push_back(std::move(id));
        }
        for (const auto& id : ids) {
            if (equalsIgnoreCase(id, kWinUsbHardwareId)) {
                found = drv;
                return true;
            }
        }
    }
}

// Reads a string or multi-sz device property. `present` is false (and the call succeeds) when it isn't set.
bool readProperty(HDEVINFO set, PSP_DEVINFO_DATA dev, DWORD property, DWORD expectedType,
                  std::vector<wchar_t>& value, bool& present) {
    value.clear();
    present = false;
    DWORD type = 0, need = 0;
    if (!SetupDiGetDeviceRegistryPropertyW(set, dev, property, &type, nullptr, 0, &need)) {
        const DWORD err = GetLastError();
        if (err == ERROR_INVALID_DATA) return true;  // not set
        if (err != ERROR_INSUFFICIENT_BUFFER) return false;
    }
    if (need == 0) return true;
    if (need > kMaxPropertyBytes) return false;
    std::vector<wchar_t> buf(need / sizeof(wchar_t) + 2, L'\0');  // room for missing terminators
    if (!SetupDiGetDeviceRegistryPropertyW(set, dev, property, &type, reinterpret_cast<PBYTE>(buf.data()), need,
                                           nullptr)) {
        return false;
    }
    if (type != expectedType) return false;
    value = std::move(buf);
    present = true;
    return true;
}

// Restores the device's original SPDRP_CLASSGUID unless disarmed (R4).
class ClassGuidRestore {
public:
    ClassGuidRestore(HDEVINFO set, SP_DEVINFO_DATA& dev) : set_(set), dev_(dev) {}
    ~ClassGuidRestore() { restore(); }
    ClassGuidRestore(const ClassGuidRestore&) = delete;
    ClassGuidRestore& operator=(const ClassGuidRestore&) = delete;

    bool remember() {
        std::vector<wchar_t> value;
        if (!readProperty(set_, &dev_, SPDRP_CLASSGUID, REG_SZ, value, hadOriginal_)) return false;
        if (hadOriginal_) original_.assign(value.data(), wcsnlen(value.data(), value.size()));
        return true;
    }
    void arm() { armed_ = true; }
    void disarm() { armed_ = false; }
    void restore() {
        if (!armed_) return;
        armed_ = false;
        if (hadOriginal_) {
            SetupDiSetDeviceRegistryPropertyW(set_, &dev_, SPDRP_CLASSGUID,
                                              reinterpret_cast<const BYTE*>(original_.c_str()),
                                              static_cast<DWORD>((original_.size() + 1) * sizeof(wchar_t)));
        } else {
            SetupDiSetDeviceRegistryPropertyW(set_, &dev_, SPDRP_CLASSGUID, nullptr, 0);  // deletes it
        }
    }

private:
    HDEVINFO set_;
    SP_DEVINFO_DATA& dev_;
    std::wstring original_;
    bool hadOriginal_ = false;
    bool armed_ = false;
};

bool openDevice(HDEVINFO set, const std::wstring& instanceId, SP_DEVINFO_DATA& dev) {
    dev = SP_DEVINFO_DATA{};
    dev.cbSize = sizeof(dev);
    return SetupDiOpenDeviceInfoW(set, instanceId.c_str(), nullptr, 0, &dev) != FALSE;
}

}  // namespace

bool isDevicePresent(const std::wstring& instanceId) {
    DEVINST devInst = 0;
    return CM_Locate_DevNodeW(&devInst, const_cast<DEVINSTID_W>(instanceId.c_str()), CM_LOCATE_DEVNODE_NORMAL) ==
           CR_SUCCESS;
}

namespace {

bool readIds(HDEVINFO set, PSP_DEVINFO_DATA dev, DeviceIds& out) {
    out = DeviceIds{};
    std::vector<wchar_t> value;
    bool present = false;
    if (!readProperty(set, dev, SPDRP_HARDWAREID, REG_MULTI_SZ, value, present)) return false;
    if (present) out.hardwareIds = splitMultiSz(value.data(), value.size());
    if (!readProperty(set, dev, SPDRP_COMPATIBLEIDS, REG_MULTI_SZ, value, present)) return false;
    if (present) out.compatibleIds = splitMultiSz(value.data(), value.size());
    if (!readProperty(set, dev, SPDRP_SERVICE, REG_SZ, value, present)) return false;
    if (present) out.service.assign(value.data(), wcsnlen(value.data(), value.size()));
    return true;
}

}  // namespace

bool readDeviceIds(const std::wstring& instanceId, DeviceIds& out) {
    out = DeviceIds{};
    DevInfoSet set(SetupDiCreateDeviceInfoList(nullptr, nullptr));
    if (!set.valid()) return false;
    SP_DEVINFO_DATA dev{};
    if (!openDevice(set.get(), instanceId, dev)) return false;
    return readIds(set.get(), &dev, out);
}

int installWinUsb(const std::wstring& instanceId) {
    // 1. The device, in a set of its own.
    const std::wstring infPath = inboxWinUsbInfPath();
    if (infPath.empty()) return kExitInstallFailed;
    DevInfoSet set(SetupDiCreateDeviceInfoList(nullptr, nullptr));
    if (!set.valid()) return kExitInstallFailed;
    SP_DEVINFO_DATA dev{};
    if (!openDevice(set.get(), instanceId, dev)) return kExitDeviceNotPresent;
    // The R1 check again, on the very element that will be installed (main.cpp already checked a separate open).
    DeviceIds ids;
    if (!readIds(set.get(), &dev, ids)) return kExitDeviceNotPresent;
    if (!acceptDevice(instanceId, ids.hardwareIds, ids.compatibleIds, ids.service)) return kExitNotRtlInterface0;

    // 2-4. Look in winusb.inf only, for the device's current class.
    if (!useSingleInf(set.get(), &dev, infPath)) return kExitInstallFailed;
    SP_DRVINFO_DATA_W drv{};
    bool found = SetupDiBuildDriverInfoList(set.get(), &dev, SPDIT_CLASSDRIVER) &&
                 findWinUsbNode(set.get(), &dev, infPath, drv);

    ClassGuidRestore restore(set.get(), dev);
    if (!found) {
        // 5.1 The node in the USBDevice class, on a temporary set; nothing is written yet.
        SetupDiDestroyDriverInfoList(set.get(), &dev, SPDIT_CLASSDRIVER);
        {
            DevInfoSet probe(SetupDiCreateDeviceInfoList(&kUsbDeviceClass, nullptr));
            SP_DRVINFO_DATA_W probeDrv{};
            const bool inClass = probe.valid() && useSingleInf(probe.get(), nullptr, infPath) &&
                                 SetupDiBuildDriverInfoList(probe.get(), nullptr, SPDIT_CLASSDRIVER) &&
                                 findWinUsbNode(probe.get(), nullptr, infPath, probeDrv);
            if (!inClass) return kExitNoInboxDriver;  // 5.3: nothing written
        }
        // 5.2 Found: remember the original class, then move the device to USBDevice (restored on failure, R4).
        if (!restore.remember()) return kExitInstallFailed;
        restore.arm();
        if (!SetupDiSetDeviceRegistryPropertyW(set.get(), &dev, SPDRP_CLASSGUID,
                                               reinterpret_cast<const BYTE*>(kUsbDeviceClassString),
                                               sizeof(kUsbDeviceClassString))) {
            return kExitInstallFailed;  // restore runs
        }
        // The class change drops the device's driver lists; re-read the element and search again in the new class.
        SP_DEVINFO_DATA reread{};
        reread.cbSize = sizeof(reread);
        if (!SetupDiEnumDeviceInfo(set.get(), 0, &reread)) return kExitInstallFailed;
        dev = reread;
        if (!useSingleInf(set.get(), &dev, infPath)) return kExitInstallFailed;
        if (!SetupDiBuildDriverInfoList(set.get(), &dev, SPDIT_CLASSDRIVER) ||
            !findWinUsbNode(set.get(), &dev, infPath, drv)) {
            return kExitNoInboxDriver;  // restore runs
        }
    }

    // 6. Select and install. DiInstallDevice comes from newdev.dll (delay-loaded, resolved by main.cpp first).
    if (!SetupDiSetSelectedDriverW(set.get(), &dev, &drv)) return kExitInstallFailed;  // 7: restore runs
    BOOL reboot = FALSE;
    if (!DiInstallDevice(nullptr, set.get(), &dev, &drv, 0, &reboot)) return kExitInstallFailed;  // 7: restore runs
    restore.disarm();
    return reboot ? kExitInstalledRebootRequired : kExitInstalled;
}

}  // namespace zeesdr::helper
