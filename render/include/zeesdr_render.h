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
 *   thread, because ISwapChainPanelNative::SetSwapChain is called there. zsr_recover from another thread returns
 *   ZSR_ERR_STATE; zsr_destroy from another thread logs (OutputDebugString), sets ZSR_ERR_STATE and returns without
 *   freeing anything: the renderer stays usable and must be destroyed from its creating thread. Every other function
 *   may be called from any thread and only latches state under a short lock, except:
 *     - zsr_resize waits up to 100 ms for the first present at the new size;
 *     - zsr_snapshot_png blocks until the file is written (HWND/panel targets: handed to the render thread, waits up
 *       to 5 s; offscreen: rendered synchronously on the calling thread at the now_ns of the last zsr_render_frame);
 *     - zsr_render_frame and zsr_read_pixels are offscreen only.
 *   On an offscreen renderer, zsr_render_frame, zsr_read_pixels, zsr_snapshot_png and zsr_recover exclude each other
 *   through one per-renderer lock taken with try-lock: a call made while another of them runs on another thread returns
 *   ZSR_ERR_STATE (with a message) instead of waiting. The callback runs inside zsr_render_frame and may still call
 *   zsr_read_pixels.
 *
 * Callback:
 *   Runs on the render thread (offscreen: on the zsr_render_frame caller, inside the offscreen lock) with no state lock
 *   held. It may call any zsr_* function except zsr_destroy, zsr_resize, zsr_snapshot_png, zsr_recover and
 *   zsr_render_frame, which return ZSR_ERR_STATE there (zsr_destroy logs it and returns). It must not block. It should
 *   post zse_* work to a worker, because those calls can block for seconds. zsr_destroy waits for an in-flight
 *   callback, and after it returns the callback is never called again. The zsr_request passed to it is valid only
 *   during the callback: copy it.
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

/* Version 2 (Phase 3a): bookmark "priority" and the chip placement rule (zsr_set_bookmarks_json). Additive only.
 * Version 3 (Phase 3c): the bookmark "hint" is drawn in a hover card over its chip (with "Tune here"),
 * ZSR_REQ_SELECT_VFO, and the wheel tunes (ZSR_REQ_TUNE_STEP, zsr_set_wheel_mode; Ctrl+wheel zooms). Additive only: a
 * host that ignores the new request kinds and sends no hints loses nothing else. */
#define ZSR_ABI_VERSION 3u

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

/* ---- Lifecycle ------------------------------------------------------------------------------------------------ */

typedef struct zsr_renderer zsr_renderer; /* opaque */
struct zse_fft_ring;                      /* engine/zeesdr/fft/fft_ring.h */

typedef enum { ZSR_TARGET_HWND = 1, ZSR_TARGET_SWAPCHAIN_PANEL = 2, ZSR_TARGET_OFFSCREEN = 3 } zsr_target_kind;

#define ZSR_ADAPTER_DEFAULT (-1)    /* the system's default hardware adapter */
#define ZSR_ADAPTER_WARP (-2)       /* the WARP software rasteriser */
#define ZSR_CREATE_DEBUG_LAYER 0x1u /* D3D11 debug layer; zsr_create fails with ZSR_ERR_DEVICE if it isn't installed */

typedef enum {
    ZSR_REQ_VIEW = 1,
    ZSR_REQ_TUNE = 2,
    ZSR_REQ_VFO_OFFSET = 3,
    ZSR_REQ_VFO_BANDWIDTH = 4,
    ZSR_REQ_SPLIT = 5,
    ZSR_REQ_CURSOR = 6,
    ZSR_REQ_DEVICE_LOST = 7,
    /* Since ABI v3: the user clicked a VFO that is not the selected one (its chip or its passband: press and release
     * within the drag threshold). vfo = its name; the host calls zse_select_vfo(vfo). A drag moves the VFO instead
     * (VFO_OFFSET) and never sends this; a click on the selected VFO sends nothing. */
    ZSR_REQ_SELECT_VFO = 8,
    /* Since ABI v3: the mouse wheel tunes (zsr_set_wheel_mode). a = a signed whole number of notches (positive = the
     * wheel turned away from the user = a higher frequency); vfo = the selected VFO ("" when there is none). The host
     * tunes by a = notches x its tuning step. Fractions of a notch from precision touchpads add up and are sent once
     * they make a whole notch (a change of direction drops the leftover). A host that ignores this kind loses nothing
     * else: the wheel then just does not tune. */
    ZSR_REQ_TUNE_STEP = 9
} zsr_request_kind;

