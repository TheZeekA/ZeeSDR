// SPDX-License-Identifier: GPL-3.0-or-later
#include "rds_region.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace zeesdr::rds_region {

std::string windowsCountry() {
    wchar_t buf[16] = {};
    const int n = GetUserDefaultGeoName(buf, static_cast<int>(sizeof buf / sizeof buf[0]));
    if (n < 3) return {};  // two letters plus the terminator; anything else (a UN M.49 number) is not a country code
    std::string out;
    for (int i = 0; i < n - 1; i++) {
        if (buf[i] > 127) return {};
        out.push_back(static_cast<char>(buf[i]));
    }
    return out.size() == 2 ? out : std::string();
}

}  // namespace zeesdr::rds_region
