// SPDX-License-Identifier: GPL-3.0-or-later
// Cheap pre-scan of untrusted JSON text before it reaches a parser. Pure C++.
#pragma once
#include <cstddef>
#include <string>
#include <string_view>

namespace zsr {

// Rejects (returns false, err set) input larger than maxBytes, invalid UTF-8 (overlong forms, surrogates, > U+10FFFF),
// or bracket nesting deeper than maxDepth. The depth scan is string-aware (brackets inside "..." and escapes are ignored).
bool checkJsonInput(std::string_view json, size_t maxBytes, int maxDepth, std::string& err);

}  // namespace zsr
