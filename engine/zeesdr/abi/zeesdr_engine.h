/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * ZeeSDR engine C ABI (zeesdr_core.dll). Must compile as C (tests/abi_c_compile.c checks this).
 *
 * Strings: every char* crossing this ABI is UTF-8 (paths included), NUL-terminated. A string argument that is not
 * valid UTF-8 is refused with ZSE_ERR_INVALID_ARG. JSON results and event payloads are always valid UTF-8: invalid
 * bytes in strings stored by a module are replaced by U+FFFD.
 * zse_set_value rejects JSON nested deeper than 32 levels with ZSE_ERR_INVALID_ARG.
 *
 * JSON-returning calls (buf, cap, needed):
 *   - needed must not be NULL (ZSE_ERR_INVALID_ARG otherwise).
 *   - *needed is always set to the size of the result in bytes INCLUDING the terminating NUL.
 *   - If buf is NULL or cap < *needed: returns ZSE_ERR_BUFFER_TOO_SMALL and writes nothing. Call again with a
 *     buffer of at least *needed bytes (the result may grow between calls; loop until ZSE_OK).
 *   - On ZSE_OK the result is written NUL-terminated.
 *   - Explicit exception (ABI v3): zse_call runs its method on every call, so ZSE_ERR_BUFFER_TOO_SMALL from zse_call
 *     means the method HAS run. Do not call zse_call again with a bigger buffer: fetch the kept result with
 *     zse_last_call_result, which follows the protocol above.
 *
 * Errors: every call except zse_last_error and zse_abi_version sets this thread's last error message: "" on ZSE_OK,
 * otherwise a human-readable English description (naming the owner/key/module concerned). zse_last_error returns it;
 * the pointer stays valid until the next zse_* call on the same thread.
 *
 * String ownership: the engine never takes ownership of a string you pass, and you never free a string it returns.
 *   - zse_last_error returns a pointer into engine-owned thread-local storage: never free it, copy it before the next
 *     zse_* call on that thread. C#: declare the return type as nint (IntPtr) and convert with
 *     Marshal.PtrToStringUTF8 -- never declare it as `string`, or the marshaller frees the engine's buffer with
 *     CoTaskMemFree (heap corruption).
 *   - The callback's `owner` and `payload_json` are valid only during that callback invocation: copy them (C#:
 *     Marshal.PtrToStringUTF8 on nint parameters) before returning or posting them elsewhere.
 *   - JSON results are written into the caller's buffer (see below); the caller owns it.
 *
 * Blocking: some calls can take seconds -- zse_init, zse_shutdown, zse_start (opening a device), zse_stop (waiting
 * for the source's worker), zse_select_source (the source's select handler may touch the device), setting a source's
 * device/refresh settings, and every call while the engine is stopping a lost device (that stop holds the API mutex).
 * Never call zse_* from the UI thread: call from a worker thread and post the result back.
 *
 * Lifecycle: zse_init succeeds at most once per process; the retry rule is stated at zse_init. zse_shutdown is
 * idempotent. Calls other than zse_init, zse_set_event_callback, zse_abi_version and
 * zse_last_error return ZSE_ERR_NOT_INITIALIZED before zse_init and after zse_shutdown (zse_shutdown itself returns
 * ZSE_ERR_NOT_INITIALIZED before zse_init and ZSE_OK after a shutdown).
 *
 * Threading: all functions may be called from any thread. Every call except zse_fft_attach, zse_last_error,
 * zse_abi_version and zse_set_event_callback is serialised on one process-wide recursive API mutex.
 * zse_set_event_callback is exempt because it waits for an in-flight callback, which may itself be waiting for the
 * API mutex.
 *
 * Events: the callback runs on a dedicated engine dispatcher thread with no engine lock held, so it may call any
 * zse_* function -- except zse_shutdown and zse_init, which return ZSE_ERR_INVALID_ARG from inside the callback
 * (shutdown waits for the dispatcher thread to finish). Events are queued in emission order; events emitted while
 * no callback is set are dropped. zse_shutdown delivers every event queued before it returns (shutdown-time events
 * included); after zse_shutdown returns the callback is never called again. During that final drain the callback's
 * own zse_* calls return ZSE_ERR_NOT_INITIALIZED.
 *
 * Event owners and payloads (payload_json is a JSON object):
 *   ZSE_EVT_SETTING_CHANGED      owner = settings owner    {"key": "<key>", "value": <value>}
 *                                "value" is the setting's current value when the event is queued (right after the
 *                                change), not the value that triggered it: after rapid changes several events may
 *                                carry the same newer value. The last event always carries the final value.
 *   ZSE_EVT_SCHEMA_CHANGED       owner = settings owner    {}  (fetch it again with zse_get_schema)
 *   ZSE_EVT_SOURCE_STARTED       owner = source name       {}
 *   ZSE_EVT_SOURCE_STOPPED       owner = source name       {}  or {"reason": "lost"} when the device was lost
 *   ZSE_EVT_DEVICE_LOST          owner = source name       module-defined, at least {"message": ".."}
 *                                RTL-SDR: {"message": "..", "code": <librtlsdr return value>} (the source is then
 *                                stopped: SOURCE_STOPPED {"reason": "lost"} follows). The audio sink reports an output
 *                                device it cannot open with owner = its settings owner "sink.<stream>.Audio" and
 *                                {"message": ".."}; the stream keeps running silently.
 *   ZSE_EVT_OVERLOAD             owner = source name       module-defined
 *                                RTL-SDR: {"overloaded": bool, "fraction": <clipped share of ~100 ms of samples,
 *                                0..1>}; true at most once a second while more than 1% of samples clip, false once
 *                                when the overload has been gone for 300 ms. The File source never sends it.
 *   ZSE_EVT_SAMPLE_RATE_CHANGED  owner = "core"            {"sampleRate": <source Hz>, "effectiveSampleRate": <Hz after decimation>}
 *   ZSE_EVT_VFO_CHANGED          owner = VFO name          VFO object as in zse_list_vfos, or {"name": "..", "removed": true}
 *   ZSE_EVT_FFT_RING_CHANGED     owner = "core"            {"generation": N}  (re-attach with zse_fft_attach)
 *   ZSE_EVT_LOG                  owner = "core"            {"level": "warning"|"error", "message": "..", "suppressed": N}
 *                                Engine and module warnings/errors (message cut at 1024 bytes), at most 10 per second
 *                                after a burst of 20; N = lines dropped by that limit since the previous LOG event.
 *   ZSE_EVT_EVENTS_DROPPED       owner = "core"            {"dropped": N}
 *                                The event queue (65536 events) overflowed because the callback fell behind, and N
 *                                events were dropped. Delivered once, as soon as there is room again, after the
 *                                events queued before the drop. State the UI mirrors from events (settings, schemas,
 *                                VFOs, source state) may be stale: re-read it (zse_list_owners, zse_get_schema,
 *                                zse_list_vfos, ...).
 *   ZSE_EVT_TELEMETRY            owner = telemetry owner   {"owner": "..", "key": "..", "value": <value or null>}
 *                                null = the readout is currently unavailable (source stopped, VFO deleted, ...). See
 *                                zse_get_telemetry for the keys the engine publishes; modules publish the keys of
 *                                their readOnly settings (e.g. Radio "squelchOpen", RTL-SDR "overloadFraction").
 *   ZSE_EVT_VISIBILITY_CHANGED   owner = settings owner    {"visible": {"<key>": bool, ...}}  (only the flipped keys)
 *                                After a change made the "visible" flag of these keys (see zse_get_schema) flip;
 *                                follows the SETTING_CHANGED / SCHEMA_CHANGED that caused it. Like SETTING_CHANGED,
 *                                each bool is the key's visibility when the event is queued, so the last event
 *                                naming a key carries its final visibility. Toggle the controls in place; no refetch.
 *   ZSE_EVT_FREQUENCY_CHANGED    owner = "core"            {"hz": <centre Hz>, "locked": bool}
 *                                On every centre retune (zse_tune, zse_tune_vfo, a source tuning itself) and when only
 *                                "locked" flips (a fixed-centre source selected/deselected). See zse_get_center_frequency.
 *   ZSE_EVT_VIEW_CHANGED         owner = "core"            {"offsetHz": .., "spanHz": ..}
 *                                When the engine moves the view window (zse_tune_vfo); never as an echo of zse_set_view.
 *   ZSE_EVT_MODULES_CHANGED      owner = "core"            {}
 *                                After zse_create_instance, zse_delete_instance and a zse_enable_instance that changed
 *                                the state. Re-read zse_list_modules (and zse_list_owners: instances own settings).
 *
 * Owner naming: "core" (engine: streams, FFT, UI tier, tuning mode); "source.<SourceName>" (name from
 * zse_list_sources); "sink.<stream>.<Provider>" (e.g. "sink.Radio.Audio"); a module instance's name (e.g. "Radio");
 * a VFO is named after the instance that owns it; telemetry owners use the same names. Instance names that would
 * collide are refused (see zse_create_instance).
 * Note the two spellings of a source: source events (SOURCE_STARTED, SOURCE_STOPPED, DEVICE_LOST, OVERLOAD) and
 * zse_list_sources / zse_select_source / zse_get_selected_source use the bare source name ("RTL-SDR"); its settings
 * and telemetry use the owner "source.<name>" ("source.RTL-SDR").
 *
 * Event callback contract (C#): set the callback before zse_init (events emitted while none is set are dropped,
 * including init-time schemas and warnings). The callback runs on the engine dispatcher thread: copy the strings,
 * post to the UI thread (DispatcherQueue.TryEnqueue) and return; never block synchronously on the UI thread
 * (zse_set_event_callback waits for an in-flight callback, so blocking there can deadlock). Keep the delegate /
 * function pointer alive for the process lifetime (or until replaced). Re-read state on SCHEMA_CHANGED (that
 * owner), MODULES_CHANGED and EVENTS_DROPPED (everything).
 *
 * Config ownership: the engine repairs config.json and drops keys it does not know; the shell keeps its own
 * settings (window layout, pinned settings, tips) in a separate file.
 *
 * ABI version: zse_abi_version() returns ZSE_ABI_VERSION of the DLL (3). It may be called at any time, also before
 * zse_init and after zse_shutdown; it takes no lock and does not touch the last error. It is the one exception to
 * the NOT_INITIALIZED / last-error / API-mutex rules above.
 */
