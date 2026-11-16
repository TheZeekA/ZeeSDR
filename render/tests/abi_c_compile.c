/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Compiled as C11: zeesdr_render.h must stay valid C (no C++ types, no bool). */
#include "zeesdr_render.h"

_Static_assert(ZSR_OK == 0, "");

uint32_t zsr_test_c_abi_version(void) { return zsr_abi_version(); }
