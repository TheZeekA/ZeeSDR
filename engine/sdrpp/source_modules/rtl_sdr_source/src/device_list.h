// SPDX-License-Identifier: GPL-3.0-or-later
// ZeeSDR addition (not upstream): the device list and the choice of device at start, free of librtlsdr so the
// decisions can be unit-tested (engine/tests/test_rtl_sdr.cpp).
#pragma once
#include <string>
#include <vector>

namespace zeesdr {

struct RtlDevInfo {
    std::string key;    // setting value: the serial number, or "index:N" when it cannot be read or is empty
    std::string label;  // for the user
    bool identified = true;  // false: librtlsdr could not read its USB strings (typically: another program holds it)
};

struct StartChoice {
    int index = -1;     // position in the list to open, -1 when `error` says why not
    std::string error;  // message for the user, "" when index is valid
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
//  - chosen device missing otherwise: not connected.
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
    return {-1, "The selected RTL-SDR (" + selectedKey + ") is not connected. Plug it back in, or choose another one in Device."};
}

}  // namespace zeesdr
