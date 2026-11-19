// SPDX-License-Identifier: GPL-3.0-or-later
// zsr_* basics through zeesdr_render.dll.
#include <gtest/gtest.h>

#include <string>

#include "zeesdr_render.h"

extern "C" uint32_t zsr_test_c_abi_version(void);  // abi_c_compile.c

TEST(Abi, VersionIs2) {
    EXPECT_TRUE(zsr_abi_version() == 2u && ZSR_ABI_VERSION == 2u);  // ABI v2 (Phase 3a)
    EXPECT_EQ(zsr_test_c_abi_version(), 2u);
}

TEST(Abi, LastErrorEmptyInitially) {
    ASSERT_NE(zsr_last_error(), nullptr);
    EXPECT_EQ(std::string(zsr_last_error()), "");
}