typedef enum {
    ZSR_CURSOR_ARROW = 0,
    ZSR_CURSOR_CROSS,
    ZSR_CURSOR_SIZE_WE,
    ZSR_CURSOR_SIZE_NS,
    ZSR_CURSOR_HAND,
    ZSR_CURSOR_GRAB
} zsr_cursor;

typedef struct zsr_request {
    uint32_t struct_size;
    int32_t kind; /* zsr_request_kind */
    double a, b;  /* VIEW a=offsetHz b=spanHz (as zse_set_view) | TUNE a=absolute Hz (zse_tune_vfo(vfo, a); since beta.6
                     b=1 means exact, a double-click: zse_tune_vfo_exact(vfo, a), already on the right grid) |
                     VFO_OFFSET a=reference-point offsetHz (zse_vfo_set_offset) | VFO_BANDWIDTH a=bandwidthHz,
                     b=offsetHz (also call zse_vfo_set_offset when b differs from the VFO's offsetHz) |
                     SPLIT a=spectrum fraction | CURSOR a=zsr_cursor | DEVICE_LOST (none) | SELECT_VFO (none) |
                     TUNE_STEP a=signed notches */
    char vfo[128]; /* UTF-8 VFO name for TUNE, VFO_*, SELECT_VFO and TUNE_STEP; "" in TUNE = retune the centre. Names are at most 127 bytes;
                      a VFO whose name had to be truncated is drawn but never sends requests */
} zsr_request;     /* valid only during the callback: copy it */

/* See "Callback" above. ZSR_REQ_DEVICE_LOST is sent once per loss; the host then calls zsr_recover on the creating
 * thread (for panel targets the UI thread). */
typedef void (*zsr_callback)(const zsr_request* req, void* user);

typedef struct zsr_create_desc {
    uint32_t struct_size;
    int32_t target_kind;         /* zsr_target_kind */
    void* target;                /* HWND | ISwapChainPanelNative* or any IUnknown* of the panel (QI'd) | NULL offscreen */
    int32_t width_px, height_px; /* physical pixels; offscreen >= 1, otherwise >= 0 (0 pauses rendering) */
    float dpi_scale;             /* finite and > 0; 1.0 = 96 DPI */
    int32_t adapter;             /* ZSR_ADAPTER_DEFAULT, ZSR_ADAPTER_WARP or a DXGI adapter index */
    uint32_t flags;              /* ZSR_CREATE_* */
    zsr_callback callback;       /* may be NULL */
    void* user;
} zsr_create_desc;

ZSR_API zsr_status zsr_create(const zsr_create_desc* desc, zsr_renderer** out);
/* NULL is ok. Stops the render thread, waits for an in-flight callback and releases everything. From inside the
 * callback, or from another thread than the creating one, it only logs, sets ZSR_ERR_STATE and returns (nothing is
 * freed). If the render thread does not stop within 10 s (a callback that blocks), the renderer is abandoned: it is
 * leaked rather than freed and zsr_last_error says so. After an abandoned destroy, at most one callback that was
 * already dispatched may still run or return; no new callback starts. */
ZSR_API void zsr_destroy(zsr_renderer* r);
/* Physical pixels. 0 x 0 (minimised) pauses rendering; sizes are clamped to 16384. Waits up to 100 ms for the
 * first present at the new size (HWND/panel). ZSR_ERR_STATE from inside the callback. */
ZSR_API zsr_status zsr_resize(zsr_renderer* r, int32_t width_px, int32_t height_px, float dpi_scale);
/* visible 0 pauses rendering until visible is non-zero again. */
ZSR_API zsr_status zsr_set_visible(zsr_renderer* r, int32_t visible);
/* After ZSR_REQ_DEVICE_LOST: recreates the device, the target and every GPU resource on the calling thread, then
 * resumes rendering. ZSR_OK and no effect when the device isn't lost. ZSR_ERR_STATE from inside the callback, from
 * another thread than the creating one, or (offscreen) while zsr_render_frame, zsr_read_pixels or zsr_snapshot_png
 * runs on another thread. */
