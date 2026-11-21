// SPDX-License-Identifier: GPL-3.0-or-later
// ZeeSDR (owner request, beta.6): the RDS region's default follows the Windows region. RBDS (the North American variant
// of RDS) is used in the United States, Canada and Mexico; RDS everywhere else. The setting's values stay upstream's
// config keys "eu" and "na"; only the labels say what they mean ("Most of the world (RDS)", "North America (RBDS)").
#pragma once
#include <string>
#include <string_view>

namespace zeesdr::rds_region {

// "na" for US, CA and MX (ISO 3166 two-letter codes, any case), else "eu". Pure.
inline std::string forCountry(std::string_view iso2) {
    auto up = [](char c) { return (c >= 'a' && c <= 'z') ? static_cast<char>(c - 'a' + 'A') : c; };
    std::string c;
    for (char ch : iso2) c.push_back(up(ch));
    return c == "US" || c == "CA" || c == "MX" ? "na" : "eu";
}

// The Windows region's two-letter code (GetUserDefaultGeoName), "" when unknown. rds_region.cpp.
std::string windowsCountry();

// forCountry(windowsCountry())
inline std::string systemDefault() { return forCountry(windowsCountry()); }

}  // namespace zeesdr::rds_region
