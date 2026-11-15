// SPDX-License-Identifier: GPL-3.0-or-later
#include <gtest/gtest.h>

// Placeholder until the engine API lands in Task 8. Once it does, this test will:
//   1. initialise the engine,
//   2. load every built module and create one instance of each,
//   3. for every owner in settings().owners(), fetch its descriptors and assert
//      lintOwner(owner, descriptors) is empty (printing each LintError on failure).
// Task 8 Step 5 removes the GTEST_SKIP below.
TEST(ModuleSchemas, AllLoadedModulesLintClean) {
    GTEST_SKIP() << "enabled in Task 8";
}
