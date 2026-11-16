// SPDX-License-Identifier: GPL-3.0-or-later
// ZeeSDR addition (not upstream): decides which recording paths the file source may open by itself at start-up.
// Opening \\host\share\... (or any NT/device-namespace spelling of it) makes Windows connect to that host and offer
// the user's credentials; a config file must not trigger that. An allowlist, not a blocklist: only plain local drive
// paths are opened at start-up, everything else waits for the first Start (an explicit user action). Free of the
// module and the engine so it can be unit-tested (engine/tests/test_file_source.cpp).
#pragma once
#include <string>

namespace zeesdr {

// True only for an absolute path on a drive letter: "X:\..." / "X:/..." or the long-path form "\\?\X:\..."
// ("//?/X:/..."). Everything else is false: UNC (\\host\..., //host/...), \\?\UNC\..., \\.\..., \??\..., drive-relative
// ("X:file"), rooted ("\dir\...") and relative paths. (A drive letter the user mapped to a share is a drive path.)
inline bool isLocalDrivePath(const std::string& p) {
    auto sep = [](char c) { return c == '\\' || c == '/'; };
    auto letter = [](char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); };
    auto driveAt = [&](size_t i) { return p.size() > i + 2 && letter(p[i]) && p[i + 1] == ':' && sep(p[i + 2]); };
    if (driveAt(0)) { return true; }
    return p.size() >= 4 && sep(p[0]) && sep(p[1]) && p[2] == '?' && sep(p[3]) && driveAt(4);
}

} // namespace zeesdr
