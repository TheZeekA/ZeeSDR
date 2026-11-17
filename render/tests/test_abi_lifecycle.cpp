// SPDX-License-Identifier: GPL-3.0-or-later
// zsr_* lifecycle contract through zeesdr_render.dll (WARP unless ZSR_TEST_ADAPTER says otherwise).
#include <gtest/gtest.h>

#include <cmath>
#include <limits>
#include <string>
#include <vector>

#include "support/test_env.h"
#include "zeesdr_render.h"

using namespace zsr_test;

TEST(Abi, CreateRejectsBadDesc) {
    zsr_renderer* r = nullptr;
    EXPECT_EQ(zsr_create(nullptr, &r), ZSR_ERR_INVALID_ARG);
    EXPECT_EQ(r, nullptr);
    EXPECT_NE(std::string(zsr_last_error()), "");

    zsr_create_desc good = makeDesc(ZSR_TARGET_OFFSCREEN, nullptr, 64, 64);
    EXPECT_EQ(zsr_create(&good, nullptr), ZSR_ERR_INVALID_ARG);

    zsr_create_desc d = good;
    d.struct_size = sizeof(zsr_create_desc) - 4;
    EXPECT_EQ(zsr_create(&d, &r), ZSR_ERR_INVALID_ARG);
    EXPECT_EQ(r, nullptr);

    d = good;
    d.target_kind = 9;
    EXPECT_EQ(zsr_create(&d, &r), ZSR_ERR_INVALID_ARG);

    d = makeDesc(ZSR_TARGET_HWND, nullptr, 320, 200);
    EXPECT_EQ(zsr_create(&d, &r), ZSR_ERR_INVALID_ARG);
    EXPECT_NE(std::string(zsr_last_error()).find("HWND"), std::string::npos) << zsr_last_error();

    d = makeDesc(ZSR_TARGET_OFFSCREEN, nullptr, 0, 0);
    EXPECT_EQ(zsr_create(&d, &r), ZSR_ERR_INVALID_ARG);
    d = makeDesc(ZSR_TARGET_OFFSCREEN, nullptr, 64, 0);
    EXPECT_EQ(zsr_create(&d, &r), ZSR_ERR_INVALID_ARG);

    d = good;
    d.dpi_scale = std::numeric_limits<float>::quiet_NaN();
    EXPECT_EQ(zsr_create(&d, &r), ZSR_ERR_INVALID_ARG);
    d.dpi_scale = 0.0f;
    EXPECT_EQ(zsr_create(&d, &r), ZSR_ERR_INVALID_ARG);
    EXPECT_EQ(r, nullptr);

    // The good one works, and success clears the last error.
    ASSERT_EQ(zsr_create(&good, &r), ZSR_OK) << zsr_last_error();
    EXPECT_NE(r, nullptr);
    EXPECT_EQ(std::string(zsr_last_error()), "");
    zsr_destroy(r);
    zsr_destroy(nullptr);  // NULL is ok
}

TEST(Abi, OffscreenOnlyCalls) {
    HiddenWindow win(320, 200);
    ASSERT_NE(win.hwnd(), nullptr);
    zsr_create_desc d = makeDesc(ZSR_TARGET_HWND, win.hwnd(), 320, 200);
    zsr_renderer* r = nullptr;
    zsr_status st = zsr_create(&d, &r);
    if (st != ZSR_OK && !dwmCompositionEnabled()) GTEST_SKIP() << "DWM composition disabled";
    ASSERT_EQ(st, ZSR_OK) << zsr_last_error();
    EXPECT_EQ(zsr_render_frame(r, 0), ZSR_ERR_STATE);
    EXPECT_NE(std::string(zsr_last_error()), "");
    uint8_t px[16];
    size_t needed = 0;
    EXPECT_EQ(zsr_read_pixels(r, px, sizeof px, &needed, nullptr, nullptr), ZSR_ERR_STATE);
    zsr_destroy(r);
}