ZSR_API zsr_status zsr_recover(zsr_renderer* r);
/* Offscreen only (ZSR_ERR_STATE otherwise): renders one frame at now_ns (the QPC-based ns clock of the FFT ring
 * timestamps). ZSR_ERR_DEVICE_LOST after a device loss until zsr_recover. */
ZSR_API zsr_status zsr_render_frame(zsr_renderer* r, int64_t now_ns);
/* Offscreen only: copies the last rendered frame, top-down BGRA8, rows of width*4 bytes. *needed (if not NULL)
 * receives width*height*4; ZSR_ERR_BUFFER_TOO_SMALL if bgra is NULL or cap is smaller. ZSR_ERR_STATE before the
 * first zsr_render_frame. width and height may be NULL. */
ZSR_API zsr_status zsr_read_pixels(zsr_renderer* r, uint8_t* bgra, size_t cap, size_t* needed, int32_t* width,
                                   int32_t* height);

/* ---- Engine state -------------------------------------------------------------------------------------------- */

/* NULL detaches. The header is validated (ZSR_ERR_INVALID_ARG on a bad magic, version or size). The ring must stay
 * mapped while attached (the engine leaks retired rings deliberately). */
ZSR_API zsr_status zsr_attach_ring(zsr_renderer* r, const struct zse_fft_ring* ring);
/* hz finite. locked != 0 means the centre is locked (as zse_set_center_frequency). */
ZSR_API zsr_status zsr_set_center_frequency(zsr_renderer* r, double hz, int32_t locked);
/* The effective sample rate (= the band span), finite and > 0. */
ZSR_API zsr_status zsr_set_sample_rate(zsr_renderer* r, double effective_hz);
/* As zse_set_view: offset of the window centre from the centre frequency, and the span. Both finite and span > 0
 * (ZSR_ERR_INVALID_ARG otherwise); the renderer clamps to the band. animate != 0 springs to the new view (~180 ms),
 * 0 jumps. Never answered with a VIEW request; see "Input" below for the echo rule. */
ZSR_API zsr_status zsr_set_view(zsr_renderer* r, double offset_hz, double span_hz, int32_t animate);

/* ---- Host data: VFOs, bookmarks and the band plan ---------------------------------------------------------------
 * The JSON is untrusted. Limits: 1 MiB, nesting depth 16, valid UTF-8, at most 16 VFOs, 4096 bookmarks and 2048
 * bands; numbers must be finite. Names longer than 127 bytes are cut at a UTF-8 boundary (a VFO whose name was cut is
 * drawn but never sends requests). Any violation returns ZSR_ERR_PARSE with a message, and the previous state is left
 * unchanged. A NULL json is ZSR_ERR_INVALID_ARG. Everything is kept across zsr_recover and zsr_resize. */

/* Replaces the VFO list: the zse_list_vfos array, [{"name", "offsetHz" (reference-point offset from the centre),
 * "bandwidthHz" (>= 0; 0 draws only the reference line), "minBw"?, "maxBw"? (0 = unbounded), "reference"? (0 lower,
 * 1 centre (default), 2 upper), "bandwidthLocked"?, "selected"?}]. Labels of VFOs that keep their name are kept.
 * Accent colours follow the list order. */
ZSR_API zsr_status zsr_set_vfos_json(zsr_renderer* r, const char* json);
/* A VFO_CHANGED payload: one VFO object (upsert by name, label kept) or {"name": "..", "removed": true} (a no-op
 * for an unknown name). */
ZSR_API zsr_status zsr_apply_vfo_event_json(zsr_renderer* r, const char* json);
/* The chip label of a VFO, e.g. "WFM": at most 32 bytes of valid UTF-8 (ZSR_ERR_INVALID_ARG otherwise); "" clears
 * it. ZSR_ERR_NOT_FOUND when no VFO has that name. */
