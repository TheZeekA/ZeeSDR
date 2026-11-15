// SPDX-License-Identifier: GPL-3.0-or-later
// Shared engine for zeesdr_module_tests: one zse_init per process (the engine is one-shot) with the real module
// DLLs from the build (ZEESDR_TEST_MODULES_DIR) and a non-ASCII config directory. ctest runs each test in its own
// process; a plain run of the executable runs them all against the same engine, so every test sets the values it
// relies on.
//
// Test files hook into start-up with static registrations (run before main, so before the environment's SetUp):
//   const bool reg = moduletest::onPreInit([](const fs::path& configDir) { ...write module configs... });
//   const bool reg2 = moduletest::onPostInit([] { ...read values right after zse_init... });
#pragma once
#include "abi_test_util.h"
#include <functional>

namespace moduletest {

namespace fs = std::filesystem;

bool onPreInit(std::function<void(const fs::path& configDir)> hook);  // returns true (for static registration)
bool onPostInit(std::function<void()> hook);                          // runs only if zse_init succeeded

const fs::path& root();  // temp root; the engine's config directory is root()/"config"
zse_status initResult();

// Current value of owner/key as JSON text, or "<status N>".
std::string value(const char* owner, const char* key);

}  // namespace moduletest

#undef REQUIRE_ENGINE  // abi_test_util.h defines the C ABI variant
#define REQUIRE_ENGINE() ASSERT_EQ(moduletest::initResult(), ZSE_OK) << "engine failed to initialise"
