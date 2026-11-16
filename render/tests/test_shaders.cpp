// SPDX-License-Identifier: GPL-3.0-or-later
// fxc output is embedded at build time (zsr_add_shader): the headers hold DXBC containers.
#include <windows.h>  // BYTE, used by the fxc /Fh headers

#include <gtest/gtest.h>

#include "g_clear_ps.h"
#include "g_fullscreen_vs.h"

namespace {
void expectDxbc(const BYTE* data, size_t size) {
    ASSERT_GT(size, 100u);
    EXPECT_EQ(data[0], 'D');
    EXPECT_EQ(data[1], 'X');
    EXPECT_EQ(data[2], 'B');
    EXPECT_EQ(data[3], 'C');
}
}  // namespace

TEST(Shaders, BytecodeEmbedded) {
    expectDxbc(g_fullscreen_vs, sizeof(g_fullscreen_vs));
    expectDxbc(g_clear_ps, sizeof(g_clear_ps));
}