ZSR_API zsr_status zsr_set_vfo_label(zsr_renderer* r, const char* vfo, const char* label);
/* Replaces the bookmarks: [{"name", "frequency" (absolute Hz), "color"? ("#RRGGBB" or "#RRGGBBAA", default Signal
 * cyan), "priority"? (since ABI v2: a number 0..9, default 0; an out-of-range number is clamped and a fraction
 * rounded, a non-number is ZSR_ERR_PARSE), "hint"? (since ABI v3: a string of at most 512 bytes, cut at a UTF-8
 * boundary; a non-string is ZSR_ERR_PARSE)}]. Other keys are ignored. Since ABI v3, resting the pointer on a chip for
 * 400 ms shows a card with the name, the hint and a "Tune here" button (ZSR_REQ_TUNE with the bookmark's frequency).
 * Drawn while ZSR_FEAT_BOOKMARKS is on: a frequency line in the spectrum, and a chip with the name (outlined in its
 * colour) in up to 2 rows at the top of the waterfall. Since ABI v2 the in-view chips are placed by priority (highest
 * first), then by frequency; each takes the first row where it overlaps no chip placed before it, the rest hide. Send
 * the bookmark that names the tuned station first and with priority 9 so it always wins its place. */
ZSR_API zsr_status zsr_set_bookmarks_json(zsr_renderer* r, const char* json);
/* Replaces the band plan: the SDR++ band-plan JSON {"name", "bands": [{"name", "type"?, "start", "end" (absolute Hz,
 * start < end), "hint"? (at most 512 bytes, cut at a UTF-8 boundary)}]}. Drawn in the band strip while
 * ZSR_FEAT_BAND_STRIP is on; hovering a band shows its name and hint in a card. */
ZSR_API zsr_status zsr_set_band_plan_json(zsr_renderer* r, const char* json);


/* ---- Display settings and palettes ----------------------------------------------------------------------------- */

#define ZSR_REDUCE_PEAK 0    /* waterfall column reduction: keep the maximum */
#define ZSR_REDUCE_AVERAGE 1 /* mean of the dB values */
#define ZSR_THEME_DARK 0
#define ZSR_THEME_LIGHT 1
#define ZSR_FEAT_GLOW 0x001u
#define ZSR_FEAT_FILL 0x002u
#define ZSR_FEAT_PEAK_HOLD 0x004u
#define ZSR_FEAT_PERSISTENCE 0x008u
#define ZSR_FEAT_BLOOM 0x010u
#define ZSR_FEAT_TIME_TICKS 0x020u
#define ZSR_FEAT_VIGNETTE 0x040u
#define ZSR_FEAT_BAND_STRIP 0x080u
#define ZSR_FEAT_BOOKMARKS 0x100u
#define ZSR_FEAT_CROSSHAIR 0x200u

typedef struct zsr_display_settings {
    uint32_t struct_size;
    int32_t palette;      /* index in [0, zsr_palette_count) */
    int32_t auto_levels;  /* non-zero: min/max follow the signal; min_db/max_db are used when 0 */
    float min_db, max_db; /* finite, min_db < max_db */
    float contrast;       /* [0.25, 4]; the colour position is t^contrast */
    int32_t reduction;    /* ZSR_REDUCE_* */
    float split;          /* spectrum fraction of the height: 0 (waterfall only) or [0.1, 0.8] */
    uint32_t features;    /* ZSR_FEAT_* */
    float spectrum_averaging;      /* [0, 0.95] */
    float peak_hold_decay_db_s;    /* [0, 200] */
    int32_t max_fps;      /* 0 = every vblank; else present every min(ceil(refresh/max_fps), 4) vblanks, so the
                             lowest effective cap is refresh/4. [0, 1000] */
    int32_t theme;        /* ZSR_THEME_* */
} zsr_display_settings;

/* Writes the defaults: palette 0 (Aurora), auto_levels 1, -110 / -30 dB, contrast 1, PEAK, split 0.3, features GLOW |
 * FILL | PEAK_HOLD | TIME_TICKS | VIGNETTE | BAND_STRIP | BOOKMARKS | CROSSHAIR, averaging 0.3, decay 10 dB/s,
 * max_fps 0, theme DARK. out->struct_size must be at least the v1 size. */
