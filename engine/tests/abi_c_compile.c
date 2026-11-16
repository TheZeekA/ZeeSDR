/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Compiled as C: the C ABI header (and the FFT ring layout it includes) must stay valid C. */
#include <zeesdr/abi/zeesdr_engine.h>

int abi_c_compile_check(void) {
    zse_status s = ZSE_OK;
    zse_event_type t = ZSE_EVT_LOG;
    zse_event_cb cb = 0;
    zse_status (*init)(const char*, const char*) = zse_init;
    zse_status (*attach)(const zse_fft_ring**) = zse_fft_attach;
    (void)cb;
    return (int)s + (int)t + (init != 0) + (attach != 0); /* 0 + 10 + 1 + 1 */
}

/* Event numbers are ABI: pinned (never renumber, only append). */
_Static_assert(ZSE_EVT_SETTING_CHANGED == 1 && ZSE_EVT_SCHEMA_CHANGED == 2 && ZSE_EVT_SOURCE_STARTED == 3 &&
               ZSE_EVT_SOURCE_STOPPED == 4 && ZSE_EVT_DEVICE_LOST == 5 && ZSE_EVT_OVERLOAD == 6 &&
               ZSE_EVT_SAMPLE_RATE_CHANGED == 7 && ZSE_EVT_VFO_CHANGED == 8 && ZSE_EVT_FFT_RING_CHANGED == 9 &&
               ZSE_EVT_LOG == 10 && ZSE_EVT_EVENTS_DROPPED == 11, "v1 event numbers");
_Static_assert(ZSE_EVT_TELEMETRY == 12 && ZSE_EVT_VISIBILITY_CHANGED == 13 && ZSE_EVT_FREQUENCY_CHANGED == 14 &&
               ZSE_EVT_VIEW_CHANGED == 15 && ZSE_EVT_MODULES_CHANGED == 16, "v2 event numbers");
_Static_assert(ZSE_ABI_VERSION == 2u, "ABI version");
