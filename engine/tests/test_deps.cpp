// SPDX-License-Identifier: GPL-3.0-or-later
#include <gtest/gtest.h>
#include <volk/volk.h>
#include <rtl-sdr.h>
#include <cmath>
#include <vector>

TEST(Deps, VolkKernelRuns) {
    constexpr unsigned N = 1024;
    // volk wants aligned buffers
    auto* in = static_cast<lv_32fc_t*>(volk_malloc(N * sizeof(lv_32fc_t), volk_get_alignment()));
    auto* out = static_cast<float*>(volk_malloc(N * sizeof(float), volk_get_alignment()));
    ASSERT_NE(in, nullptr);
    ASSERT_NE(out, nullptr);
    for (unsigned i = 0; i < N; ++i) {
        in[i] = lv_cmake(std::sin(0.01f * i), std::cos(0.037f * i) * 2.0f);
    }
    volk_32fc_magnitude_squared_32f(out, in, N);
    float maxErr = 0.0f;
    for (unsigned i = 0; i < N; ++i) {
        float re = lv_creal(in[i]), im = lv_cimag(in[i]);
        maxErr = std::fmax(maxErr, std::fabs(out[i] - (re * re + im * im)));
    }
    volk_free(in);
    volk_free(out);
    EXPECT_LT(maxErr, 1e-5f);
}

TEST(Deps, RtlSdrLinked) {
    // 0 devices is fine; this proves rtlsdr.dll + libusb load and run.
    EXPECT_GE(static_cast<int>(rtlsdr_get_device_count()), 0);
}