ZSR_API zsr_status zsr_display_defaults(zsr_display_settings* out);
/* Validates everything first: on ZSR_ERR_INVALID_ARG nothing is applied and zsr_last_error names the field. */
ZSR_API zsr_status zsr_set_display(zsr_renderer* r, const zsr_display_settings* s);
/* 7 built-ins (Aurora, Ember, Ocean, Viridis, Turbo, Grayscale, Cividis) plus the imported ones. */
ZSR_API zsr_status zsr_palette_count(zsr_renderer* r, int32_t* count);
/* UTF-8 name of palette `index` in the (buf, cap, needed) convention; ZSR_ERR_INVALID_ARG for an index out of range. */
ZSR_API zsr_status zsr_palette_name(zsr_renderer* r, int32_t index, char* buf, size_t cap, size_t* needed);
/* Imports a ZeeSDR palette or an SDR++ colormap (JSON). *out_index (may be NULL) receives the new palette's index.
 * ZSR_ERR_PARSE with a message for hostile or malformed input (state unchanged); ZSR_ERR_STATE once 32 palettes have
 * been imported into this renderer. Imports are not persisted: the host re-imports after zsr_create. */
ZSR_API zsr_status zsr_import_palette_json(zsr_renderer* r, const char* json, int32_t* out_index);

/* ---- Input and the cursor readout ------------------------------------------------------------------------------ */

typedef enum { ZSR_PTR_DOWN = 1, ZSR_PTR_MOVE, ZSR_PTR_UP, ZSR_PTR_LEAVE, ZSR_PTR_WHEEL, ZSR_PTR_HWHEEL,
               ZSR_PTR_CANCEL } zsr_pointer_kind;
typedef enum { ZSR_DEV_MOUSE = 0, ZSR_DEV_TOUCH, ZSR_DEV_PEN, ZSR_DEV_TOUCHPAD } zsr_device;
#define ZSR_MOD_SHIFT 0x1u
#define ZSR_MOD_CTRL 0x2u
#define ZSR_MOD_ALT 0x4u

typedef struct zsr_pointer_event {
    uint32_t struct_size;
    int32_t kind;         /* zsr_pointer_kind */
    int32_t device;       /* zsr_device */
    uint32_t pointer_id;
    float x, y;           /* physical pixels relative to the target's top-left; finite */
    int32_t button;       /* 0 left, 1 right, 2 middle */
    uint32_t modifiers;   /* ZSR_MOD_* */
    float wheel_delta;    /* WHEEL_DELTA units: 120 = one notch, positive = away from the user; finite */
    int64_t time_us;      /* host clock, monotonic */
} zsr_pointer_event;
/* Input: zsr_pointer, zsr_manipulation and zsr_key only validate and queue; the render thread consumes the queue at
 * the start of the next frame, computes the interaction locally (view, VFO drag previews, splitter, hover card) and
 * reports the outcome as requests through the callback after the frame:
 *   - Since ABI v3 the wheel tunes: each notch sends TUNE_STEP (away from the user = a higher frequency), and
 *     Ctrl+wheel zooms x0.8 per notch around the cursor (animated; the frequency under the cursor stays put).
 *     zsr_set_wheel_mode(ZSR_WHEEL_ZOOM) swaps the two (the plain wheel zooms, as in ABI v2, and Ctrl+wheel tunes).
 *     Shift+wheel (away = lower frequencies) and HWHEEL (right = higher) pan 10 % of the span per notch.
 *   - A left drag in empty spectrum or waterfall pans, with inertia on release; touch pans the same way. A drag must
 *     move 4 DIP. A drag on a VFO body sends VFO_OFFSET, on a VFO edge VFO_BANDWIDTH (a = bandwidth, b = offset),
 *     each at most once per frame plus the final value on UP (only a left UP ends the press). The VFO is previewed
 *     locally meanwhile, its reference point kept inside the band; after UP the preview holds until the VFO list
 *     shows the last value sent (+-1 Hz) or for at most 1 s. CANCEL ends a drag without inertia and without a final
 *     request (the view returns to the last one the host knows). The host MUST send CANCEL when it loses pointer
 *     capture or focus during a press; a left DOWN of the same pointer_id while a press is still open cancels the
 *     stale press first (no final request), then starts the new one.
 *   - A double-click in the spectrum or waterfall (GetDoubleClickTime, SM_CXDOUBLECLK) sends TUNE for the selected
 *     VFO ("" without one) at the frequency under the cursor. A click on a bookmark chip sends TUNE with the
 *     bookmark's frequency; the band card's "Tune here" sends TUNE with the band's centre. The card stays up while the
 *     cursor moves from the band strip to it.
 *   - Dragging the splitter changes the split locally and sends SPLIT on UP (clamped to [0.1, 0.8]); the local value
 *     holds until the host's split (zsr_set_display) changes, at most 1 s.
 *   - CURSOR is sent only on a change (SIZE_WE over VFO edges, GRAB while dragging, SIZE_NS over the splitter, HAND
 *     over chips and the card's button, CROSS elsewhere), and again after LEAVE.
 *   - VIEW is sent at most once per frame while the view moves locally, and always with the final view when the
 *     motion settles. A zsr_set_view never causes a VIEW request; a zsr_set_view equal to a VIEW request sent in the
 *     last second and not yet acknowledged is taken as the engine's echo and ignored, so it cannot pull a running
 *     animation back. Echoes are acknowledged in order: the match and every older request are forgotten, so a later
 *     zsr_set_view with one of those values is applied.
 *   - A VFO whose name was truncated (> 127 bytes) is drawn and hit-tested for the cursor, but sends no request; a
 *     double-click elsewhere sends nothing either when that VFO is the selected one.
 * The queue holds 1024 events: when it is full the oldest MOVE (else the oldest event) is dropped, so a flood of MOVEs
 * never loses a DOWN or an UP; consecutive zsr_manipulation calls between two frames are merged. time_us must be
 * monotonic (double-click and inertia timing).
 *
 * zsr_pointer: ZSR_ERR_INVALID_ARG for a short struct_size, an unknown kind, device, button or modifier bit, or a
 * non-finite x, y or wheel_delta. MOVE also sets the cursor position and LEAVE clears it (the crosshair, the readout
 * and the hover card). Only button 0 (left) interacts. */
