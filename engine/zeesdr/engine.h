// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <json.hpp>
#include <zeesdr/api.h>

namespace zeesdr {

// Headless replacement for SDR++'s sdrpp_main(): config defaults/migration, IQ front end, module loading.
//
// Engine lifecycle (one-shot per process):
//   init() -> 0 ... shutdown()   Exactly one successful init() per process. shutdown() is idempotent.
//   Any later init() -- while running or after shutdown() -- returns ERR_ALREADY_USED (-2) and does nothing,
//   because SDR++ modules cannot be unloaded and the IQ front end cannot be re-initialised.
//   A failed init() with ERR_CONFIG_DIR (-1) leaves the engine unused, so init() may be retried.
//   A wrong-typed or corrupt config.json never fails init(): it is repaired (zeesdr/config_repair.h). If init() still
//   throws, the exception propagates (the C ABI returns ZSE_ERR_INTERNAL) and the state is rolled back: when the
//   failure came before anything irreversible (SDR++ handlers bound, IQ front end started, modules loaded) the engine
//   is unused again and init() may be retried; after that, init() returns ERR_ALREADY_USED and shutdown() is a
//   no-op (restart the process).
//   To restart the engine, restart the process.
class ZEESDR_API Engine {
public:
    enum Result : int {
        OK = 0,
        ERR_CONFIG_DIR = -1,       // configDir missing and could not be created, or not a directory
        ERR_ALREADY_USED = -2,     // init() already called in this process (see below)
        ERR_INVALID_ARG = -3,      // argument out of range
        ERR_NOT_RUNNING = -4,      // engine not initialised, or shut down
    };

    // Highest absolute frequency accepted by tune()/tuneVfo() and read from the config (1 THz, far above any
    // receiver): larger values are rejected (ERR_INVALID_ARG) and never applied or saved.
    static constexpr double kMaxFrequencyHz = 1e12;
    // Phase 3c (3a P11): at most 4 radio instances (receivers): CPU, and the waterfall's VFO colours stay distinct.
    // zse_create_instance refuses a fifth with a plain sentence; the radio module's maxInstances says the same.
    static constexpr int kMaxReceivers = 4;

    // configDir: holds config.json (created if missing). modulesDir: the entries of the "modules" config list are
    // bare file names inside it (others are refused, see moduleFileNameProblem); missing module files are skipped
    // with a warning.
    // One init per process: SDR++ cannot unload modules or re-initialise the IQ front end, so a second
    // init() (also after shutdown()) returns ERR_ALREADY_USED.
    static int init(const std::filesystem::path& configDir, const std::filesystem::path& modulesDir);

    // Changes the IQ front end FFT size (power of two, 1024..524288, as SDR++'s display menu offers). Always use
    // this instead of sigpath::iqFrontEnd.setFFTSize: it grows zeesdr::fftRing() first when the new size exceeds
    // max_bins (bumping its generation) and keeps the bin count written to the ring in step with the front end.
    // The ring is never shrunk. Does not write the config. Must not be called from the FFT thread.
    static int setFFTSize(int size);

    // FFT rate (frames per second, 1..200) and window (0 rectangular, 1 blackman, 2 nuttall, as SDR++'s config
    // "fftWindow"). Do not write the config. ERR_NOT_RUNNING / ERR_INVALID_ARG.
    static int setFFTRate(double fps);
    static int setFFTWindow(int window);

    // IQ front end (SDR++'s source menu): DC blocking ("IQ correction", config "iqCorrection"), I/Q swap (config
    // "invertIQ") and decimation (1, 2, 4 ... 64, config "decimation"; anything else is ERR_INVALID_ARG). Applied live
    // under the engine lock. A decimation change announces the new effective rate through core::setInputSampleRate
    // (SAMPLE_RATE_CHANGED, VFO re-clamp, view reset). Do not write the config. ERR_NOT_RUNNING. Must not be called
    // from the FFT thread or a DSP thread.
    static int setIqDcBlocking(bool enabled);
    static int setIqInvert(bool enabled);
    static int setDecimation(int ratio);

    // ---- Source control (replaces SDR++'s source menu and play button) ----
    // SDR++'s SourceManager has no "selected source" getter and its start() returns nothing, so the engine tracks
    // the selection and running state here. selectSource stores conf["source"], tune stores conf["frequency"].
    // startSource/stopSource emit ZSE_EVT_SOURCE_STARTED / ZSE_EVT_SOURCE_STOPPED (owner = source name).
    // Callers serialise these calls by holding apiMutex() (the C ABI does for every call); they all return
    // ERR_NOT_RUNNING when the engine is not running.
    static int selectSource(const std::string& name);  // ERR_UNKNOWN_SOURCE; ERR_SOURCE_RUNNING while started
    static std::string selectedSource();                // "" if none
    // ERR_NO_SOURCE: nothing selected. ERR_SOURCE_FAILED: the source's start handler called
    // zeesdr::reportSourceStartFailed(); `error` receives its message. OK (no-op) if already running.
    static int startSource(std::string& error);
    static int stopSource();                            // OK (no-op) if not running
    static bool isSourceRunning();                      // started, and not stopped or lost since
    // ERR_INVALID_ARG unless finite and >= 0. ERR_CENTER_LOCKED (nothing changes, config not written) while the
    // selected source has set vfos().centerFrequencyLocked (a recording plays at the frequency it was made at).
    // Moves only the centre: VFO offsets and the view window are kept (Engine::tuneVfo("") also resets the view).
    static int tune(double hz);

