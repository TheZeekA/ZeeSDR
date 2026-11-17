// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/json_guard.h"

namespace zsr {

namespace {
// Length of the valid UTF-8 sequence at s[i], or 0 if invalid.
size_t utf8Len(std::string_view s, size_t i) {
    auto b = [&](size_t k) { return static_cast<unsigned char>(s[k]); };
    unsigned char c = b(i);
    if (c < 0x80) return 1;
    auto cont = [&](size_t k) { return k < s.size() && (b(k) & 0xC0) == 0x80; };
    if (c >= 0xC2 && c <= 0xDF) return cont(i + 1) ? 2 : 0;
    if (c >= 0xE0 && c <= 0xEF) {
        if (!cont(i + 1) || !cont(i + 2)) return 0;
        if (c == 0xE0 && b(i + 1) < 0xA0) return 0;  // overlong
        if (c == 0xED && b(i + 1) > 0x9F) return 0;  // surrogates
        return 3;
    }
    if (c >= 0xF0 && c <= 0xF4) {
        if (!cont(i + 1) || !cont(i + 2) || !cont(i + 3)) return 0;
        if (c == 0xF0 && b(i + 1) < 0x90) return 0;  // overlong
        if (c == 0xF4 && b(i + 1) > 0x8F) return 0;  // > U+10FFFF
        return 4;
    }
    return 0;
}
}  // namespace

bool checkJsonInput(std::string_view json, size_t maxBytes, int maxDepth, std::string& err) {
    if (json.size() > maxBytes) {
        err = "JSON input is too large";
        return false;
    }
    int depth = 0;
    bool inString = false, escape = false;
    for (size_t i = 0; i < json.size();) {
        size_t n = utf8Len(json, i);
        if (n == 0) {
            err = "JSON input is not valid UTF-8";
            return false;
        }
        if (n > 1) {
            i += n;
            continue;
        }
        char c = json[i++];
        if (inString) {
            if (escape) escape = false;
            else if (c == '\\') escape = true;
            else if (c == '"') inString = false;
        } else if (c == '"') {
            inString = true;
        } else if (c == '[' || c == '{') {
            if (++depth > maxDepth) {
                err = "JSON input is nested too deeply";
                return false;
            }
        } else if (c == ']' || c == '}') {
            if (depth > 0) --depth;
        }
    }
    return true;
}

}  // namespace zsr
