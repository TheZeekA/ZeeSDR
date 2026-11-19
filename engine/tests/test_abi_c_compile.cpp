// SPDX-License-Identifier: GPL-3.0-or-later
#include <gtest/gtest.h>

extern "C" int abi_c_compile_check(void);  // abi_c_compile.c, compiled as C

TEST(EngineAbiHeader, CompilesAsC) {
    EXPECT_EQ(abi_c_compile_check(), 15);
}