    enum SourceResult : int {
        ERR_UNKNOWN_SOURCE = -5,
        ERR_SOURCE_RUNNING = -6,
        ERR_NO_SOURCE = -7,
        ERR_SOURCE_FAILED = -8,
        ERR_CENTER_LOCKED = -9,
    };
    enum : int { ERR_UNKNOWN_VFO = -10, ERR_UNKNOWN_INSTANCE = -11, ERR_NOT_SELECTABLE = -12 };

    // ---- Tuning and view (engine_vfo.cpp; replaces SDR++'s tuner and waterfall view state) ----
    // Every change of the centre frequency (onRetune, also when a module retunes, and Engine::tune with no source
    // selected) and every flip of vfos().centerFrequencyLocked emits ZSE_EVT_FREQUENCY_CHANGED {"hz","locked"}.
    static double centerFrequency();  // vfos().viewCenterHz

    // Renderer zoom window: centre offset from the centre frequency and width, Hz. ERR_INVALID_ARG unless both are
    // finite and spanHz > 0; the window is clamped into the band (a span >= the band means the full band). Does not
    // emit ZSE_EVT_VIEW_CHANGED (the caller is the renderer). ERR_NOT_RUNNING.
    static int setView(double offsetHz, double spanHz);
    struct View {
        double offsetHz, spanHz;
    };
    static View view();  // effective window: {0, band} while none is set or it no longer fits the band

    // Click-to-tune (port of SDR++'s tuner::tune): puts the reference point of VFO `vfo` on hz, snapped to the VFO's
    // snapInterval. "" retunes the centre (Engine::tune, view offset reset to 0). core_settings::tuningMode() Normal:
    // upstream normalTuning (moves the VFO and keeps it inside the view; retunes the centre when it would leave the
    // band); Center: centre = target, VFO offset 0, view offset 0. With vfos().centerFrequencyLocked the VFO moves inside
    // the band in either mode; a target outside the band returns ERR_CENTER_LOCKED and nothing changes (also for "").
    // ERR_INVALID_ARG: hz not finite or < 0, or the centre would have to go below 0 Hz. ERR_UNKNOWN_VFO. Applies VFO
    // offsets with sigpath::vfoManager.setOffset (VFO_CHANGED follows); emits ZSE_EVT_VIEW_CHANGED when it moves the
    // view. Callers hold apiMutex() (the C ABI does).
    static int tuneVfo(const std::string& vfo, double hz);
    // tuneVfo without snapping to the VFO's snapInterval (the scanner, Phase 3a ruling I5: it compares the offset it
    // reads back with what it asked for). Same results and rules otherwise.
    static int tuneVfoExact(const std::string& vfo, double hz);

    // ---- Module instances ----
    // Enables or disables module instance `name` (SDR++'s ModuleManager::enableInstance / disableInstance, as the
    // module manager menu's checkbox). OK and nothing else when it is already in that state; otherwise saves
    // conf["moduleInstances"] and emits ZSE_EVT_MODULES_CHANGED. A disabled instance keeps its settings owner and
    // schema (the module decides what it still accepts: a radio only takes "volume"); a radio removes its VFO
    // (ZSE_EVT_VFO_CHANGED {"removed":true}) and clears its telemetry, and when enabled again gets its VFO back at the
    // saved offset (conf["vfoOffsets"]). ERR_UNKNOWN_INSTANCE, ERR_NOT_RUNNING. Takes apiMutex() (callers usually hold
    // it already); a module's disable() joins its DSP threads on this thread.
    static int enableInstance(const std::string& name, bool enabled);

    // ABI v3 (zse_select_vfo): makes `vfo` the selected VFO. VfoRegistry::select emits onChanged for the old and the
    // new one (ZSE_EVT_VFO_CHANGED for each); conf["selectedVfo"] is saved and Engine::init selects it again when that
    // VFO exists (config::selectedVfoToRestore). Selecting the selected VFO is OK and changes nothing.
    // ERR_UNKNOWN_VFO, ERR_NOT_RUNNING; ERR_NOT_SELECTABLE for a decoder's VFO (Phase 3c review: only receivers are
    // ever selected). Callers hold apiMutex() (the C ABI does).
    static int selectVfo(const std::string& vfo);

    // Process-wide call lock (recursive). The C ABI holds it for the whole body of every serialised zse_* call; the
    // engine task thread (device-lost handling) takes it too, so engine-initiated source changes serialise with
    // those calls. Module worker/DSP threads must never wait for it.
    static std::recursive_mutex& apiMutex();

