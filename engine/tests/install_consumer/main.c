// SPDX-License-Identifier: GPL-3.0-or-later
// C11 consumer of the installed engine: links zeesdr::abi only and prints zse_abi_version() ("3").
#include <stdio.h>
#include <zeesdr/abi/zeesdr_engine.h>
#include <zeesdr/fft/fft_ring.h>

_Static_assert(sizeof(zse_fft_slot_header) == ZSE_FFT_SLOT_DATA_OFFSET, "slot header layout");
_Static_assert(offsetof(zse_fft_ring, write_seq) == 16, "ring header layout");

int main(void) {
    const zse_fft_ring* ring = NULL;
    zse_status (*attach)(const zse_fft_ring**) = zse_fft_attach;  /* referenced, not called: needs zse_init */
    (void)ring;
    if (!attach) return 1;
    printf("%u\n", zse_abi_version());
    return zse_abi_version() == ZSE_ABI_VERSION ? 0 : 2;
}
