// SPDX-License-Identifier: GPL-3.0-or-later
#include "helper_logic.h"

#include <windows.h>

#include <shellapi.h>

#include <memory>

#include "rtl_ids.h"

namespace zeesdr::helper {
namespace {

constexpr std::wstring_view kUsbVidPrefix = L"USB\\VID_";  // "USB\VID_vvvv&PID_pppp" is 21 characters
constexpr std::wstring_view kPidPart = L"&PID_";
constexpr std::wstring_view kMi00 = L"&MI_00";
constexpr std::wstring_view kMiPrefix = L"&MI_";
constexpr std::size_t kVidPidLength = 21;
constexpr std::size_t kMaxInstancePart = 160;

wchar_t foldAscii(wchar_t c) { return (c >= L'a' && c <= L'z') ? static_cast<wchar_t>(c - (L'a' - L'A')) : c; }

bool startsWithIgnoreCase(std::wstring_view s, std::wstring_view prefix) {
    return s.size() >= prefix.size() && equalsIgnoreCase(s.substr(0, prefix.size()), prefix);
}

int hexValue(wchar_t c) {
    if (c >= L'0' && c <= L'9') return c - L'0';
    if (c >= L'a' && c <= L'f') return c - L'a' + 10;
    if (c >= L'A' && c <= L'F') return c - L'A' + 10;
    return -1;
}

std::optional<std::uint16_t> hex4(std::wstring_view s) {
    if (s.size() != 4) return std::nullopt;
    unsigned v = 0;
    for (wchar_t c : s) {
        const int h = hexValue(c);
        if (h < 0) return std::nullopt;
        v = (v << 4) | static_cast<unsigned>(h);
    }
    return static_cast<std::uint16_t>(v);
}

bool isInstanceChar(wchar_t c) {
    return (c >= L'A' && c <= L'Z') || (c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9') || c == L'&' ||
           c == L'_' || c == L'.' || c == L'#' || c == L'{' || c == L'}' || c == L'-';
}

}  // namespace

bool equalsIgnoreCase(std::wstring_view a, std::wstring_view b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (foldAscii(a[i]) != foldAscii(b[i])) return false;
    }
    return true;
}

std::optional<HelperArgs> parseArgs(const wchar_t* commandLine) {
    // CommandLineToArgvW("") returns the current exe path, so an empty line is refused before splitting.
    if (commandLine == nullptr || *commandLine == L'\0') return std::nullopt;
    int argc = 0;
    std::unique_ptr<LPWSTR, decltype(&LocalFree)> argv(CommandLineToArgvW(commandLine, &argc), &LocalFree);
    if (!argv || argc < 1) return std::nullopt;
    std::vector<std::wstring> args;
    for (int i = 1; i < argc; ++i) args.emplace_back(argv.get()[i]);

    HelperArgs out;
    std::size_t at = 0;
    if (args.size() == 3 && args[0] == L"--dry-run") {
        out.dryRun = true;
        at = 1;
    } else if (args.size() != 2) {
        return std::nullopt;
    }
    if (args[at] != L"--install-winusb" || args[at + 1].empty()) return std::nullopt;
    out.instanceId = args[at + 1];
    return out;
}

std::optional<std::pair<std::uint16_t, std::uint16_t>> parseVidPid(std::wstring_view id) {
    if (id.size() < kVidPidLength || !startsWithIgnoreCase(id, kUsbVidPrefix)) return std::nullopt;
    const auto vid = hex4(id.substr(8, 4));
    if (!vid || !equalsIgnoreCase(id.substr(12, kPidPart.size()), kPidPart)) return std::nullopt;
    const auto pid = hex4(id.substr(17, 4));
    if (!pid) return std::nullopt;
    if (id.size() > kVidPidLength && id[kVidPidLength] != L'&' && id[kVidPidLength] != L'\\') return std::nullopt;
    return std::make_pair(*vid, *pid);
}

bool isKnownRtl(std::uint16_t vid, std::uint16_t pid) {
    for (const auto& id : kRtlIds) {
        if (id.vid == vid && id.pid == pid) return true;
    }
    return false;
}

bool isSafeInstanceId(std::wstring_view id) {
    if (!parseVidPid(id)) return false;
    std::wstring_view rest = id.substr(kVidPidLength);
    if (!startsWithIgnoreCase(rest, kMi00)) return false;
    rest.remove_prefix(kMi00.size());
    if (rest.empty() || rest[0] != L'\\') return false;
    rest.remove_prefix(1);
    if (rest.empty() || rest.size() > kMaxInstancePart) return false;
    for (wchar_t c : rest) {
        if (!isInstanceChar(c)) return false;
    }
    return id.find(L"..") == std::wstring_view::npos;
}

bool isRtlInterface0(const std::vector<std::wstring>& hardwareIds, const std::vector<std::wstring>& compatibleIds,
                     std::wstring_view service) {
    bool interface0 = false;
    for (const auto& hw : hardwareIds) {
        const auto vp = parseVidPid(hw);
        if (!vp) continue;
        const std::wstring_view rest = std::wstring_view(hw).substr(kVidPidLength);
        if (rest.empty()) return false;  // the bare USB\VID&PID id: the composite parent
        if (equalsIgnoreCase(rest, kMi00)) {
            if (isKnownRtl(vp->first, vp->second)) interface0 = true;
            continue;
        }
        // Any other interface number anywhere in an id (e.g. &REV_0100&MI_01) means another interface.
        for (std::size_t at = 0; at + kMiPrefix.size() <= rest.size(); ++at) {
            if (equalsIgnoreCase(rest.substr(at, kMiPrefix.size()), kMiPrefix) &&
                !equalsIgnoreCase(rest.substr(at, kMi00.size()), kMi00)) {
                return false;
            }
        }
    }
    for (const auto& compat : compatibleIds) {
        if (equalsIgnoreCase(compat, L"USB\\COMPOSITE")) return false;
    }
    if (equalsIgnoreCase(service, L"usbccgp")) return false;
    return interface0;
}

bool instanceIdMatchesHardwareIds(std::wstring_view instanceId, const std::vector<std::wstring>& hardwareIds) {
    const auto slash = instanceId.rfind(L'\\');
    if (slash == std::wstring_view::npos || slash == 0) return false;
    const std::wstring_view device = instanceId.substr(0, slash);
    for (const auto& hw : hardwareIds) {
        if (equalsIgnoreCase(device, hw)) return true;
    }
    return false;
}

bool acceptDevice(std::wstring_view instanceId, const std::vector<std::wstring>& hardwareIds,
                  const std::vector<std::wstring>& compatibleIds, std::wstring_view service) {
    return isSafeInstanceId(instanceId) && isRtlInterface0(hardwareIds, compatibleIds, service) &&
           instanceIdMatchesHardwareIds(instanceId, hardwareIds);
}

int preflight(const wchar_t* commandLine, HelperArgs& out) {
    auto args = parseArgs(commandLine);
    if (!args || !isSafeInstanceId(args->instanceId)) return kExitBadArguments;
    const auto vp = parseVidPid(args->instanceId);
    if (!vp || !isKnownRtl(vp->first, vp->second)) return kExitNotRtlInterface0;
    out = std::move(*args);
    return 0;
}

std::vector<std::wstring> splitMultiSz(const wchar_t* buffer, std::size_t count) {
    std::vector<std::wstring> out;
    if (buffer == nullptr) return out;
    std::size_t start = 0;
    while (start < count) {
        std::size_t end = start;
        while (end < count && buffer[end] != L'\0') ++end;
        if (end == start) break;  // an empty string ends the list
        out.emplace_back(buffer + start, end - start);
        start = end + 1;
    }
    return out;
}

}  // namespace zeesdr::helper