    // Stops the source, deletes module instances, ends modules, stops the IQ front end and saves the config.
    // Idempotent. First stops and joins the engine task thread (a pending device-lost task is abandoned: the source
    // is stopped here anyway), so it may be called with apiMutex() held, as zse_shutdown does.
    static void shutdown();

private:
    static int tuneVfoImpl(const std::string& vfo, double hz, bool snap);
};

// ---- Engine tasks (Phase 3a ruling B1) ----
// Module worker and DSP threads never take Engine::apiMutex(). Work that must serialise with the C ABI (a retune, a
// per-channel mode or bandwidth change, an auto-stop, a recording's rate-change rollover) is posted here instead: `fn`
// runs later on the engine task thread with Engine::apiMutex() held, tasks in the order they were posted. Never waits;
// callable from any thread, also with module locks held. `owner` names who posted it (a module instance name, the
// settings owner); "" is the engine's own. A task that throws is logged and dropped.
// Lifetime: a task posted before Engine::init is queued and runs once Engine::init has started the task thread. From
// Engine::shutdown on, pending tasks are dropped and later posts are ignored (destroyed without running).
//
// HARD RULE for modules (review of Phase 3a Tasks 3+5, I1): cancelling only drops what is queued at that moment, so a
// thread that keeps posting can queue a task after the cancel, and that task would run after the module is gone. A
// module destructor (and disable(), if it stops the work) must therefore, in this order:
//   1. stop and join every thread of the module that posts tasks;
//   2. call methods().unregisterOwner(name) (which cancels) or cancelEngineTasks(name);
//   3. call cancelEngineTasks(name) once more after the join as a backstop (harmless when nothing is left).
// Only then may members that the tasks capture be destroyed.
ZEESDR_API void postEngineTask(const std::string& owner, std::function<void()> fn);
// Drops every pending task of `owner` (not "": the engine's own tasks are never cancelled), including one the task
// thread has already taken and is waiting to run, and destroys their functions. Off the task thread it returns only
// when no task of that owner is taken any more: one running at the moment is waited for; never call this while
// holding a lock such a task takes. Called from inside a task of that owner, it drops the rest and returns at once.
// The wait never needs Engine::apiMutex(), so it is safe with it held (the C ABI, module destructors). Tasks posted
// after it returns run as usual (see the hard rule above). MethodRegistry::unregisterOwner calls it.
ZEESDR_API void cancelEngineTasks(const std::string& owner);

// Source modules call this from their start handler (SourceManager's startHandler, which runs synchronously inside
// Engine::startSource) when the device cannot be started -- upstream SDR++ sources just log and return. The engine
// then reports ERR_SOURCE_FAILED (C ABI: ZSE_ERR_DEVICE, `message` in zse_last_error) and emits no
// ZSE_EVT_SOURCE_STARTED. Called outside a start, it only logs. `source` is the name the source registered with.
ZEESDR_API void reportSourceStartFailed(const std::string& source, const std::string& message);

// Called by a source from any thread (typically its worker) when the running device is gone. Emits
// ZSE_EVT_DEVICE_LOST {"message": message} plus the keys of `extra` (an object, e.g. {"code": -4}) immediately; then
// the engine task thread -- never the caller's thread, because stop handlers join workers -- takes
// Engine::apiMutex(), stops the source, clears the running state and emits ZSE_EVT_SOURCE_STOPPED {"reason":"lost"}.
// Ignored (no events) if `source` is not the selected source with a start in progress or running, or if this run
// was already reported. The stop is skipped if the run has ended (stopped or restarted) by the time the task runs.
// Never waits for Engine::apiMutex(). A report made while Engine::startSource runs the start handler (from the handler
// itself, or a worker it spawned) is accepted but held back: if the start succeeds, ZSE_EVT_SOURCE_STARTED is emitted,
// then this DEVICE_LOST, then the stop as above; if the start fails, the report is dropped (no DEVICE_LOST, nothing
// stopped).
ZEESDR_API void reportSourceLost(const std::string& source, const std::string& message, const nlohmann::json& extra = {});

// Sources call this when they know whether a usable device is present (RTL-SDR after enumeration). Used only to
// pick the source on a fresh config ("source" == "") or when the saved source is not registered: the first source
// reported available (alphabetical, as SourceManager lists them) wins, else "File" if registered, else the first
// source. Thread-safe; may be called before Engine::init.
ZEESDR_API void reportSourceAvailability(const std::string& source, bool hasDevice);

// Why `name` cannot be used as a module instance name, or "" if it can. Instance names become settings owners (a radio
// instance's owner is its name), so they must not collide with owners the engine or other modules use: "core",
// names starting with "source.", "sink." or "stream.", and every currently registered owner are refused. Used by
// zse_create_instance and for the instances listed in the config. Does not check UTF-8 (the C ABI does).
ZEESDR_API std::string instanceNameProblem(const std::string& name);

// Why `name` (an entry of the config "modules" list) cannot be loaded, or "" if it can. Only bare file names are
// accepted, resolved inside the modules directory: no '/' or '\', no ':' (drive, stream), no "..", no control
// characters, not empty. A config file must not make the engine load a DLL from another directory or a UNC share.
ZEESDR_API std::string moduleFileNameProblem(const std::string& name);

}  // namespace zeesdr
