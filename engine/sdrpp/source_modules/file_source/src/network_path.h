// SPDX-License-Identifier: GPL-3.0-or-later
// ZeeSDR addition (not upstream): tells a network (UNC) path from a local one, so the file source never opens a
// recording on a network share by itself at start-up (opening \\host\share\... makes Windows connect to that host and
// offer the user's credentials; a config file must not trigger that). Free of the module and the engine so it can be
// unit-tested (engine/tests/test_file_source.cpp).
#pragma once
#include <string>

namespace zeesdr {

// True for a path that may reach another machine: \\host\share\..., //host/share/..., \\?\UNC\host\..., and the
// device namespaces \\.\... / \\?\... unless they name a local drive (\\?\C:\...). '/' and '\' are interchangeable.
// Plain local paths (C:\..., relative paths) are false.
inline bool isNetworkPath(const std::string& p) {
    auto sep = [](char c) { return c == '\\' || c == '/'; };
    if (p.size() < 2 || !sep(p[0]) || !sep(p[1])) { return false; }
    if (p.size() >= 4 && (p[2] == '?' || p[2] == '.') && sep(p[3])) {
        const std::string rest = p.substr(4);
        const bool drive = rest.size() >= 2 && ((rest[0] >= 'A' && rest[0] <= 'Z') || (rest[0] >= 'a' && rest[0] <= 'z')) &&
                           rest[1] == ':';
        return !drive;
    }
    return true;
}

} // namespace zeesdr
