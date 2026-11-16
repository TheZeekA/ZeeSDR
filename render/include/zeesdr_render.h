/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * zeesdr_render.h - C ABI of zeesdr_render.dll (prefix zsr_), the ZeeSDR Direct3D 11 spectrum and waterfall
 * renderer. ABI version ZSR_ABI_VERSION. Compiles as C11: no C++ types, no bool, no enums inside structs (int32_t).
 *
 * The renderer is passive about the engine: the host attaches the engine's FFT ring (zse_fft_ring*), forwards engine
 * events as JSON or plain values, and receives the renderer's requests (view, tune, VFO offset/bandwidth, split,
 * cursor, device lost) through one callback; the host decides what to do and calls zse_*. zeesdr_render.dll does not
 * import zeesdr_core.dll.
 *
 * Threading:
 *   zsr_create, zsr_destroy and zsr_recover run on the creating thread. For panel targets that must be the panel's UI
 *   thread, because ISwapChainPanelNative::SetSwapChain is called there. Every other function may be called from any
 *   thread and only latches state under a short lock, except:
 *     - zsr_resize waits up to 100 ms for the first present at the new size;
 *     - zsr_snapshot_png blocks until the file is written (HWND/panel targets: handed to the render thread, waits up
 *       to 5 s; offscreen: rendered synchronously on the calling thread at the now_ns of the last zsr_render_frame);
 *     - zsr_render_frame and zsr_read_pixels are offscreen only.
 *   On an offscreen renderer, zsr_render_frame, zsr_read_pixels and zsr_snapshot_png are called by one thread at a
 *   time.
 *
 * Callback:
 *   Runs on the render thread (offscreen: on the zsr_render_frame caller) with no renderer lock held. It may call any
 *   zsr_* function except zsr_destroy, zsr_resize, zsr_snapshot_png, zsr_recover and zsr_render_frame, which return
 *   ZSR_ERR_STATE there (zsr_destroy logs it and returns). It must not block. It should post zse_* work to a worker,
 *   because those calls can block for seconds. zsr_destroy waits for an in-flight callback, and after it returns the
 *   callback is never called again. The zsr_request passed to it is valid only during the callback: copy it.
 *
 * Ownership:
 *   The renderer never keeps a pointer to caller strings or structs past the call, except the zse_fft_ring* passed
 *   to zsr_attach_ring. The engine never frees that one (fft_ring.h: retired rings are leaked deliberately).
 *
 * Structs:
 *   Every struct is blittable and starts with uint32_t struct_size. struct_size must be at least the v1 size,
 *   otherwise the call returns ZSR_ERR_INVALID_ARG. Larger sizes are accepted, so future fields can be appended.
 *
 * Strings and buffers:
 *   UTF-8, NUL-terminated. JSON and string results use the engine's (buf, cap, needed) convention: *needed receives
 *   the size including the NUL; if cap is too small the call returns ZSR_ERR_BUFFER_TOO_SMALL.
 *
 * Coordinates:
 *   Pointer coordinates and sizes crossing the ABI are physical pixels, relative to the target's top-left.
 *   Frequencies are doubles in Hz.
 *
 * Errors:
 *   Every call except zsr_abi_version and zsr_last_error sets the calling thread's last error ("" on success).
 *   zsr_last_error returns a thread-local, renderer-owned UTF-8 string, valid until the thread's next zsr_* call.
 *   C#: return nint and convert with Marshal.PtrToStringUTF8, as for the engine's zse_last_error.
 */
#ifndef ZEESDR_RENDER_H
#define ZEESDR_RENDER_H

#include <stddef.h>
#include <stdint.h>

#define ZSR_ABI_VERSION 1u

/* ZSR_API: empty when ZSR_STATIC, dllexport when ZEESDR_BUILDING_RENDER, else dllimport. */
#if defined(ZSR_STATIC)
#define ZSR_API
#elif defined(ZEESDR_BUILDING_RENDER)
#define ZSR_API __declspec(dllexport)
#else
#define ZSR_API __declspec(dllimport)
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    ZSR_OK = 0,
    ZSR_ERR_INVALID_ARG,
    ZSR_ERR_STATE,
    ZSR_ERR_DEVICE,
    ZSR_ERR_DEVICE_LOST,
    ZSR_ERR_PARSE,
    ZSR_ERR_IO,
    ZSR_ERR_BUFFER_TOO_SMALL,
    ZSR_ERR_NOT_FOUND,
    ZSR_ERR_INTERNAL
} zsr_status;

/* Returns ZSR_ABI_VERSION of the loaded DLL. */
ZSR_API uint32_t zsr_abi_version(void);
/* The calling thread's last error message ("" after a successful call). Never NULL. */
ZSR_API const char* zsr_last_error(void);

#ifdef __cplusplus
}
#endif

#endif /* ZEESDR_RENDER_H */
