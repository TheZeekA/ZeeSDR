// SPDX-License-Identifier: GPL-3.0-or-later
// The x64 layout of every public struct, as C++ static_asserts (abi_c_compile.c pins the same values in C11). A change
// is an ABI break: bump ZSR_ABI_VERSION and update the C# mirrors' table in docs/phase1b-handoff.md.
#include <gtest/gtest.h>

#include <cstddef>

#include "zeesdr_render.h"

#define ZSR_PIN_SIZE(T, n) static_assert(sizeof(T) == (n), #T " size")
#define ZSR_PIN_OFF(T, f, n) static_assert(offsetof(T, f) == (n), #T "." #f " offset")

ZSR_PIN_SIZE(zsr_request, 152);
ZSR_PIN_OFF(zsr_request, struct_size, 0);
ZSR_PIN_OFF(zsr_request, kind, 4);
ZSR_PIN_OFF(zsr_request, a, 8);
ZSR_PIN_OFF(zsr_request, b, 16);
ZSR_PIN_OFF(zsr_request, vfo, 24);
ZSR_PIN_SIZE(zsr_create_desc, 56);
ZSR_PIN_OFF(zsr_create_desc, struct_size, 0);
ZSR_PIN_OFF(zsr_create_desc, target_kind, 4);
ZSR_PIN_OFF(zsr_create_desc, target, 8);
ZSR_PIN_OFF(zsr_create_desc, width_px, 16);
ZSR_PIN_OFF(zsr_create_desc, height_px, 20);
ZSR_PIN_OFF(zsr_create_desc, dpi_scale, 24);
ZSR_PIN_OFF(zsr_create_desc, adapter, 28);
ZSR_PIN_OFF(zsr_create_desc, flags, 32);
ZSR_PIN_OFF(zsr_create_desc, callback, 40);
ZSR_PIN_OFF(zsr_create_desc, user, 48);
ZSR_PIN_SIZE(zsr_display_settings, 52);
ZSR_PIN_OFF(zsr_display_settings, struct_size, 0);
ZSR_PIN_OFF(zsr_display_settings, palette, 4);
ZSR_PIN_OFF(zsr_display_settings, auto_levels, 8);
ZSR_PIN_OFF(zsr_display_settings, min_db, 12);
ZSR_PIN_OFF(zsr_display_settings, max_db, 16);
ZSR_PIN_OFF(zsr_display_settings, contrast, 20);
ZSR_PIN_OFF(zsr_display_settings, reduction, 24);
ZSR_PIN_OFF(zsr_display_settings, split, 28);
ZSR_PIN_OFF(zsr_display_settings, features, 32);
ZSR_PIN_OFF(zsr_display_settings, spectrum_averaging, 36);
ZSR_PIN_OFF(zsr_display_settings, peak_hold_decay_db_s, 40);
ZSR_PIN_OFF(zsr_display_settings, max_fps, 44);
ZSR_PIN_OFF(zsr_display_settings, theme, 48);
ZSR_PIN_SIZE(zsr_pointer_event, 48);
ZSR_PIN_OFF(zsr_pointer_event, struct_size, 0);
ZSR_PIN_OFF(zsr_pointer_event, kind, 4);
ZSR_PIN_OFF(zsr_pointer_event, device, 8);
ZSR_PIN_OFF(zsr_pointer_event, pointer_id, 12);
ZSR_PIN_OFF(zsr_pointer_event, x, 16);
ZSR_PIN_OFF(zsr_pointer_event, y, 20);
ZSR_PIN_OFF(zsr_pointer_event, button, 24);
ZSR_PIN_OFF(zsr_pointer_event, modifiers, 28);
ZSR_PIN_OFF(zsr_pointer_event, wheel_delta, 32);
ZSR_PIN_OFF(zsr_pointer_event, time_us, 40);
ZSR_PIN_SIZE(zsr_cursor_readout, 24);
ZSR_PIN_OFF(zsr_cursor_readout, struct_size, 0);
ZSR_PIN_OFF(zsr_cursor_readout, region, 4);
ZSR_PIN_OFF(zsr_cursor_readout, hz, 8);
ZSR_PIN_OFF(zsr_cursor_readout, db, 16);
ZSR_PIN_OFF(zsr_cursor_readout, seconds_ago, 20);
ZSR_PIN_SIZE(zsr_stats, 88);
ZSR_PIN_OFF(zsr_stats, struct_size, 0);
ZSR_PIN_OFF(zsr_stats, adapter_is_warp, 4);
ZSR_PIN_OFF(zsr_stats, frames_rendered, 8);
ZSR_PIN_OFF(zsr_stats, fft_frames_ingested, 16);
ZSR_PIN_OFF(zsr_stats, fft_frames_dropped, 24);
ZSR_PIN_OFF(zsr_stats, gpu_ms_last, 32);
ZSR_PIN_OFF(zsr_stats, gpu_ms_p50, 36);
ZSR_PIN_OFF(zsr_stats, gpu_ms_p95, 40);
ZSR_PIN_OFF(zsr_stats, gpu_ms_p99, 44);
ZSR_PIN_OFF(zsr_stats, frame_interval_ms_p50, 48);
ZSR_PIN_OFF(zsr_stats, frame_interval_ms_p99, 52);
ZSR_PIN_OFF(zsr_stats, render_thread_cpu_pct, 56);
ZSR_PIN_OFF(zsr_stats, refresh_hz, 60);
ZSR_PIN_OFF(zsr_stats, present_count_delta, 64);
ZSR_PIN_OFF(zsr_stats, present_refresh_count_delta, 72);
ZSR_PIN_OFF(zsr_stats, history_width, 80);
ZSR_PIN_OFF(zsr_stats, history_rows, 84);

TEST(AbiLayout, StructSizesArePinned) {
    // The static_asserts above are the test; this keeps the pins visible in the test list.
    EXPECT_EQ(sizeof(zsr_request), 152u);
    EXPECT_EQ(sizeof(zsr_create_desc), 56u);
    EXPECT_EQ(sizeof(zsr_display_settings), 52u);
    EXPECT_EQ(sizeof(zsr_pointer_event), 48u);
    EXPECT_EQ(sizeof(zsr_cursor_readout), 24u);
    EXPECT_EQ(sizeof(zsr_stats), 88u);
}
