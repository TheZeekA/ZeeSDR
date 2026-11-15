// SPDX-License-Identifier: GPL-3.0-or-later
// ZeeSDR addition (not upstream): the device list, the choice of device at start, the device setting's options, the
// config repair and the stored-gain rules, free of librtlsdr so the decisions can be unit-tested
// (engine/tests/test_rtl_sdr.cpp).
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <optional>
#include <string>
#include <vector>
#include <json.hpp>

namespace zeesdr {

struct RtlDevInfo {
    std::string key;    // setting value: the serial number, or "index:N" when it cannot be read or is empty
    std::string label;  // for the user
    bool identified = true;  // false: librtlsdr could not read its USB strings (typically: another program holds it)
};

struct StartChoice {
    int index = -1;         // position in the list to open, -1 when `error` says why not
    std::string error;      // message for the user, "" when index is valid
    bool switched = false;  // the selected dongle is missing and this other one is used instead
};

inline const char* noDeviceMessage() {
    return "No RTL-SDR found. Plug it in, and if this is the first time, install the WinUSB driver (Zadig).";
}
inline const char* inUseMessage() {
    return "Your RTL-SDR seems to be in use by another program (SDR#, SDR++, rtl_tcp). Close it and press Start again.";
}

// True when some listed device exists but could not be identified (see RtlDevInfo::identified).
inline bool hasUnidentified(const std::vector<RtlDevInfo>& devs) {
    for (const auto& d : devs)
        if (!d.identified) return true;
    return false;
}

// Which device start() opens. `selectedKey` is the saved/selected device ("" = none chosen yet).
//  - empty list: nothing plugged in;
//  - nothing chosen yet: the first identified device (else the first one);
//  - chosen device present: it;
//  - chosen device missing but an unidentified device exists: that is almost certainly the chosen dongle held by
//    another program, so say so instead of "plug it back in";
//  - chosen device missing and exactly one (identified) dongle plugged in: use that one (`switched`);
//  - chosen device missing otherwise (several others): not connected, the user chooses.
inline StartChoice chooseForStart(const std::vector<RtlDevInfo>& devs, const std::string& selectedKey) {
    if (devs.empty()) return {-1, noDeviceMessage()};
    if (selectedKey.empty()) {
        for (size_t i = 0; i < devs.size(); i++)
            if (devs[i].identified) return {(int)i, ""};
        return {0, ""};
    }
    for (size_t i = 0; i < devs.size(); i++)
        if (devs[i].key == selectedKey) return {(int)i, ""};
    if (hasUnidentified(devs)) return {-1, inUseMessage()};
    if (devs.size() == 1) return {0, "", true};
    return {-1, "The selected RTL-SDR (" + selectedKey + ") is not connected. Plug it back in, or choose another one in Device."};
}

// Options of the "device" setting: every listed dongle; the selected key when it is not listed (unplugged or busy),
// so the published value is always an option; the "No RTL-SDR found" placeholder when there is nothing else.
struct DeviceOption {
    std::string value, label;
};
inline std::vector<DeviceOption> deviceOptions(const std::vector<RtlDevInfo>& devs, const std::string& selectedKey) {
    std::vector<DeviceOption> out;
    bool selectedListed = selectedKey.empty();
    for (const auto& d : devs) {
        out.push_back({d.key, d.label});
        if (d.key == selectedKey) selectedListed = true;
    }
    if (!selectedListed) out.push_back({selectedKey, selectedKey + " (not found: unplugged or in use by another program)"});
    if (out.empty()) out.push_back({"", "No RTL-SDR found. Plug one in and use Refresh devices."});
    return out;
}

// _INIT_'s repair of rtl_sdr_config.json (older or hand-edited configs): not an object -> defaults; "device" must be
// a string (upstream stored "device": 0) else ""; "devices" an object else {}. Other keys are left alone.
inline void repairRtlConfig(nlohmann::json& conf) {
    if (!conf.is_object()) conf = nlohmann::json::object();
    if (!conf["device"].is_string()) conf["device"] = "";
    if (!conf["devices"].is_object()) conf["devices"] = nlohmann::json::object();
}

// Index of the gain table entry (tenths of dB) nearest to `tenths`. `gains` must not be empty.
inline int nearestGainIndex(const std::vector<int>& gains, int tenths) {
    int best = 0;
    for (int i = 1; i < (int)gains.size(); i++) {
        if (std::abs(gains[i] - tenths) < std::abs(gains[best] - tenths)) best = i;
    }
    return best;
}

// The gain stored for a device (its config entry: "gainDb", or upstream's index "gain"), resolved against `table`.
// With the device's own table (`tableFromDevice`) the value is snapped and written back as "gainDb" (`writeBack`).
// Without it (device absent or unreadable: the default table) the stored value is kept as is: `gainId` is only for
// display, and the stored value is remembered as pending, to be resolved on the real table when the device is opened
// (applyPendingGain), so a value outside the default range (FC0013: -9.9 dB) or an index into another table survives.
struct StoredGain {
    int gainId = 0;
    std::optional<int> pendingTenths;  // stored "gainDb" in tenths, not yet resolved on the device's table
    std::optional<int> pendingIndex;   // stored upstream index, not yet resolved on the device's table
    bool writeBack = true;
};
inline StoredGain loadStoredGain(const std::vector<int>& table, bool tableFromDevice, const nlohmann::json& entry) {
    auto num = [&](const char* k, double& out) {
        if (!entry.is_object() || !entry.contains(k) || !entry[k].is_number()) return false;
        out = entry[k].get<double>();
        return std::isfinite(out);
    };
    StoredGain g;
    g.writeBack = tableFromDevice;
    g.gainId = nearestGainIndex(table, 300);
    double v;
    if (num("gainDb", v)) {
        const int tenths = (int)std::lround(std::clamp(v, -1000.0, 1000.0) * 10.0);  // clamped first: lround of a huge value is undefined
        g.gainId = nearestGainIndex(table, tenths);
        if (!tableFromDevice) g.pendingTenths = tenths;
    }
    else if (num("gain", v) && v == std::floor(v)) {
        // config written by upstream SDR++: "gain" is an index into the device's gain table
        const int idx = (int)std::clamp(v, 0.0, 1000.0);  // clamp before the cast
        if (tableFromDevice) g.gainId = std::min(idx, (int)table.size() - 1);
        else g.pendingIndex = idx;
    }
    return g;
}
// The gain index on the device's real `table` once it is opened: the pending stored value if any, else the current
// step `currentTenths` as far as the table allows.
inline int applyPendingGain(const std::vector<int>& table, const StoredGain& pending, int currentTenths) {
    if (pending.pendingTenths) return nearestGainIndex(table, *pending.pendingTenths);
    if (pending.pendingIndex) return std::min(*pending.pendingIndex, (int)table.size() - 1);
    return nearestGainIndex(table, currentTenths);
}

}  // namespace zeesdr
