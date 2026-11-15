// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// ZEESDR_API marks classes/functions exported from zeesdr_core.dll. Sources compiled into the
// DLL (zeesdr_core and the zeesdr_support object library) define ZEESDR_BUILDING_CORE.
#if defined(_WIN32)
#if defined(ZEESDR_BUILDING_CORE)
#define ZEESDR_API __declspec(dllexport)
#else
#define ZEESDR_API __declspec(dllimport)
#endif
#else
#define ZEESDR_API __attribute__((visibility("default")))
#endif
