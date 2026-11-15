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
 *
 * Errors: every call except zse_last_error sets this thread's last error message: "" on ZSE_OK, otherwise a
 * human-readable English description (naming the owner/key/module concerned). zse_last_error returns it; the
 * pointer stays valid until the next zse_* call on the same thread.
 *
 * Lifecycle: zse_init succeeds once per process. zse_shutdown is idempotent. zse_init after a successful
 * zse_init (also after zse_shutdown) returns ZSE_ERR_ALREADY_INITIALIZED: SDR++ modules cannot be unloaded, so
 * restarting the engine means restarting the process. Calls other than zse_init, zse_set_event_callback and
 * zse_last_error return ZSE_ERR_NOT_INITIALIZED before zse_init and after zse_shutdown (zse_shutdown itself returns
 * ZSE_ERR_NOT_INITIALIZED before zse_init and ZSE_OK after a shutdown).
 *
 * Threading: all functions may be called from any thread. Every call except zse_fft_attach, zse_last_error and
 * zse_set_event_callback is serialised on one process-wide recursive API mutex. zse_set_event_callback is exempt
 * because it waits for an in-flight callback, which may itself be waiting for the API mutex.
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
 *   ZSE_EVT_SOURCE_STOPPED       owner = source name       {}
 *   ZSE_EVT_DEVICE_LOST          owner = source name       module-defined, at least {"message": "..."}
 *   ZSE_EVT_OVERLOAD             owner = source name       module-defined
 *   ZSE_EVT_SAMPLE_RATE_CHANGED  owner = "core"            {"sampleRate": <source Hz>, "effectiveSampleRate": <Hz after decimation>}
 *   ZSE_EVT_VFO_CHANGED          owner = VFO name          VFO object as in zse_list_vfos, or {"name": "..", "removed": true}
 *   ZSE_EVT_FFT_RING_CHANGED     owner = "core"            {"generation": N}  (re-attach with zse_fft_attach)
 *   ZSE_EVT_LOG                  reserved, not emitted yet
 *   ZSE_EVT_EVENTS_DROPPED       owner = "core"            {"dropped": N}
 *                                The event queue (65536 events) overflowed because the callback fell behind, and N
 *                                events were dropped. Delivered once, as soon as there is room again, after the
 *                                events queued before the drop. State the UI mirrors from events (settings, schemas,
 *                                VFOs, source state) may be stale: re-read it (zse_list_owners, zse_get_schema,
 *                                zse_list_vfos, ...).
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

#ifdef __cplusplus
extern "C" {
#endif

typedef enum { ZSE_OK=0, ZSE_ERR_NOT_INITIALIZED, ZSE_ERR_ALREADY_INITIALIZED, ZSE_ERR_NOT_FOUND,
               ZSE_ERR_INVALID_ARG, ZSE_ERR_TYPE_MISMATCH, ZSE_ERR_OUT_OF_RANGE, ZSE_ERR_REJECTED,
               ZSE_ERR_BUFFER_TOO_SMALL, ZSE_ERR_DEVICE, ZSE_ERR_INTERNAL } zse_status;
typedef enum { ZSE_EVT_SETTING_CHANGED=1, ZSE_EVT_SCHEMA_CHANGED, ZSE_EVT_SOURCE_STARTED, ZSE_EVT_SOURCE_STOPPED,
               ZSE_EVT_DEVICE_LOST, ZSE_EVT_OVERLOAD, ZSE_EVT_SAMPLE_RATE_CHANGED, ZSE_EVT_VFO_CHANGED,
               ZSE_EVT_FFT_RING_CHANGED, ZSE_EVT_LOG, ZSE_EVT_EVENTS_DROPPED } zse_event_type;
typedef void (*zse_event_cb)(zse_event_type type, const char* owner, const char* payload_json, void* user);

/* config_dir: holds config.json (created if missing). modules_dir: module DLLs listed in the config.
 * ZSE_ERR_INVALID_ARG: NULL/invalid UTF-8, or config_dir cannot be created / is not a directory (may retry).
 * A wrong-typed or corrupt config.json is repaired, never an error. ZSE_ERR_INTERNAL: start-up failed unexpectedly;
 * zse_init may be retried if the failure came before modules were loaded, otherwise it returns
 * ZSE_ERR_ALREADY_INITIALIZED (restart the process). */
ZSE_API zse_status zse_init(const char* config_dir, const char* modules_dir);
/* Stops the source, deletes module instances, saves the config, then drains and stops the event dispatcher. */
ZSE_API zse_status zse_shutdown(void);
ZSE_API const char* zse_last_error(void);                       /* thread-local, valid until next call on this thread */
/* cb may be NULL (no events). Allowed before zse_init. When called outside the callback, returns only after any
 * invocation of the previous callback has finished (so its `user` may then be freed). */
ZSE_API zse_status zse_set_event_callback(zse_event_cb cb, void* user);
/* JSON-returning calls: write into buf; if cap too small return ZSE_ERR_BUFFER_TOO_SMALL and set *needed */
ZSE_API zse_status zse_list_modules(char* buf, size_t cap, size_t* needed);      /* [{"name","loaded","instances":[..]}] */
/* ZSE_ERR_INVALID_ARG also for instance names that would collide with a settings owner: "core", names starting with
 * "source.", "sink." or "stream.", and any existing owner (instance names become settings owners). */
ZSE_API zse_status zse_create_instance(const char* module, const char* instance);
ZSE_API zse_status zse_delete_instance(const char* instance);
ZSE_API zse_status zse_list_sources(char* buf, size_t cap, size_t* needed);      /* ["File","RTL-SDR",...] */
ZSE_API zse_status zse_select_source(const char* name);
/* ZSE_ERR_DEVICE: no source selected, or the source reported a start failure (see zse_last_error). */
ZSE_API zse_status zse_start(void);
ZSE_API zse_status zse_stop(void);
/* ZSE_ERR_REJECTED while the selected source has a fixed centre frequency (the file source). */
ZSE_API zse_status zse_tune(double hz);
ZSE_API zse_status zse_list_owners(char* buf, size_t cap, size_t* needed);
ZSE_API zse_status zse_get_schema(const char* owner, char* buf, size_t cap, size_t* needed);
ZSE_API zse_status zse_get_value(const char* owner, const char* key, char* buf, size_t cap, size_t* needed);
ZSE_API zse_status zse_set_value(const char* owner, const char* key, const char* json_value);
ZSE_API zse_status zse_invoke_action(const char* owner, const char* key);
ZSE_API zse_status zse_list_vfos(char* buf, size_t cap, size_t* needed);
/* hz must be finite; it is clamped to +-half the effective sample rate (the visible span). */
ZSE_API zse_status zse_vfo_set_offset(const char* vfo, double hz);
ZSE_API zse_status zse_vfo_set_bandwidth(const char* vfo, double hz);
/* Current FFT ring header; stays readable for the life of the process. Re-attach on ZSE_EVT_FFT_RING_CHANGED. */
ZSE_API zse_status zse_fft_attach(const zse_fft_ring** out);

#ifdef __cplusplus
}
#endif

#endif /* ZEESDR_ENGINE_H */
