// SPDX-License-Identifier: GPL-3.0-or-later
// zsr_* exports. Later tasks forward these to gpu::Renderer.
#include "zeesdr_render.h"

#include <string>

// Only the C layout of the engine's FFT ring (zsr_engine_headers: $<COMPILE_ONLY:zeesdr::abi>, ZSE_FFT_RING_NO_CXX).
// Including it here keeps the compile-only path exercised; nothing from zeesdr_core.dll is referenced.
#include "zeesdr/fft/fft_ring.h"

namespace {
thread_local std::string lastError;
}  // namespace

extern "C" {

uint32_t zsr_abi_version(void) { return ZSR_ABI_VERSION; }

const char* zsr_last_error(void) { return lastError.c_str(); }

}  // extern "C"
