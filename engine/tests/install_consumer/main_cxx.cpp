// SPDX-License-Identifier: GPL-3.0-or-later
// C++ consumer of the installed engine (what the D3D11 renderer does): the C ABI and the fft_ring C layout compile
// without SDR++ or engine-internal headers. zeesdr::abi defines ZSE_FFT_RING_NO_CXX, so zeesdr::FftRing (which
// needs zeesdr/api.h and events/signal.h) is not declared.
#include <cstdio>
#include <zeesdr/abi/zeesdr_engine.h>
#include <zeesdr/fft/fft_ring.h>

#ifndef ZSE_FFT_RING_NO_CXX
#error "zeesdr::abi must define ZSE_FFT_RING_NO_CXX"
#endif
static_assert(sizeof(zse_fft_slot_header) == 64, "slot header layout");

int main() {
    const zse_fft_ring* ring = nullptr;
    const zse_fft_slot_header* (*slot)(const zse_fft_ring*, int64_t) = zse_fft_slot;  // C inline helpers usable
    (void)ring; (void)slot;
    std::printf("%u\n", zse_abi_version());
    return zse_abi_version() == ZSE_ABI_VERSION ? 0 : 2;
}