TEST(Abi, ReadPixelsBufferContract) {
    zsr_create_desc d = makeDesc(ZSR_TARGET_OFFSCREEN, nullptr, 40, 30);
    zsr_renderer* r = nullptr;
    ASSERT_EQ(zsr_create(&d, &r), ZSR_OK) << zsr_last_error();
    size_t needed = 7;
    std::vector<uint8_t> buf(40 * 30 * 4);
    EXPECT_EQ(zsr_read_pixels(r, buf.data(), buf.size(), &needed, nullptr, nullptr), ZSR_ERR_STATE);

    ASSERT_EQ(zsr_render_frame(r, 0), ZSR_OK) << zsr_last_error();
    int32_t w = 0, h = 0;
    EXPECT_EQ(zsr_read_pixels(r, nullptr, 0, &needed, &w, &h), ZSR_ERR_BUFFER_TOO_SMALL);
    EXPECT_EQ(needed, size_t{40 * 30 * 4});
    EXPECT_EQ(zsr_read_pixels(r, buf.data(), buf.size() - 1, &needed, &w, &h), ZSR_ERR_BUFFER_TOO_SMALL);
    EXPECT_EQ(needed, size_t{40 * 30 * 4});
    needed = 0;
    EXPECT_EQ(zsr_read_pixels(r, buf.data(), buf.size(), &needed, &w, &h), ZSR_OK) << zsr_last_error();
    EXPECT_EQ(needed, size_t{40 * 30 * 4});
    EXPECT_EQ(w, 40);
    EXPECT_EQ(h, 30);
    EXPECT_EQ(buf[0], 0x20);  // B of Night
    EXPECT_EQ(std::string(zsr_last_error()), "");
    zsr_destroy(r);
}

TEST(Abi, SetViewValidates) {
    zsr_create_desc d = makeDesc(ZSR_TARGET_OFFSCREEN, nullptr, 64, 64);
    zsr_renderer* r = nullptr;
    ASSERT_EQ(zsr_create(&d, &r), ZSR_OK) << zsr_last_error();
    constexpr double nan = std::numeric_limits<double>::quiet_NaN();
    constexpr double inf = std::numeric_limits<double>::infinity();
    EXPECT_EQ(zsr_set_view(r, nan, 1e6, 0), ZSR_ERR_INVALID_ARG);
    EXPECT_NE(std::string(zsr_last_error()), "");
    EXPECT_EQ(zsr_set_view(r, 0, nan, 0), ZSR_ERR_INVALID_ARG);
    EXPECT_EQ(zsr_set_view(r, 0, inf, 0), ZSR_ERR_INVALID_ARG);
    EXPECT_EQ(zsr_set_view(r, 0, 0, 0), ZSR_ERR_INVALID_ARG);
    EXPECT_EQ(zsr_set_view(r, 0, -1e6, 1), ZSR_ERR_INVALID_ARG);
    EXPECT_EQ(zsr_set_view(r, 1e5, 1e6, 1), ZSR_OK);  // animate is accepted
    EXPECT_EQ(std::string(zsr_last_error()), "");
    EXPECT_EQ(zsr_set_view(nullptr, 0, 1e6, 0), ZSR_ERR_INVALID_ARG);

    EXPECT_EQ(zsr_set_center_frequency(r, nan, 0), ZSR_ERR_INVALID_ARG);
    EXPECT_EQ(zsr_set_center_frequency(r, 100e6, 1), ZSR_OK);
    EXPECT_EQ(zsr_set_sample_rate(r, 0), ZSR_ERR_INVALID_ARG);
    EXPECT_EQ(zsr_set_sample_rate(r, inf), ZSR_ERR_INVALID_ARG);
    EXPECT_EQ(zsr_set_sample_rate(r, 2.048e6), ZSR_OK);
    EXPECT_EQ(zsr_set_visible(r, 1), ZSR_OK);
    EXPECT_EQ(zsr_attach_ring(r, nullptr), ZSR_OK);
    EXPECT_EQ(zsr_resize(r, -1, 10, 1.0f), ZSR_ERR_INVALID_ARG);
    EXPECT_EQ(zsr_resize(r, 10, 10, 0.0f), ZSR_ERR_INVALID_ARG);

    zsr_stats s{};
    s.struct_size = sizeof s - 4;
    EXPECT_EQ(zsr_get_stats(r, &s), ZSR_ERR_INVALID_ARG);
    EXPECT_EQ(zsr_get_stats(r, nullptr), ZSR_ERR_INVALID_ARG);
    s.struct_size = sizeof s;
    EXPECT_EQ(zsr_get_stats(r, &s), ZSR_OK);
    EXPECT_EQ(s.adapter_is_warp, testAdapter() == ZSR_ADAPTER_WARP ? 1 : s.adapter_is_warp);
    EXPECT_EQ(s.gpu_ms_p50, -1.0f);
    zsr_destroy(r);
}