ZSR_API zsr_status zsr_pointer(zsr_renderer* r, const zsr_pointer_event* e);
/* Since ABI v3: what the plain mouse wheel does over the spectrum and the waterfall. ZSR_WHEEL_TUNE (the default):
 * TUNE_STEP, and Ctrl+wheel zooms; ZSR_WHEEL_ZOOM: the plain wheel zooms and Ctrl+wheel tunes. Any other value is
 * ZSR_ERR_INVALID_ARG. Applies to the next wheel event. */
#define ZSR_WHEEL_TUNE 0
#define ZSR_WHEEL_ZOOM 1
ZSR_API zsr_status zsr_set_wheel_mode(zsr_renderer* r, int32_t mode);
/* Since ABI v3 (additive, beta.6): the host's wheel step in Hz for the selected VFO, 0 = off (the default). TUNE_STEP
 * is sent as always; with a step the renderer also draws the VFO at once at (round(current / step) + notches) x step
 * (as after a drag: until the host's VFO list shows that offset, at most 1 s) while that stays inside the view, so the
 * wheel answers without waiting for the engine. The host should tune to exactly that frequency for a notch (the same
 * rounding; quick notches build on the last target). step_hz must be finite, 0..1e9, otherwise ZSR_ERR_INVALID_ARG. */
ZSR_API zsr_status zsr_set_wheel_step(zsr_renderer* r, double step_hz);
/* A pinch / two-finger pan delta since the previous call (precision touchpad, touch manipulation): zoom by `scale`
 * (> 1 spreads the fingers = zoom in) around (center_x_px, center_y_px), and move the content by translate_x_px.
 * All finite and scale > 0, otherwise ZSR_ERR_INVALID_ARG. */
ZSR_API zsr_status zsr_manipulation(zsr_renderer* r, float scale, float translate_x_px, float center_x_px,
                                    float center_y_px);
