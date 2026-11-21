// SPDX-License-Identifier: GPL-3.0-or-later
// zsr_* basics through zeesdr_render.dll.
#include <gtest/gtest.h>

#include <string>

#include "zeesdr_render.h"

extern "C" uint32_t zsr_test_c_abi_version(void);  // abi_c_compile.c

TEST(Abi, VersionIs3) {
    EXPECT_TRUE(zsr_abi_version() == 3u && ZSR_ABI_VERSION == 3u);  // ABI v3 (Phase 3c): chip card, SELECT_VFO
    EXPECT_EQ(static_cast<int>(ZSR_REQ_SELECT_VFO), 8);
    EXPECT_EQ(zsr_test_c_abi_version(), 3u);
}

TEST(Abi, LastErrorEmptyInitially) {
    ASSERT_NE(zsr_last_error(), nullptr);
    EXPECT_EQ(std::string(zsr_last_error()), "");
}

// Renderer ABI v3: the wheel mode option
TEST(Abi, WheelModeValidated) {
    EXPECT_EQ(static_cast<int>(ZSR_REQ_TUNE_STEP), 9);
    EXPECT_EQ(zsr_set_wheel_mode(nullptr, ZSR_WHEEL_TUNE), ZSR_ERR_INVALID_ARG);
}

// Owner bug (beta.5, wheel lag): the wheel step option (additive in ABI v3)
TEST(Abi, WheelStepValidated) {
    EXPECT_EQ(zsr_set_wheel_step(nullptr, 12500), ZSR_ERR_INVALID_ARG);
}
