/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Compiled as C11: zeesdr_render.h must stay valid C (no C++ types, no bool). The layout pins below are the x64 ABI the
 * C# [StructLayout(Sequential)] mirrors are checked against (docs/phase1b-handoff.md); test_abi_layout.cpp repeats them
 * in C++. A change here is an ABI break: bump ZSR_ABI_VERSION. */
#include <stddef.h>

#include "zeesdr_render.h"

_Static_assert(ZSR_OK == 0, "");

#define ZSR_PIN_SIZE(T, n) _Static_assert(sizeof(T) == (n), #T " size")
#define ZSR_PIN_OFF(T, f, n) _Static_assert(offsetof(T, f) == (n), #T "." #f " offset")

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

uint32_t zsr_test_c_abi_version(void) { return zsr_abi_version(); }