/* A key event while the host's panel has focus: virtual_key is a Windows VK code in [1, 254] and modifiers are
 * ZSR_MOD_* (ZSR_ERR_INVALID_ARG otherwise). On key-down: VK_LEFT / VK_RIGHT pan 10 %, VK_ADD / VK_OEM_PLUS zoom
 * x0.8 and VK_SUBTRACT / VK_OEM_MINUS x1.25 around the view centre. Other keys are ignored. */
ZSR_API zsr_status zsr_key(zsr_renderer* r, int32_t virtual_key, int32_t down, uint32_t modifiers);

typedef struct zsr_cursor_readout {
    uint32_t struct_size;
    int32_t region;     /* 0 none, 1 spectrum, 2 waterfall */
    double hz;          /* absolute frequency under the cursor */
    float db;           /* what is drawn at the cursor pixel: spectrum, the line's column (averaged, max or mean
                           by the reduction); waterfall, the history texels the shader combines for the pixel, reduced
                           with the active reduction. Read back one frame later (no stall); while a new readback is in
                           flight the last completed value is kept. NaN until a value exists or where nothing is drawn
                           (no data) */
    float seconds_ago;  /* waterfall only: age of the row under the cursor; 0 elsewhere */
} zsr_cursor_readout;
/* The readout of the last rendered frame. out->struct_size must be at least the v1 size; only the v1 fields are
 * written. Independent of ZSR_FEAT_CROSSHAIR, which only draws the crosshair and the readout card. */
ZSR_API zsr_status zsr_get_cursor_readout(zsr_renderer* r, zsr_cursor_readout* out);

/* ---- Snapshot ---------------------------------------------------------------------------------------------- */

/* Writes the current frame as a PNG with burned-in axes: a BGRA image of (w + 56 DIP) x (h + 20 DIP + 28 DIP) filled
 * with Night, the frame (spectrum, waterfall and overlays, without crosshair, hover card or cursor) at (56, 20) DIP,
 * a header "ZeeSDR - <centre frequency> - <YYYY-MM-DD HH:MM:SS>" (middle-dot separators) in the top margin, time labels in the left margin
 * and a frequency axis along the bottom margin. The image is fully opaque.
 * path_utf8 is untrusted: NULL, empty, invalid UTF-8 or a Win32 device-namespace path gives ZSR_ERR_INVALID_ARG.
 * The PNG is written to a unique temporary file next to path and moved over path; a WIC or file failure gives ZSR_ERR_IO (the message carries
 * the HRESULT) and no .tmp is left behind.
 * Blocks until the file is written. HWND and panel targets: the request is handed to the render thread and the
 * caller waits up to 5 s (ZSR_ERR_INTERNAL on timeout); if the renderer is destroyed or the device is lost meanwhile
 * the caller is released with ZSR_ERR_STATE or ZSR_ERR_DEVICE_LOST. Offscreen: rendered synchronously on the calling
 * thread at the now_ns of the last zsr_render_frame (ZSR_ERR_STATE if none has been rendered yet).
 * On the 5 s timeout the request is cancelled: a snapshot still queued is dropped, and one already being rendered
 * deletes its temp file instead of replacing the target. ZSR_ERR_STATE from inside the callback. */
ZSR_API zsr_status zsr_snapshot_png(zsr_renderer* r, const char* path_utf8);

/* ---- Statistics ---------------------------------------------------------------------------------------------- */

typedef struct zsr_stats {
    uint32_t struct_size;
    int32_t adapter_is_warp;
    uint64_t frames_rendered, fft_frames_ingested, fft_frames_dropped;
    float gpu_ms_last, gpu_ms_p50, gpu_ms_p95, gpu_ms_p99; /* last 240 frames; -1 until available */
    float frame_interval_ms_p50, frame_interval_ms_p99, render_thread_cpu_pct, refresh_hz; /* -1 if unavailable */
    int64_t present_count_delta, present_refresh_count_delta; /* DXGI frame statistics over the last 10 s; -1 if
                                                                 unavailable */
    uint32_t history_width, history_rows;
} zsr_stats;
/* out->struct_size must be at least the v1 size; only the v1 fields are written. */
ZSR_API zsr_status zsr_get_stats(zsr_renderer* r, zsr_stats* out);

#ifdef __cplusplus
}
#endif

#endif /* ZEESDR_RENDER_H */
