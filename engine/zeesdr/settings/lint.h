// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <string>
#include <vector>
#include <zeesdr/api.h>
#include <zeesdr/settings/descriptor.h>

namespace zeesdr {

struct LintError {
    std::string owner, key, message;
};

// Checks that every setting carries beginner-friendly help and valid visibility rules.
ZEESDR_API std::vector<LintError> lintOwner(const std::string& owner, const std::vector<SettingDescriptor>& descs);

}  // namespace zeesdr