#ifndef ZEESDR_ENGINE_H
#define ZEESDR_ENGINE_H

#include <stddef.h>
#include <stdint.h>
#include <zeesdr/fft/fft_ring.h>

#if defined(_WIN32)
#if defined(ZEESDR_BUILDING_CORE)
#define ZSE_API __declspec(dllexport)
#else
#define ZSE_API __declspec(dllimport)
#endif
#else
#define ZSE_API __attribute__((visibility("default")))
#endif
/* Policy: the version goes up whenever this header gains anything; nothing is removed or changed (additive only). */
#define ZSE_ABI_VERSION 3u

#ifdef __cplusplus
extern "C" {
#endif

typedef enum { ZSE_OK=0, ZSE_ERR_NOT_INITIALIZED, ZSE_ERR_ALREADY_INITIALIZED, ZSE_ERR_NOT_FOUND,
               ZSE_ERR_INVALID_ARG, ZSE_ERR_TYPE_MISMATCH, ZSE_ERR_OUT_OF_RANGE, ZSE_ERR_REJECTED,
               ZSE_ERR_BUFFER_TOO_SMALL, ZSE_ERR_DEVICE, ZSE_ERR_INTERNAL } zse_status;
typedef enum { ZSE_EVT_SETTING_CHANGED=1, ZSE_EVT_SCHEMA_CHANGED, ZSE_EVT_SOURCE_STARTED, ZSE_EVT_SOURCE_STOPPED,
               ZSE_EVT_DEVICE_LOST, ZSE_EVT_OVERLOAD, ZSE_EVT_SAMPLE_RATE_CHANGED, ZSE_EVT_VFO_CHANGED,
               ZSE_EVT_FFT_RING_CHANGED, ZSE_EVT_LOG, ZSE_EVT_EVENTS_DROPPED,
               /* ABI v2 (numbers are pinned; never renumber, only append) */
               ZSE_EVT_TELEMETRY=12, ZSE_EVT_VISIBILITY_CHANGED=13, ZSE_EVT_FREQUENCY_CHANGED=14,
               ZSE_EVT_VIEW_CHANGED=15, ZSE_EVT_MODULES_CHANGED=16 } zse_event_type;
/* owner and payload_json are engine-owned and valid only until the callback returns: copy them. */
typedef void (*zse_event_cb)(zse_event_type type, const char* owner, const char* payload_json, void* user);

/* config_dir: holds config.json (created if missing). modules_dir: module DLLs listed in the config "modules" list,
 * whose entries must be bare file names inside modules_dir (names with a path separator, ':', or ".." are skipped with
 * a ZSE_EVT_LOG warning).
 * zse_init succeeds at most once per process (SDR++ modules cannot be unloaded: restart the process to restart the
 * engine). Retry rule: ZSE_ERR_INVALID_ARG (NULL/invalid UTF-8, or config_dir cannot be created / is not a
 * directory) and ZSE_ERR_INTERNAL from a failure before any module was loaded leave the engine uninitialised, so
 * zse_init may be called again. After a success, after zse_shutdown, or after a ZSE_ERR_INTERNAL failure past
 * module loading, it returns ZSE_ERR_ALREADY_INITIALIZED.
 * A wrong-typed or corrupt config.json is repaired, never an error. A file that does not parse or nests deeper than
 * 64 levels is renamed to "config.json.corrupt-<YYYYMMDD-HHMMSS>" (the newest 3 are kept; module config files the
 * same) and replaced by defaults, with a ZSE_EVT_LOG warning. */
ZSE_API zse_status zse_init(const char* config_dir, const char* modules_dir);
/* Stops the source, deletes module instances, saves the config, then drains and stops the event dispatcher. */
ZSE_API zse_status zse_shutdown(void);
/* Engine-owned, thread-local: never free; valid until the next zse_* call on this thread (C#: return nint, then
 * Marshal.PtrToStringUTF8; see "String ownership"). */
ZSE_API const char* zse_last_error(void);
/* cb may be NULL (no events). Allowed before zse_init. When called outside the callback, returns only after any
 * invocation of the previous callback has finished (so its `user` may then be freed). */
ZSE_API zse_status zse_set_event_callback(zse_event_cb cb, void* user);
/* JSON-returning calls: write into buf; if cap too small return ZSE_ERR_BUFFER_TOO_SMALL and set *needed */
/* [{"name","loaded","instances":[..]}], instance names per module. Since ABI v2 each entry also has
 * "instanceInfo": [{"name": "..", "enabled": bool}, ...], the same instances in the same order with their state
 * (see zse_enable_instance). */
ZSE_API zse_status zse_list_modules(char* buf, size_t cap, size_t* needed);
/* ZSE_ERR_INVALID_ARG also for instance names that would collide with a settings owner: "core", names starting with
 * "source.", "sink." or "stream.", and any existing owner (instance names become settings owners).
 * Create and delete save the instance list in config.json and emit ZSE_EVT_MODULES_CHANGED (since ABI v2). */
ZSE_API zse_status zse_create_instance(const char* module, const char* instance);
ZSE_API zse_status zse_delete_instance(const char* instance);
ZSE_API zse_status zse_list_sources(char* buf, size_t cap, size_t* needed);      /* ["File","RTL-SDR",...] */
ZSE_API zse_status zse_select_source(const char* name);
/* ZSE_ERR_DEVICE: no source selected, or the source reported a start failure (see zse_last_error). */
ZSE_API zse_status zse_start(void);
ZSE_API zse_status zse_stop(void);
/* hz: the centre frequency, finite, 0 <= hz <= 1e12; anything else is ZSE_ERR_INVALID_ARG (nothing applied or saved).
 * ZSE_ERR_REJECTED while the selected source has a fixed centre frequency (the file source). */
ZSE_API zse_status zse_tune(double hz);
/* JSON array of every settings owner name, e.g. ["core", "source.File", "source.RTL-SDR", "sink.Radio.Audio",
 * "Radio"] (order not significant). Re-read on ZSE_EVT_MODULES_CHANGED and ZSE_EVT_EVENTS_DROPPED. */
ZSE_API zse_status zse_list_owners(char* buf, size_t cap, size_t* needed);
/* {"owner": "..", "settings": [ {setting}, ... ]}. Each setting: "key", "group", "label", "unit", "type" ("bool"|"int"|
 * "float"|"enum"|"frequency"|"string"|"file"|"action"|"color", and since ABI v3 "folder"), "min", "max", "step",
 * "options" [{"value","label",
 * "help"}], "default", "value", "tier" ("simple"|"advanced"), "visibleWhen", "help" {"short","detail","effect",
 * "whenToChange"}, "related" [keys], and since ABI v2:
 *   "visible"        bool: the engine's evaluation of visibleWhen against the owner's values and the context
 *                    variables @source (selected source, "" when none) and @tier (core setting ui.tier). An empty or
 *                    unparseable expression is visible. Tier filtering is left to the shell. Kept current by
 *                    ZSE_EVT_VISIBILITY_CHANGED.
 *   "readOnly"       bool: a readout (e.g. a signal level). Its "value" is always null; the live value arrives as
 *                    telemetry. zse_set_value on it returns ZSE_ERR_REJECTED ("'<owner>'/'<key>' is read-only").
 *   "fileExtensions" ["file" settings only] extensions the file picker should offer, e.g. [".wav"]; [] = any file.
 * Since ABI v3, type "folder": a string holding a full folder path on a local drive ("C:\Recordings"), or "" for
 * "unset" (the module's default folder). Otherwise: at most 1024 bytes of valid UTF-8; no control character and none of
 * < > " | ? *; starting with a drive letter, ':' and '\' (no UNC "\\server\share", no "\\?\" prefix, no ':' later);
 * no segment that is "..", ends with a space or a dot, or is a reserved device name (CON, PRN, AUX, NUL, COM1-9,
 * LPT1-9, also with an extension). The full list is in docs/module-porting.md. zse_set_value refuses any other string
 * with ZSE_ERR_OUT_OF_RANGE (a non-string: ZSE_ERR_TYPE_MISMATCH). The shell offers a folder picker; the folder need
 * not exist yet. A folder setting is never readOnly and has no "fileExtensions". */
ZSE_API zse_status zse_get_schema(const char* owner, char* buf, size_t cap, size_t* needed);
/* The setting's current value as bare JSON of its type, e.g. 0.5, true, "WFM", 101100000.0 ("frequency" is a number
 * in Hz, "color" a "#RRGGBB[AA]" string, "enum" the option's "value"); null for "action" and readOnly settings
 * (read those with zse_get_telemetry). ZSE_ERR_NOT_FOUND: unknown owner or key. */
ZSE_API zse_status zse_get_value(const char* owner, const char* key, char* buf, size_t cap, size_t* needed);
/* json_value: the new value as JSON text of the setting's type (as zse_get_value returns it, e.g. "true", "\"WFM\"").
 * ZSE_ERR_TYPE_MISMATCH / ZSE_ERR_OUT_OF_RANGE / ZSE_ERR_REJECTED (refused by the module, or readOnly) / NOT_FOUND. */
ZSE_API zse_status zse_set_value(const char* owner, const char* key, const char* json_value);
ZSE_API zse_status zse_invoke_action(const char* owner, const char* key);
/* JSON array of VFO objects (also the payload of ZSE_EVT_VFO_CHANGED):
 *   {"name": "Radio", "offsetHz": .., "bandwidthHz": .., "minBw": .., "maxBw": .., "snapInterval": ..,
 *    "reference": 0|1|2, "bandwidthLocked": bool, "selected": bool}
 *   name            the VFO's name (= the owning module instance)
 *   offsetHz        offset of the VFO's REFERENCE POINT from the centre frequency (Hz); the tuned frequency shown to
 *                   the user is centre + offsetHz
 *   reference       which edge offsetHz names: 0 = lower (passband [offsetHz, offsetHz + bandwidthHz], USB-style),
 *                   1 = centre ([offsetHz - bandwidthHz/2, offsetHz + bandwidthHz/2]), 2 = upper
 *                   ([offsetHz - bandwidthHz, offsetHz], LSB-style); all relative to the centre frequency
 *   bandwidthHz     passband width; minBw / maxBw bound what zse_vfo_set_bandwidth accepts (it clamps)
 *   snapInterval    Hz; zse_tune_vfo rounds the target to a multiple of it (0 = no snapping)
 *   bandwidthLocked true when the decoder fixes the bandwidth (zse_vfo_set_bandwidth returns ZSE_ERR_REJECTED)
 *   selected        the VFO the UI should treat as selected (the first VFO created while none was selected; the next
 *                   remaining one when it is deleted). */
ZSE_API zse_status zse_list_vfos(char* buf, size_t cap, size_t* needed);
/* hz: the new offsetHz (offset of the VFO's reference point, see zse_list_vfos); must be finite. It is clamped as
 * tuning, offset restore and the sample-rate re-clamp do: the whole passband stays inside the band
 * [-effective sample rate / 2, +effective sample rate / 2] (a passband wider than the band is centred). The result is
 * saved like any user move (see zse_tune_vfo). */
ZSE_API zse_status zse_vfo_set_offset(const char* vfo, double hz);
ZSE_API zse_status zse_vfo_set_bandwidth(const char* vfo, double hz);
/* Current FFT ring header; stays readable for the life of the process. Re-attach on ZSE_EVT_FFT_RING_CHANGED. */
ZSE_API zse_status zse_fft_attach(const zse_fft_ring** out);
/* ABI v2: version of this DLL's ABI (ZSE_ABI_VERSION). Callable any time; does not touch the last error. */
ZSE_API uint32_t zse_abi_version(void);
/* ABI v2: JSON string with the selected source name (e.g. "RTL-SDR"), or null when none is selected. */
ZSE_API zse_status zse_get_selected_source(char* buf, size_t cap, size_t* needed);
/* ABI v2: *running = 1 while the selected source is started (zse_start), else 0 -- also after
 * ZSE_EVT_SOURCE_STOPPED {"reason": "lost"}. ZSE_ERR_INVALID_ARG if running is NULL. */
ZSE_API zse_status zse_is_running(int* running);
/* ABI v2: the tuned centre frequency in Hz (also when no source runs), and *locked = 1 while the selected source has
 * a fixed centre (the file source: zse_tune is rejected, zse_tune_vfo only moves VFOs). locked may be NULL.
 * ZSE_ERR_INVALID_ARG if hz is NULL. ZSE_EVT_FREQUENCY_CHANGED reports every change of either. */
ZSE_API zse_status zse_get_center_frequency(double* hz, int* locked);
/* ABI v2: tunes `vfo` so its reference point lands on hz, snapped to the VFO's snapInterval. NULL or "" retunes the
 * centre (and resets the view offset to 0).
 * Core setting tuning.mode "normal": moves the VFO (and the view window, to keep the VFO inside it) when the target fits
 * the band, else retunes the centre (upstream SDR++ tuner: the VFO lands a tenth of the view inside the band edge it
 * came from); "center": retunes the centre to the target, VFO offset 0, view offset 0.
 * With a fixed-centre source the VFO moves inside the band in either mode (its passband is kept inside the band); a
 * target outside it returns ZSE_ERR_REJECTED and nothing changes. Because the passband is pulled back inside the band,
 * a target near the band edge can leave the VFO short of hz -- by up to its bandwidth for a lower/upper-referenced
 * (SSB) VFO -- while the call still returns ZSE_OK; the offset actually applied arrives in ZSE_EVT_VFO_CHANGED.
 * NULL or "" returns ZSE_ERR_REJECTED while the centre is fixed.
 * ZSE_ERR_NOT_FOUND: no such VFO. ZSE_ERR_INVALID_ARG: hz not finite, < 0 or > 1e12, or the centre would leave
 * 0..1e12 Hz (nothing applied or saved).
 * Emits ZSE_EVT_VFO_CHANGED, ZSE_EVT_FREQUENCY_CHANGED (retune) and ZSE_EVT_VIEW_CHANGED (view moved) as they apply.
 * Every VFO move except the engine's own clamps is saved in config.json ("vfoOffsets": zse_tune_vfo,
 * zse_vfo_set_offset, and moves made by a module) and restored (clamped into the band) when a VFO of that name is
 * created again; a sample rate change places every VFO inside the new band (ZSE_EVT_VFO_CHANGED), starting from its
 * saved offset. Engine clamps (restore, sample-rate re-clamp) are not saved: a VFO clamped during a temporary rate
 * drop returns to its saved position when the rate rises again. */
ZSE_API zse_status zse_tune_vfo(const char* vfo, double hz);
/* Since ABI v3 (additive, beta.6): zse_tune_vfo without rounding to the VFO's snapInterval: the VFO lands on hz itself
 * (a double-click, renderer TUNE with b = 1). Same errors and behaviour otherwise. */
ZSE_API zse_status zse_tune_vfo_exact(const char* vfo, double hz);
/* ABI v2: renderer zoom window, as a centre offset from the centre frequency and a width (Hz). Default: the full band.
 * Clamped into the band (a span >= the band selects the full band). Engine tuning keeps the VFO inside it; a change
 * of the effective sample rate resets it to the full band (ZSE_EVT_VIEW_CHANGED; the same rate again keeps it).
 * ZSE_ERR_INVALID_ARG unless both are finite and span_hz > 0. Does not emit ZSE_EVT_VIEW_CHANGED. */
ZSE_API zse_status zse_set_view(double offset_hz, double span_hz);
/* ABI v2: the effective view window ({0, band} when none is set). ZSE_ERR_INVALID_ARG if a pointer is NULL. */
ZSE_API zse_status zse_get_view(double* offset_hz, double* span_hz);
/* ABI v2: latest telemetry of `owner` as a JSON object {"<key>": value, ...} ({} when none yet). Keys whose value is
 * currently null (unavailable) are left out. ZSE_ERR_NOT_FOUND if owner is neither a settings owner, a VFO nor has
 * published telemetry. ZSE_EVT_TELEMETRY carries every change (at most 10 per second per key; the last value of a burst
 * always arrives; a value equal to the previous one is not sent again).
 * Engine telemetry: every VFO (owner = VFO name) publishes "signalDbfs" (strongest FFT bin in its passband, dBFS) and
 * "snrDb" (that minus the mean of one bandwidth on either side, dB), rounded to 0.1, at most every 100 ms while a
 * source runs. Both go null when the source stops (any reason, before ZSE_EVT_SOURCE_STOPPED) and when the VFO
 * cannot be measured (outside the band); a deleted VFO's telemetry is cleared (null for every key). */
ZSE_API zse_status zse_get_telemetry(const char* owner, char* buf, size_t cap, size_t* needed);
/* ABI v2: enables (enabled != 0) or disables a module instance, like the checkbox in SDR++'s module manager. ZSE_OK and
 * nothing else when it is already in that state; otherwise the state is saved in config.json (restored at the next
 * zse_init) and ZSE_EVT_MODULES_CHANGED follows. ZSE_ERR_NOT_FOUND: no such instance.
 * A disabled instance stays in zse_list_modules ("instanceInfo" enabled false) and keeps its settings owner: it is
 * still listed by zse_list_owners with the same schema, but the module decides which settings it still accepts. A
 * disabled radio rejects everything except "volume" (ZSE_ERR_REJECTED), removes its VFO (ZSE_EVT_VFO_CHANGED
 * {"removed": true}) and clears its telemetry (owner = instance name: null for every key, zse_get_telemetry then
 * returns {}). Enabled again, its VFO comes back at its saved offset (see zse_tune_vfo). */
ZSE_API zse_status zse_enable_instance(const char* instance, int enabled);

/* ABI v3: calls `method` on a settings owner (a module instance name, or "core") for structured data that is not a
 * setting (a scanner's channel list, a recorder's station label). params_json: JSON text, or NULL for null.
 * Limits: at most 1 MiB (1048576 bytes), nesting at most 32 levels, valid UTF-8 and valid JSON; owner and method must be
 * UTF-8 (ZSE_ERR_INVALID_ARG otherwise, and the method does not run). ZSE_ERR_NOT_FOUND: unknown owner or method.
 * Other errors are the method's own, one of: ZSE_ERR_REJECTED (with a plain sentence in zse_last_error),
 * ZSE_ERR_OUT_OF_RANGE, ZSE_ERR_TYPE_MISMATCH, ZSE_ERR_DEVICE or ZSE_ERR_INTERNAL (it failed unexpectedly, or returned
 * a status outside this list).
 * The method runs exactly once per call, with the API mutex held (methods return within 100 ms). On ZSE_OK its JSON
 * result ("null" when it returns nothing) is written to buf. ZSE_ERR_BUFFER_TOO_SMALL is the exception to the buffer
 * protocol at the top of this header: the method ran and its result was kept (*needed is its size including the NUL);
 * fetch it with zse_last_call_result, never by calling zse_call again. needed must not be NULL. */
ZSE_API zse_status zse_call(const char* owner, const char* method, const char* params_json,
                            char* buf, size_t cap, size_t* needed);
/* ABI v3: the result of this thread's last zse_call, as JSON ("null" when there was none, or that call failed with
 * anything but ZSE_ERR_BUFFER_TOO_SMALL). Kept until the next zse_call on this thread; the usual buffer protocol. */
ZSE_API zse_status zse_last_call_result(char* buf, size_t cap, size_t* needed);
/* ABI v3: makes `vfo` the selected VFO (the "selected" flag of zse_list_vfos). Emits ZSE_EVT_VFO_CHANGED for the
 * previously selected VFO, then for the new one, and saves "selectedVfo" in config.json; zse_init selects it again when
 * a VFO of that name exists. Selecting the selected VFO is ZSE_OK and emits nothing. ZSE_ERR_NOT_FOUND: no such VFO.
 * ZSE_ERR_INVALID_ARG: NULL or not UTF-8. */
ZSE_API zse_status zse_select_vfo(const char* vfo);

#ifdef __cplusplus
}
#endif

#endif /* ZEESDR_ENGINE_H */
