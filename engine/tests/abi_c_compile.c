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
