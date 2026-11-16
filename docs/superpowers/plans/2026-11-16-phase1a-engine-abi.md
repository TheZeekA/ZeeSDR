# ZeeSDR Phase 1a — Engine ABI Gaps Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Close every engine/ABI gap the WinUI shell and the renderer need (source lifecycle, centre frequency and tuning, VFO offset persistence, engine-evaluated visibility, telemetry, log forwarding, instance enable/disable, config durability, install/export) so Phases 1b–1e never have to reimplement engine logic in C#.

**Architecture:** Everything lands in the existing headless engine (`engine/zeesdr/` + the four ported modules under `engine/sdrpp/`). The C ABI (`zeesdr_engine.h`, `zeesdr_core.dll`) grows additively to ABI version 2: new event types and functions are appended, nothing is renumbered or re-signed. Pure logic (tuner geometry, telemetry throttling, log throttling, signal meter) lives in small unit-tested classes in the `zeesdr_support` object library; the engine wires them to SDR++ objects; the ABI exposes them.

**Tech Stack:** C++20, MSVC, CMake ≥ 3.28 + Ninja, vcpkg manifest mode, GoogleTest, SDR++ core (pinned subtree at `engine/sdrpp/`), nlohmann/json.

**Spec:** `docs/superpowers/specs/2026-11-15-zeesdr-design.md` (§5.1, §5.3, §6.1–6.6, §7, §9 Phase 1). Requirements source: `docs/superpowers/phase0-handoff.md` ("Phase 1 must start with an engine task", "Deferred items by phase → Phase 1").

## Global Constraints

- Windows 10 1809 (build 17763)+, x64. Every new source file starts with `// SPDX-License-Identifier: GPL-3.0-or-later` (`<!-- ... -->` in Markdown, `#` in CMake/PowerShell).
- Never edit `engine/sdrpp/core/src/dsp/` (sole exception, by ruling after Task 12: the `// ZeeSDR: lost-wakeup fix` lines in `dsp/buffer/ring_buffer.h` and `dsp/buffer/frame_buffer.h`, recorded in `docs/upstream-sync.md`). Every other edit under `engine/sdrpp/` carries a `// ZeeSDR:` comment and a row in `docs/upstream-sync.md` (same task).
- **ABI is additive only:** never renumber or reorder `zse_status` / `zse_event_type`, never change an existing function signature, never remove or retype an existing JSON field or payload key (adding keys is fine). New functions are appended at the end of `zeesdr_engine.h`. `ZSE_ABI_VERSION` is `2` after this plan.
- `zeesdr_engine.h` must still compile as C (`engine/tests/abi_c_compile.c`).
- Every new `zse_*` function follows the existing conventions in the header: UTF-8 strings (invalid → `ZSE_ERR_INVALID_ARG`), `(buf, cap, needed)` for JSON results, thread-local last error, serialised on the API mutex, `ZSE_ERR_NOT_INITIALIZED` outside init..shutdown.
- Event payloads are JSON objects; events are only queued under engine locks (`EventBus::emit`), never delivered synchronously.
- The engine never blocks on the UI; module worker/DSP threads never wait for the API mutex.
- DLL name stays `zeesdr_core.dll`.
- Every descriptor has `help.short`; `tier: simple` non-readOnly descriptors also have `detail`, `effect`, `whenToChange` (lint).
- Automated tests never need hardware: use fake sources registered with `sigpath::sourceManager.registerSource` from the test (as `test_engine_abi.cpp` and `test_engine_init.cpp` do) and synthetic WAVs (`tests/support/iq_wav.h`). Hardware steps are marked **[HW]** and batched for the owner.
- `scripts/check-no-imgui.ps1` stays clean; `git diff --stat engine/sdrpp/core/src/dsp` against the previous upstream-synced commit lists only the allowlisted lost-wakeup patches (`dsp/buffer/ring_buffer.h`, `dsp/buffer/frame_buffer.h`).
- Solo developer + Claude: tasks are strictly sequential.
- Build/test (from a shell where `. scripts/devshell.ps1` was run): `cmake --build build/windows-x64-debug` then `ctest --test-dir build/windows-x64-debug --output-on-failure -R <regex>`.

## Review Focus

1. **Device lost report racing a user stop/start** (dongle unplugged, user presses Stop then Start on another source before the engine's stop task runs) — the stale report must not stop the new run. Test: Task 4 `SourceLost.StaleReportIgnoredAfterRestart`.
2. **Tuning a VFO to a frequency outside a fixed-centre recording** (file source) — `ZSE_ERR_REJECTED`, VFO, view and centre unchanged; inside the recording the VFO just moves. Test: Task 5 `TuneVfo.LockedCenterOutOfSpanRejected`, `TuneVfo.LockedCenterInSpanMovesVfo`.
3. **Sample rate drops while a VFO sits near the band edge** (RTL-SDR 2.4 MS/s → 250 kS/s) — offset re-clamped inside the new span, persisted, `VFO_CHANGED` emitted, view reset with `VIEW_CHANGED`. Test: Task 6 `VfoOffsets.ReclampOnSampleRateDrop`.
4. **Log flood, including logging under engine locks** (a module warning thousands of times a second; `EventBus` logging its own overflow) — at most 10 LOG events/s plus a `suppressed` count, no deadlock or recursion. Test: Task 2 `LogForwarder.FloodIsThrottled`, `EngineAbiLog.LogFromInsideEmitPathDoesNotDeadlock`.
5. **Stale telemetry after stop/disable/delete** (UI keeps showing −42 dBFS after the dongle stops) — every key of the owner is published as `null` and the snapshot becomes `{}`. Test: Task 8 `Telemetry.ClearOwnerPublishesNulls`, Task 10 `Instances.DisableClearsTelemetry`.

---

## File Structure

```
engine/zeesdr/
  abi/zeesdr_engine.h            MODIFY  ABI v2: version, appended events/functions, contracts
  abi/engine_abi.cpp             MODIFY  new zse_* calls, new event subscriptions
  engine.h / engine.cpp          MODIFY  source lifecycle (lost, availability, getters), apiMutex, task thread
  engine_internal.h              CREATE  ConfigLock + helpers shared by engine*.cpp (not installed)
  engine_vfo.cpp                 CREATE  tuneVfo, view window, vfoOffsets restore/persist, re-clamp
  core_settings.h / .cpp         MODIFY  "ui.tier", "tuning.mode" core settings
  core_globals.cpp               MODIFY  setInputSampleRate → re-clamp hook
  log_sink.h                     CREATE  declaration of the flog → ZeeSDR hook (defined in upstream flog.cpp)
  events/log_forwarder.h/.cpp    CREATE  throttled warning/error → ZSE_EVT_LOG
  telemetry/telemetry.h/.cpp     CREATE  read-only telemetry hub (throttle, snapshot)
  telemetry/signal_meter.h       CREATE  per-VFO strength/SNR from an FFT frame (port of calculateVFOSignalInfo)
  tuning/tuner.h/.cpp            CREATE  pure port of upstream tuner normal/centre geometry
  settings/descriptor.h          MODIFY  readOnly, fileExtensions
  settings/registry.h/.cpp       MODIFY  context vars, per-setting visibility, onVisibilityChanged, ReadOnly
  settings/lint.cpp              MODIFY  readOnly/fileExtensions rules
  view/vfo_registry.h/.cpp       MODIFY  setCenterLocked + onCenterLockChanged, view window fields
  CMakeLists.txt                 MODIFY  new sources, zeesdr::abi target, install/export
engine/sdrpp/core/src/utils/flog.cpp           MODIFY  call ZeeSDR sink (logged upstream edit)
engine/sdrpp/core/src/config.cpp               MODIFY  FlushFileBuffers, autosave retry, setPath no-throw
engine/sdrpp/source_modules/file_source/src/main.cpp      MODIFY  setCenterLocked, fileExtensions
engine/sdrpp/source_modules/rtl_sdr_source/src/main.cpp   MODIFY  reportSourceLost, availability, overload telemetry, config fixes
engine/sdrpp/source_modules/rtl_sdr_source/src/overload_meter.h  MODIFY  per-window fraction accessor
engine/sdrpp/decoder_modules/radio/src/radio_module.h     MODIFY  telemetry descriptors + tick, volume while disabled
engine/sdrpp/decoder_modules/radio/src/squelch_probe.h    CREATE  pass-through block reporting squelch gate state
engine/sdrpp/decoder_modules/radio/src/demod.h, demodulators/wfm.h, cw.h  MODIFY  telemetry(), help fixes
engine/vcpkg-ports/rtlsdr-blog/CMakeLists.txt  MODIFY  config find_dependency matches link interface
engine/vcpkg-ports/libvolk/portfile.cmake       MODIFY  pin MarkupSafe
engine/vcpkg.json                               MODIFY  drop glfw3
engine/tests/
  test_tuner.cpp test_telemetry.cpp test_log_forwarder.cpp          CREATE (zeesdr_tests)
  test_abi_sources.cpp test_abi_settings_v2.cpp test_abi_events_v2.cpp  CREATE (zeesdr_abi_tests)
  test_instances.cpp                                                CREATE (zeesdr_module_tests)
  install_consumer/CMakeLists.txt, install_consumer/main.c          CREATE
  test_engine_abi_lifecycle.cpp test_config.cpp test_registry.cpp test_visible_when.cpp test_lint.cpp
  test_radio_golden.cpp test_rtl_sdr.cpp test_file_source.cpp test_audio_sink.cpp test_cli.cpp  MODIFY
  support/iq_wav.h/.cpp                                             MODIFY  multi-tone FM
tools/zeesdr-cli/main.cpp        MODIFY  new event names, --telemetry, stale-peak
scripts/*.ps1, .github/workflows/engine.yml, README.md               MODIFY (Task 13)
docs/upstream-sync.md docs/module-porting.md docs/superpowers/specs/2026-11-15-zeesdr-design.md
docs/superpowers/plans/ROADMAP.md                                   MODIFY (Task 14)
```

---

### Task 1: ABI v2 groundwork and contracts

**Files:**
- Modify: `engine/zeesdr/abi/zeesdr_engine.h`, `engine/zeesdr/abi/engine_abi.cpp`, `engine/tests/abi_c_compile.c`, `tools/zeesdr-cli/main.cpp`
- Test: `engine/tests/test_abi_events_v2.cpp` (new, added to `zeesdr_abi_tests` in `engine/tests/CMakeLists.txt`), `engine/tests/test_cli.cpp`

**Interfaces:**
- Produces (header):
  ```c
  #define ZSE_ABI_VERSION 2u
  ZSE_API uint32_t zse_abi_version(void);   /* = ZSE_ABI_VERSION of the DLL; callable any time; does not touch last error */
  ```
  Appended to `zse_event_type` after `ZSE_EVT_EVENTS_DROPPED` (=11), with explicit values:
  `ZSE_EVT_TELEMETRY=12, ZSE_EVT_VISIBILITY_CHANGED=13, ZSE_EVT_FREQUENCY_CHANGED=14, ZSE_EVT_VIEW_CHANGED=15, ZSE_EVT_MODULES_CHANGED=16`.
  Payload table rows added now (emitted by later tasks): TELEMETRY owner=telemetry owner `{"owner","key","value"}`; VISIBILITY_CHANGED owner=settings owner `{"visible":{"<key>":bool,...}}` (only flipped keys); FREQUENCY_CHANGED owner `"core"` `{"hz":<centre Hz>,"locked":bool}`; VIEW_CHANGED owner `"core"` `{"offsetHz","spanHz"}`; MODULES_CHANGED owner `"core"` `{}`; LOG owner `"core"` `{"level":"warning"|"error","message":"..","suppressed":N}`; SOURCE_STOPPED gains optional `"reason":"lost"`.
- Header comment blocks to add (exact contracts):
  - **Owner naming:** `"core"` (engine: streams, FFT, UI tier, tuning mode); `"source.<SourceName>"` (name from `zse_list_sources`); `"sink.<stream>.<Provider>"` (e.g. `sink.Radio.Audio`); a module instance's name (e.g. `"Radio"`); a VFO is named after the instance that owns it; telemetry owners use the same names. Instance names that would collide are refused (see `zse_create_instance`).
  - **Event callback contract (C#):** set the callback before `zse_init` (events emitted while none is set are dropped, including init-time schemas and warnings); the callback runs on the engine dispatcher thread: copy the strings, post to the UI thread (`DispatcherQueue.TryEnqueue`) and return — never block synchronously on the UI thread (`zse_set_event_callback` waits for an in-flight callback, so blocking there can deadlock); keep the delegate/function pointer alive for the process lifetime (or until replaced); re-read state on `SCHEMA_CHANGED` (that owner), `MODULES_CHANGED` and `EVENTS_DROPPED` (everything).
  - **Config ownership:** the engine repairs `config.json` and drops keys it does not know; the shell keeps its own settings (window layout, pinned settings, tips) in a separate file.
  - `zse_init` comment reworded (deferred item): "succeeds at most once per process" and the retry rule stated once.

- [ ] **Step 1: Write failing tests** in `test_abi_events_v2.cpp`: `AbiV2.VersionIs2` (`zse_abi_version() == 2u && ZSE_ABI_VERSION == 2u`, and `zse_last_error()` unchanged by the call); `AbiV2.EventNumbersArePinned` (`static_assert`s for every existing value 1..11 and the five new ones). Add the same `static_assert`s (C11 `_Static_assert`) to `abi_c_compile.c`. In `test_cli.cpp`: `Cli.PrintsNewEventNames` — run `zeesdr-cli --list-event-names` (new flag, prints one name per line and exits) and expect `TELEMETRY`, `VISIBILITY_CHANGED`, `FREQUENCY_CHANGED`, `VIEW_CHANGED`, `MODULES_CHANGED`.
- [ ] **Step 2: Run** `ctest ... -R "AbiV2|Cli.PrintsNewEventNames"` → FAIL (does not compile).
- [ ] **Step 3: Implement** the header additions, `zse_abi_version` in `engine_abi.cpp` (outside `call()`), the CLI event-name table entries and `--list-event-names`. Also fix the deferred **CLI stale-peak** flag: when `write_seq` has not advanced since the previous peak line, print `peak n/a (no new FFT frame)` instead of re-printing the old peak.
- [ ] **Step 4: Run** → PASS; full `ctest` still green.
- [ ] **Step 5: Commit** — `feat(abi): ABI v2 groundwork, pinned event numbers, callback and owner contracts`

### Task 2: Forward flog warnings/errors as `ZSE_EVT_LOG`

**Files:**
- Create: `engine/zeesdr/log_sink.h`, `engine/zeesdr/events/log_forwarder.h/.cpp`
- Modify: `engine/sdrpp/core/src/utils/flog.cpp` (upstream, logged), `engine/zeesdr/events/event_bus.cpp`, `engine/zeesdr/engine.cpp`, `engine/zeesdr/CMakeLists.txt`, `docs/upstream-sync.md`
- Test: `engine/tests/test_log_forwarder.cpp` (zeesdr_tests), `engine/tests/test_abi_events_v2.cpp`

**Interfaces:**
- Produces:
  ```cpp
  // log_sink.h (defined in flog.cpp; upstream flog has no hook)
  namespace flog { using ZeeSdrSink = void (*)(Type type, const std::string& message);
                   void zeesdrSetSink(ZeeSdrSink sink); }   // nullptr = none; atomic store
  // log_forwarder.h
  namespace zeesdr {
  class ZEESDR_API LogForwarder {
   public:
    using Sink = std::function<void(const std::string& level, const std::string& message, uint64_t suppressed)>;
    using Clock = std::function<std::chrono::steady_clock::time_point()>;
    LogForwarder(Sink sink, Clock clock = std::chrono::steady_clock::now, double ratePerSec = 10.0, int burst = 20);
    void onLog(int flogType, const std::string& message);  // forwards TYPE_WARNING/TYPE_ERROR only; thread-safe
  };
  }
  ```
  Engine wiring: `Engine::init` (before loading modules) installs a sink that calls a process-wide `LogForwarder` whose sink emits `ZSE_EVT_LOG` (owner `"core"`, payload per Task 1; message truncated to 1024 bytes at a UTF-8 boundary); `Engine::shutdown` uninstalls it after the last log line.
- Rules: token bucket (rate 10/s, burst 20); dropped messages are counted and the count goes into the next forwarded event's `suppressed` (0 otherwise). A `thread_local` guard makes `onLog` a no-op when re-entered on the same thread (the emit path may itself log). `EventBus` must not call `flog` while holding its mutex: move its overflow warning after the unlock.

- [ ] **Step 1: Write failing tests** — `LogForwarder.IgnoresInfoAndDebug`; `LogForwarder.ForwardsWarningAndError` (levels `"warning"`, `"error"`); `LogForwarder.FloodIsThrottled` (fake clock fixed: 100 warnings → exactly 20 forwarded; advance clock 1 s, one more warning → forwarded with `suppressed == 80`); `LogForwarder.ReentrantCallIsDropped` (sink calls `onLog` again → no recursion, one event). In `test_abi_events_v2.cpp`: `EngineAbiLog.WarningBecomesLogEvent` (`flog::warn("zeesdr-test {0}", 42)` → LOG event with level `warning`, message containing `zeesdr-test 42`); `EngineAbiLog.LogFromInsideEmitPathDoesNotDeadlock` (with a callback that sleeps 1 ms, emit > `EventBus::kMaxQueued` events from a thread so the bus logs its overflow warning; completes within 10 s and an `EVENTS_DROPPED` arrives).
- [ ] **Step 2: Run** `-R "LogForwarder|EngineAbiLog"` → FAIL.
- [ ] **Step 3: Implement.** In `flog.cpp` `__log__`, after the line is written to the console: `if (auto s = zsdrSink.load()) s(type, out);` (one `std::atomic<ZeeSdrSink>` plus `zeesdrSetSink`, marked `// ZeeSDR:`). Add the upstream-sync row.
- [ ] **Step 4: Run** → PASS.
- [ ] **Step 5: Commit** — `feat(engine): forward warnings and errors as ZSE_EVT_LOG (throttled)`

### Task 3: Config durability, repair and default source

**Files:**
- Modify: `engine/sdrpp/core/src/config.cpp` (upstream, logged), `engine/zeesdr/engine.h/.cpp`, `engine/zeesdr/config_repair.h`, `docs/upstream-sync.md`
- Test: `engine/tests/test_config.cpp`, `engine/tests/test_engine_abi_lifecycle.cpp`

**Interfaces:**
- Produces:
  ```cpp
  // engine.h
  // Sources call this when they know whether a usable device is present (RTL-SDR after enumeration). Used only to
  // pick the source on a fresh config ("source" == ""): the first source reported available (registration order)
  // wins, else "File" if registered, else the first source. Thread-safe; may be called before Engine::init.
  ZEESDR_API void reportSourceAvailability(const std::string& source, bool hasDevice);
  ```
  `config::repair` additionally: each child of `bandColors` / `vfoColors` must be a string `#RRGGBB` or `#RRGGBBAA` (hex, case-insensitive), otherwise it is removed; missing default `bandColors` children are restored from the default.
  `ConfigManager` (`config.h` unchanged): `save()` writes the temp file with `CreateFileW`/`WriteFile`, calls `FlushFileBuffers` before `CloseHandle`, then `MoveFileExW`; a failed save sets a file-local flag so `autoSaveWorker` sets `changed = true` again and retries on its next pass; `setPath` catches `std::exception` from `std::filesystem::absolute`, logs, and leaves `path` empty (deferred "zsdrPath throw").
  Refused config instances: the existing `flog::warn` in `loadModules` (name problem / module not loaded) is now delivered as LOG by Task 2; reword both to user language: `Module instance '<name>' from the config was not created: <reason>`.

- [ ] **Step 1: Write failing tests** — `test_config.cpp`: `ConfigRepair.ColorChildrenTypeChecked` (`bandColors.amateur = 5`, `bandColors.custom = "#12345"`, `vfoColors.Radio = []`, `vfoColors.X = "#a1b2c3"` → amateur restored to default, custom removed, `vfoColors.Radio` removed, `X` kept); `ConfigManagerSave.FailedSaveIsRetriedByAutosave` (point the manager at a path whose parent is a read-only file so save fails, then make the parent writable; within 3 s the config exists); `ConfigManagerSave.SetPathNeverThrows` (`setPath(std::string(70000, 'a'))` does not throw; `save()` logs and does not throw). `test_engine_abi_lifecycle.cpp` (fresh process each): `AbiLifecycle.FreshConfigPrefersAvailableHardware` (before `zse_init`, register fake sources `File` and `RTL-SDR` and call `reportSourceAvailability("RTL-SDR", true)` → `config.json` after shutdown has `"source":"RTL-SDR"`); `AbiLifecycle.FreshConfigFallsBackToFile` (no availability report → `"File"`); `AbiLifecycle.SavedSourceWins` (config `"source":"File"` + RTL available → `"File"`); `AbiLifecycle.RefusedInstanceIsReported` (config instance named `core` → a LOG event whose message contains `'core'` and `was not created`, callback set before init).
- [ ] **Step 2: Run** `-R "ConfigRepair|ConfigManagerSave|AbiLifecycle"` → FAIL.
- [ ] **Step 3: Implement** (selection logic in `initLocked` where it currently picks `sources.front()`).
- [ ] **Step 4: Run** → PASS.
- [ ] **Step 5: Commit** — `fix(engine): durable config saves with retry, colour repair, hardware-first default source`

### Task 4: Source lifecycle — lost device, running state, selected source

**Files:**
- Modify: `engine/zeesdr/engine.h/.cpp`, `engine/zeesdr/abi/engine_abi.cpp`, `engine/zeesdr/abi/zeesdr_engine.h`
- Test: `engine/tests/test_abi_sources.cpp` (new, in `zeesdr_abi_tests`), `engine/tests/test_engine_abi_lifecycle.cpp`

**Interfaces:**
- Produces:
  ```cpp
  // engine.h
  static std::recursive_mutex& apiMutex();   // process-wide call lock; the C ABI holds it for every serialised call
                                             // (moved from engine_abi.cpp so engine-owned threads can take it)
  static bool isSourceRunning();
  // Called by a source from any thread (typically its worker) when the running device is gone. Emits
  // ZSE_EVT_DEVICE_LOST {"message"} immediately, then an engine task thread stops the source (never on the caller's
  // thread: stop handlers join workers), clears the running state and emits ZSE_EVT_SOURCE_STOPPED
  // {"reason":"lost"}. Ignored if the source is not the selected, running one, or if the run it belongs to has
  // already ended (stopped/restarted) by the time the task runs.
  ZEESDR_API void reportSourceLost(const std::string& source, const std::string& message);
  ```
  ```c
  /* JSON string with the selected source name, or null when none */
  ZSE_API zse_status zse_get_selected_source(char* buf, size_t cap, size_t* needed);
  ZSE_API zse_status zse_is_running(int* running);   /* *running = 1/0; ZSE_ERR_INVALID_ARG if NULL */
  ```
- Mechanics (decided): `Engine` keeps a `uint64_t runId` incremented by every successful `startSource`; `reportSourceLost` captures it. One engine task thread (started in `init`, joined in `shutdown`) runs posted tasks; a task takes `apiMutex()` by polling `try_lock` every 10 ms while the engine is running, so `shutdown` (which holds `apiMutex`) can set a stop flag and join without deadlock — an abandoned lost-task is harmless because shutdown stops the source anyway.

- [ ] **Step 1: Write failing tests** with a fake source `FakeLost` whose start handler spawns a worker thread and whose stop handler joins it (joining itself would throw — proves stop runs off the worker); the worker calls `reportSourceLost` only while the test's `std::atomic<bool> loseNextRun` is set: `SourceLost.StopsOffWorkerAndEmitsInOrder` (worker calls `zeesdr::reportSourceLost("FakeLost","unplugged")` and returns → events `DEVICE_LOST {"message":"unplugged"}` then `SOURCE_STOPPED {"reason":"lost"}`; `zse_is_running` → 0; `zse_start` succeeds again); `SourceLost.StaleReportIgnoredAfterRestart` (hold `Engine::apiMutex()` from the test thread, report lost, call `Engine::stopSource` + `startSource` while holding it, release → no second `SOURCE_STOPPED`, still running); `SourceLost.ReportFromNonSelectedSourceIgnored`; `SourceState.GettersTrackSelectionAndRunning` (the ABI test engine loads no modules, so before the test registers a source `zse_get_selected_source` → `null`; after selecting → `"FakeLost"`; `zse_is_running` 0/1 around start/stop; NULL out-arg → `ZSE_ERR_INVALID_ARG`); `SourceLost.ShutdownWhileTaskPendingDoesNotHang` (report lost while the test holds `apiMutex`, then `Engine::shutdown()` from that thread — returns within 5 s; run in `zeesdr_abi_lifecycle_tests` since it ends the engine).
- [ ] **Step 2: Run** `-R "SourceLost|SourceState"` → FAIL.
- [ ] **Step 3: Implement.** Update the `SOURCE_STOPPED` row in the header payload table.
- [ ] **Step 4: Run** → PASS.
- [ ] **Step 5: Commit** — `feat(engine): reportSourceLost, running/selected-source getters`

### Task 5: Centre frequency state and headless tuning

**Files:**
- Create: `engine/zeesdr/tuning/tuner.h/.cpp`, `engine/zeesdr/engine_vfo.cpp`, `engine/zeesdr/engine_internal.h` (move `ConfigLock` here from `engine.cpp`)
- Modify: `engine/zeesdr/view/vfo_registry.h/.cpp`, `engine/zeesdr/engine.h/.cpp`, `engine/zeesdr/core_settings.h/.cpp`, `engine/zeesdr/abi/*`, `engine/sdrpp/source_modules/file_source/src/main.cpp`, `docs/upstream-sync.md`
- Test: `engine/tests/test_tuner.cpp` (zeesdr_tests), `engine/tests/test_abi_sources.cpp`, `engine/tests/test_radio_golden.cpp`

**Interfaces:**
- Produces:
  ```cpp
  namespace zeesdr::tuning {
  struct Geometry { double centerHz, spanHz, viewOffsetHz, viewSpanHz, vfoGeneralOffsetHz, vfoCenterOffsetHz, vfoBandwidthHz; };
  struct Plan { double centerHz; double vfoGeneralOffsetHz; double viewOffsetHz; bool retune; };
  Plan planNormal(const Geometry& g, double targetHz);   // port of tuner::normalTuning
  Plan planCenter(const Geometry& g, double targetHz);   // port of tuner::centerTuning: centre=target, offsets 0
  double snap(double hz, double interval);               // interval <= 0 -> hz; else roundl(hz/interval)*interval
  double centerOffsetOf(const VfoState& v);              // Lower: off+bw/2, Upper: off-bw/2, Center: off
  }
  // vfo_registry.h additions
  void setCenterLocked(bool locked);            // stores centerFrequencyLocked, emits onCenterLockChanged on change
  Signal<bool> onCenterLockChanged;
  std::atomic<double> viewOffsetHz{0}, viewSpanHz{0};   // renderer zoom window; span 0 = full band
  // engine.h
  static double centerFrequency();              // vfos().viewCenterHz
  static int setView(double offsetHz, double spanHz);   // ERR_INVALID_ARG unless finite, span > 0; clamped into band
  static int tuneVfo(const std::string& vfo, double hz); // "" = centre tuning; ERR_UNKNOWN_VFO, ERR_CENTER_LOCKED, ERR_INVALID_ARG
  enum : int { ERR_UNKNOWN_VFO = -10, ERR_UNKNOWN_INSTANCE = -11 };
  // core_settings.h
  enum class TuningMode { Normal, Center };
  ZEESDR_API TuningMode tuningMode();   // core setting "tuning.mode" Enum normal|center, advanced, default normal,
                                        // persisted as SDR++'s config key "centerTuning" (bool)
  ```
  ```c
  ZSE_API zse_status zse_get_center_frequency(double* hz, int* locked);  /* locked may be NULL */
  /* Tunes `vfo` so its reference point lands on hz, snapped to the VFO's snapInterval. NULL or "" retunes the centre.
   * tuning.mode normal: moves the VFO (and the view window) when the target fits the band, else retunes the centre
   * (upstream SDR++ tuner); center: retunes the centre, VFO offset 0. With a fixed-centre source the VFO moves inside
   * the band; a target outside it returns ZSE_ERR_REJECTED and nothing changes. */
  ZSE_API zse_status zse_tune_vfo(const char* vfo, double hz);
  ZSE_API zse_status zse_set_view(double offset_hz, double span_hz);  /* renderer zoom; engine tuning keeps the VFO inside it */
  ZSE_API zse_status zse_get_view(double* offset_hz, double* span_hz);
  ```
  Events: `FREQUENCY_CHANGED {"hz","locked"}` from the existing `onRetune` handler (every retune, module-initiated included) and from `onCenterLockChanged` (lock flip without retune) — "locked" folded into this event, no separate lock event. `VIEW_CHANGED` whenever the engine itself moves the view (a tuning plan or a reset); `zse_set_view` does not echo.
- Port rule (decided): all plan offsets are **general (reference-point) offsets** and the engine applies them with `sigpath::vfoManager.setOffset`. Upstream mixes `setOffset`/`setCenterOffset` in branches that only agree for centre-referenced VFOs; ZeeSDR applies them uniformly so that after any tune `centerHz + vfoGeneralOffsetHz == snapped target`.

- [ ] **Step 1: Write failing tests** — `test_tuner.cpp` (span 2.4e6, centre 100e6, full view, VFO centre-ref bw 200e3 at offset 0 unless stated): `Tuner.InViewMovesVfoOnly` (target 100.5e6 → offset 0.5e6, retune false); `Tuner.AboveBandRetunes` (target 101.5e6 → centre 102.36e6, offset −860e3, retune true); `Tuner.ZoomedViewFollowsVfo` (view span 600e3: target 100.4e6 → view offset 540e3, offset 400e3, no retune); `Tuner.BelowBandRetunes` (mirror of above: target 98.5e6 → centre 97.64e6, offset +860e3); `Tuner.CenterModeRecentres` (target 100.7e6 → centre 100.7e6, offset 0, view 0); `Tuner.LowerReferenceKeepsTargetOnReference` (Lower-ref VFO, target 101.5e6 → `centerHz + vfoGeneralOffsetHz == 101.5e6`); `Tuner.Snap` (`snap(100.5004e6, 100e3) == 100.5e6`, interval 0 → unchanged). `test_abi_sources.cpp` (fake unlocked source recording tune calls, `core::setInputSampleRate(2.4e6)`, a VFO created with `sigpath::vfoManager.createVFO`): `TuneVfo.NormalModeRetunesSourceAndEmitsFrequencyChanged` (centre 100e6, VFO bw 200e3 at offset 0, `zse_tune_vfo(vfo, 101.5e6)` → source tune handler got 102.36e6; `FREQUENCY_CHANGED {"hz":102.36e6,"locked":false}`; `zse_get_center_frequency` agrees); `TuneVfo.CenterModeViaCoreSetting` (`tuning.mode` = `"center"` → `config.json` `centerTuning:true`; tune → centre = target); `TuneVfo.LockedCenterInSpanMovesVfo` and `TuneVfo.LockedCenterOutOfSpanRejected` (fake source calls `vfos().setCenterLocked(true)` in select → `FREQUENCY_CHANGED` with `locked:true`; in-span target moves VFO only, out-of-span returns `ZSE_ERR_REJECTED` and nothing changes); `TuneVfo.UnknownVfoAndBadArgs` (`ZSE_ERR_NOT_FOUND`, NaN → `ZSE_ERR_INVALID_ARG`); `View.SetGetAndEngineMoveEmitsViewChanged`. `test_radio_golden.cpp`: `Radio.WfmOffCarrierViaTuneVfo` (WFM tone at carrier offset +150 kHz in a 1.024 MS/s file, `zse_tune_vfo("Radio", center+150e3)` → 1 kHz tone dominant, SNR > 30 dB — also closes the deferred "WFM off-carrier test").
- [ ] **Step 2: Run** `-R "Tuner|TuneVfo|View|WfmOffCarrier"` → FAIL.
- [ ] **Step 3: Implement.** file_source: replace both direct `centerFrequencyLocked =` writes with `setCenterLocked(...)` (update its upstream-sync row). `zse_tune` keeps its behaviour (centre only).
- [ ] **Step 4: Run** → PASS.
- [ ] **Step 5: Commit** — `feat(engine): headless SDR++ tuner, view window, centre frequency getter and event`

### Task 6: VFO offset persistence and re-clamp on sample-rate change

**Files:**
- Modify: `engine/zeesdr/engine_vfo.cpp`, `engine/zeesdr/engine.cpp` (bind/unbind handlers), `engine/zeesdr/core_globals.cpp`
- Test: `engine/tests/test_abi_sources.cpp`

**Interfaces:**
- Consumes: `tuning::centerOffsetOf`, `ConfigLock` (Task 5).
- Produces (behaviour; no new ABI):
  - Restore: an `EventHandler<VFOManager::VFO*>` on `sigpath::vfoManager.onVfoCreated` reads `conf["vfoOffsets"][name]`; if it is a finite number, clamps it so the VFO stays inside the band (`|off| ≤ span/2 − bw/2`, 0 if bw ≥ span) and applies it with `setOffset`. Clamping always applies (upstream clamped only after init; ZeeSDR never restores a VFO outside the band).
  - Persist: a `vfos().onChanged` subscriber writes `conf["vfoOffsets"][name] = offsetHz` when it differs — only for names already restored (a `restored` set filled by the restore handler, cleared on removal). The VFO constructor publishes offset 0 before `onVfoCreated` fires; without the set that 0 would overwrite the stored offset.
  - Re-clamp: `core::setInputSampleRate` (core_globals.cpp) calls `void zeesdr::detail::onSampleRateChanged(double effectiveSr)` (declared in `engine_internal.h`, defined in `engine_vfo.cpp`) after updating `viewBandwidthHz`: every VFO is clamped as above (persisted through the subscriber), the view resets to full band (`viewOffsetHz=0, viewSpanHz=0`) and `VIEW_CHANGED` is emitted.

- [ ] **Step 1: Write failing tests** — `VfoOffsets.RestoredOnRecreate` (create VFO `T1`, `zse_tune_vfo` to offset 123000, delete, recreate with offset 0 → offset 123000; `config.json` `vfoOffsets.T1 == 123000` after `core::configManager.save()`); `VfoOffsets.RestoreClampsIntoBand` (config value 9e9 → clamped to span/2 − bw/2); `VfoOffsets.NonNumericIgnored` (`"vfoOffsets": {"T2": "x"}` → offset stays at creation value, no crash); `VfoOffsets.ReclampOnSampleRateDrop` (offset 1.0e6 at 2.4e6, then `core::setInputSampleRate(250000)` → offset == 125000 − bw/2, `VFO_CHANGED` and `VIEW_CHANGED {"offsetHz":0,...}` received, persisted).
- [ ] **Step 2: Run** `-R VfoOffsets` → FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** → PASS.
- [ ] **Step 5: Commit** — `feat(engine): persist and restore VFO offsets, re-clamp on sample-rate change`

### Task 7: Read-only descriptors, file filters and engine-evaluated visibility

**Files:**
- Modify: `engine/zeesdr/settings/descriptor.h`, `registry.h/.cpp`, `lint.cpp`, `engine/zeesdr/core_settings.cpp`, `engine/zeesdr/engine.cpp`, `engine/zeesdr/abi/engine_abi.cpp`, `engine/zeesdr/abi/zeesdr_engine.h`, `engine/sdrpp/source_modules/file_source/src/main.cpp`
- Test: `engine/tests/test_registry.cpp`, `test_lint.cpp`, `test_abi_settings_v2.cpp` (new, zeesdr_abi_tests), `test_file_source.cpp`

**Interfaces:**
- Produces:
  ```cpp
  // descriptor.h (appended fields)
  bool readOnly = false;                    // telemetry readout: schema only, value via zse_get_telemetry; any type but Action
  std::vector<std::string> fileExtensions;  // File type: e.g. {".wav"}; empty = any file
  // registry.h
  enum class SetResult { Ok, UnknownOwner, UnknownKey, TypeMismatch, OutOfRange, Rejected, ReadOnly };  // ReadOnly appended
  struct VisibilityChange { std::string owner; std::map<std::string, bool> visible; };  // flipped keys only
  void setContext(const std::string& var, nlohmann::json value);  // "@source" | "@tier"; re-evaluates every owner
  std::optional<bool> visible(const std::string& owner, const std::string& key) const;
  Signal<VisibilityChange> onVisibilityChanged;
  ```
  Schema JSON per setting gains `"visible": bool`, `"readOnly": bool`, and for File settings `"fileExtensions": [...]`. `readOnly` settings have `"value": null`.
- Visibility rules (decided): evaluated with the existing `VisibleWhen` grammar; context = same-owner values, `@source` = selected source name (`""` when none), `@tier` = core setting `ui.tier`. Parsed expressions are cached per entry (parse on register/replace); an expression that does not parse evaluates to **visible** (lint fails the build anyway; never hide a setting by accident). Re-evaluated after `set`, `setFromModule`, `replaceDescriptors` and `setContext`; `onVisibilityChanged` is emitted after locks are released and after the `onValueChanged` that caused it. `registerOwner` computes the initial state without an event (the schema carries it). `tier` filtering stays a shell concern (the user can pin advanced settings into Simple), so `visible` reflects `visibleWhen` only.
- Event choice: **`ZSE_EVT_VISIBILITY_CHANGED`**, not `SCHEMA_CHANGED`. A radio mode switch flips ~15 settings; `SCHEMA_CHANGED` would make the shell refetch and rebuild the whole panel (losing focus/scroll) many times a session, while the flip payload lets it toggle `Visibility` in place. The schema's `"visible"` stays authoritative for refetches.
- Core settings (`core_settings.cpp`): `ui.tier` Enum `simple|advanced`, default `simple`, tier simple (full help), persisted as new config key `"uiTier"` (added to `defaultConfig()` so repair keeps it); its handler calls `settings().setContext("@tier", value)`. `Engine::selectSource`, `initLocked` and `onSourceUnregister` call `setContext("@source", name)`.
- `set()` on a `readOnly` key → `SetResult::ReadOnly` → `ZSE_ERR_REJECTED` with message `"'<owner>'/'<key>' is read-only"`.
- Lint: readOnly descriptors need only `help.short` (exempt from the simple-tier detail/effect/whenToChange rule); `readOnly` + `Action` is an error; `fileExtensions` only on File type, each starting with `.`.
- file_source: `path` gets `fileExtensions = {".wav"}` (deferred "file-type filter").

- [ ] **Step 1: Write failing tests** — `test_registry.cpp`: `SettingsRegistry.SchemaHasVisibleFlag` (`b` with `visibleWhen:"a"`, a=false → `visible:false`); `SettingsRegistry.SetFlipsVisibilityAndEmits` (set a=true → one `VisibilityChange{owner,{b:true}}`, emitted after `onValueChanged`); `SettingsRegistry.SetFromModuleFlipsVisibility`; `SettingsRegistry.ContextVarsReevaluateAllOwners` (two owners using `@tier=='advanced'` → two changes on `setContext("@tier","advanced")`); `SettingsRegistry.UnparseableExpressionIsVisible`; `SettingsRegistry.ReadOnlyRejectsSet` (`ReadOnly`, value stays null); and replace the unbounded spin loops in existing concurrency tests with a 5 s deadline that `FAIL()`s (deferred "test deadlines"). `test_lint.cpp`: `Lint.ReadOnlyNeedsOnlyShortHelp`, `Lint.ReadOnlyActionIsError`, `Lint.FileExtensionsRules`. `test_abi_settings_v2.cpp`: `Visibility.TierFlipEmitsVisibilityChanged` (test owner with `visibleWhen:"@tier=='advanced'"`; `zse_set_value("core","ui.tier","\"advanced\"")` → `VISIBILITY_CHANGED` `{"visible":{"x":true}}`; `config.json` `uiTier:"advanced"`); `Visibility.SourceContext` (owner with `@source=='FakeA'`, select fake sources A then B → visible true then false); `ReadOnly.SetValueRejected`. `test_file_source.cpp`: `FileSource.PathHasWavExtensionFilter`. `test_radio_golden.cpp`: extend `Radio.ModeSwitchHidesSettings` to assert the schema's `deemphasis.visible` itself flips and a `VISIBILITY_CHANGED` for `Radio` arrives.
- [ ] **Step 2: Run** `-R "SettingsRegistry|Lint|Visibility|ReadOnly|FileSource.PathHas|ModeSwitch"` → FAIL.
- [ ] **Step 3: Implement**; subscribe `onVisibilityChanged` in `engine_abi.cpp` `subscribe()/unsubscribe()`; document the new schema keys and the event in the header.
- [ ] **Step 4: Run** → PASS; `ModuleSchemas.AllLoadedModulesLintClean` still passes.
- [ ] **Step 5: Commit** — `feat(engine): engine-evaluated visibleWhen, ui.tier, read-only and file-filter descriptors`

### Task 8: Telemetry hub and per-VFO signal meter

**Files:**
- Create: `engine/zeesdr/telemetry/telemetry.h/.cpp`, `engine/zeesdr/telemetry/signal_meter.h`
- Modify: `engine/zeesdr/engine.cpp` (FFT release path, start/stop, VFO removal), `engine/zeesdr/abi/*`, `engine/zeesdr/CMakeLists.txt`, `tools/zeesdr-cli/main.cpp`
- Test: `engine/tests/test_telemetry.cpp` (zeesdr_tests), `engine/tests/test_abi_events_v2.cpp`

**Interfaces:**
- Produces:
  ```cpp
  namespace zeesdr {
  class ZEESDR_API Telemetry {
   public:
    using Sink = std::function<void(const std::string& owner, const std::string& key, const nlohmann::json& value)>;
    using Clock = std::function<std::chrono::steady_clock::time_point()>;
    Telemetry(Sink sink, Clock clock = std::chrono::steady_clock::now,
              std::chrono::milliseconds minInterval = std::chrono::milliseconds(100), bool startFlusher = true);
    ~Telemetry();                                   // stops the flusher thread
    void publish(const std::string& owner, const std::string& key, nlohmann::json value);  // null = unavailable
    nlohmann::json snapshot(const std::string& owner) const;   // {"key": value} without nulls; {} if unknown
    bool hasOwner(const std::string& owner) const;
    void clearOwner(const std::string& owner);      // publishes null (unthrottled) for every non-null key, forgets owner
    void pump();                                    // emits pending values whose interval elapsed (flusher calls it every 20 ms)
  };
  ZEESDR_API Telemetry& telemetry();               // sink -> events(): ZSE_EVT_TELEMETRY
  namespace meter {  // port of ImGui::WaterFall::calculateVFOSignalInfo (gui/widgets/waterfall.cpp)
  bool vfoSignalInfo(const float* fftDb, uint32_t bins, double spanHz, double vfoCenterOffsetHz,
                     double vfoBandwidthHz, float& strengthDbfs, float& snrDb);
  }
  }
  ```
  ```c
  /* Latest telemetry of `owner` as a JSON object ({} when none yet). ZSE_ERR_NOT_FOUND if owner is neither a
   * settings owner nor has published telemetry. */
  ZSE_API zse_status zse_get_telemetry(const char* owner, char* buf, size_t cap, size_t* needed);
  ```
- Rules: per (owner,key): a value equal to the last emitted one is not re-emitted; otherwise it is emitted at once if ≥ `minInterval` has passed since that key's last emission, else stored as pending and emitted by `pump()` when the interval elapses (the final value is never lost). `publish` takes one short mutex; never call the sink under it.
- Engine wiring: in the FFT release path, at most every 100 ms, for each VFO compute `vfoSignalInfo` on the frame just written and publish owner = VFO name, keys `signalDbfs`, `snrDb` (rounded to 0.1). On `SOURCE_STOPPED` (any reason) publish `null` for both keys of every VFO; on VFO removal `telemetry().clearOwner(name)`.
- CLI: `--telemetry` prints TELEMETRY events (hidden by default to keep output readable).

- [ ] **Step 1: Write failing tests** — `Telemetry.FirstValueEmittedImmediately`; `Telemetry.ThrottledTo10HzPerKey` (fake clock, no flusher: 10 publishes within 50 ms → 1 emission; advance 100 ms, `pump()` → 1 more with the last value); `Telemetry.KeysThrottledIndependently`; `Telemetry.EqualValueNotReemitted`; `Telemetry.SnapshotOmitsNulls`; `Telemetry.ClearOwnerPublishesNulls` (snapshot → `{}`, nulls emitted for each key, `hasOwner` false); `SignalMeter.MatchesUpstreamFormula` (bins 1024, span 1e6, noise −100 dB, a −40 dB carrier at bin of offset +100e3 inside bw 10e3 → strength −40, SNR 60 ±0.01); `SignalMeter.EdgeVfoClampsIndices` (VFO beyond band edge → no out-of-range read, returns false or finite values). `test_abi_events_v2.cpp`: `EngineAbiTelemetry.PublishBecomesEventAndSnapshot` (`zeesdr::telemetry().publish("core","x",1.5)` → TELEMETRY event `{"owner":"core","key":"x","value":1.5}`; `zse_get_telemetry("core")` → `{"x":1.5}`; unknown owner → `ZSE_ERR_NOT_FOUND`).
- [ ] **Step 2: Run** `-R "Telemetry|SignalMeter"` → FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** → PASS.
- [ ] **Step 5: Commit** — `feat(engine): telemetry channel and per-VFO signal/SNR meter`

### Task 9: Radio telemetry (squelch, CTCSS, RDS) and radio fixes

**Files:**
- Create: `engine/sdrpp/decoder_modules/radio/src/squelch_probe.h`
- Modify: `engine/sdrpp/decoder_modules/radio/src/radio_module.h`, `demod.h`, `demodulators/wfm.h`, `demodulators/cw.h`, `docs/upstream-sync.md`
- Modify: `engine/tests/support/iq_wav.h/.cpp`
- Test: `engine/tests/test_radio_golden.cpp`

**Interfaces:**
- Consumes: `telemetry()` (Task 8), `readOnly` descriptors (Task 7).
- Produces:
  ```cpp
  // squelch_probe.h (ZeeSDR file): pass-through dsp::Processor<complex_t, complex_t> added to ifChain right after
  // powerSquelch (always enabled). Calls onBlock(open) per block; open = any sample non-zero (PowerSquelch zeroes
  // closed blocks).
  class SquelchProbe; std::function<void(bool open)> onBlock;
  // demod.h
  virtual nlohmann::json telemetry() { return nlohmann::json::object(); }  // demod-specific readouts
  // wfm.h override: {"rdsPI": "C201", "rdsPS": "<8 chars>", "rdsRT": "<text>"} plus, with Advanced RDS info,
  //                  rdsProgramType, rdsCoverage and (North America) rdsCallsign; each key present only while valid
  //                  and RDS is enabled (uses rds decoder getters piCodeValid/getPICode, PSNameValid/getPSName,
  //                  radioTextValid/getRadioText with the rdsIncremental setting)
  // tests/support/iq_wav.h
  std::vector<std::complex<float>> makeFmMultiTone(uint32_t sr, const std::vector<std::pair<double, double>>& toneHzAmp,
                                                   double deviationHz, double seconds, double carrierOffsetHz);
  ```
  Radio owner (instance name) gains readOnly descriptors (group "Signal", help.short each): `signalDbfs` (Float, dBFS, simple), `snrDb` (Float, dB, simple), `squelchOpen` (Bool, visibleWhen = squelch-capable modes `&& squelchEnabled`), `ctcssDetected` (String; named so because `ctcssTone` is already the required-tone setting; visibleWhen squelch modes `&& squelchEnabled && (squelchMode=='ctcss_mute' || squelchMode=='ctcss_decode')`), `rdsPI`, `rdsPS`, `rdsRT` (String, `mode=='WFM' && rds`), and gated on `rdsAdvanced` (`rds && rdsAdvanced`): `rdsProgramType`, `rdsCoverage`, `rdsCallsign` (the last also needs `rdsRegion=='na'`). `ctcssDetected` and the RDS readouts are Advanced tier. `signalDbfs`/`snrDb` values come from the engine's VFO meter (owner = VFO name = instance name).
  Telemetry tick (probe callback, DSP thread, at most every 100 ms): `squelchOpen` = `squelchMode == off || open` (in `ctcss_mute` mode `open` additionally requires the required tone: detected tone equals it, or any tone when the required tone is "any"); `ctcssDetected` = `ctcssKey` of `ctcss.getCurrentTone()` (`"100.0"`) or `null` when none, only in CTCSS modes (else `null`); merged `selectedDemod->telemetry()` (keys missing from it → `null`). **The tick must never take `radioMtx`** (`disable()` holds it while `ifChain.stop()` joins the DSP thread): demodulator swaps in `createDemod`/`selectDemodByID` happen under a new `telemetryMtx`, and the tick uses `try_lock` on it and skips the tick when busy. `disable()` and the destructor call `telemetry().clearOwner(name)`.
- Deferred radio fixes folded in: `agcAttack`/`agcDecay` help.detail states the per-mode defaults (AM/SSB/DSB 50 ms / 5 ms ... CW 100 ms / 5 ms — copy the actual numbers from each demod's `describe()`), because the merged descriptor carries one default; `rdsAdvanced` help text rewritten for beginners (what the extra RDS info is, that it needs a strong station).

- [ ] **Step 1: Write failing tests** (file source + `Capture` sink as in the existing golden tests; wait for TELEMETRY via `Recorder`): `Radio.TelemetrySignalAndSnr` (WFM tone → `signalDbfs` number, `snrDb > 20`); `Radio.SquelchOpenTracksLevel` (NFM tone: `squelchEnabled true`, level −100 → `squelchOpen true`; level 0 → `false`); `Radio.CtcssToneDetected` (NFM with tones {1000 Hz amp 0.85, 100 Hz amp 0.15}, `squelchMode ctcss_decode` → `ctcssDetected == "100.0"`); `Radio.RdsKeysAbsentWithoutRds` (WFM tone without RDS → snapshot has no `rdsPS`); `Radio.TelemetryDescriptorsLintClean` (schema has `signalDbfs` with `readOnly:true`); `Radio.AgcHelpNamesCwDefault` (`agcAttack` help.detail contains `CW`).
- [ ] **Step 2: Run** `-R "Radio\."` → new tests FAIL.
- [ ] **Step 3: Implement.** Upstream-sync rows for every radio file touched and the new `squelch_probe.h`.
- [ ] **Step 4: Run** → PASS; `git diff --stat engine/sdrpp/core/src/dsp` empty.
- [ ] **Step 5 [HW]:** with the RTL-SDR on a strong FM station, `zeesdr-cli --source RTL-SDR --freq <Hz> --mode WFM --bandwidth 200000 --set Radio.rds=true --telemetry --seconds 30` → `rdsPS` / `rdsPI` lines appear within ~10 s; `signalDbfs`/`snrDb` update about 10×/s.
- [ ] **Step 6: Commit** — `feat(radio): squelch, CTCSS and RDS telemetry; help fixes`

### Task 10: Instance enable/disable

**Files:**
- Modify: `engine/zeesdr/engine.h/.cpp`, `engine/zeesdr/abi/*`, `engine/sdrpp/decoder_modules/radio/src/radio_module.h`, `engine/zeesdr/core_settings.cpp` (recreate glitch), `docs/upstream-sync.md`
- Test: `engine/tests/test_instances.cpp` (new, zeesdr_module_tests), `engine/tests/test_audio_sink.cpp`

**Interfaces:**
- Produces:
  ```cpp
  static int enableInstance(const std::string& name, bool enabled);  // OK (no-op if unchanged), ERR_UNKNOWN_INSTANCE
  ```
  ```c
  ZSE_API zse_status zse_enable_instance(const char* instance, int enabled);  /* ZSE_ERR_NOT_FOUND for unknown instances */
  ```
  `zse_list_modules` entries gain `"instanceInfo": [{"name": "..", "enabled": bool}]` next to the unchanged `"instances"` string array. Create/delete/enable/disable persist `moduleInstances` (existing `saveInstances`) and emit `ZSE_EVT_MODULES_CHANGED`.
- Radio (deferred "volume rejected while disabled"): the `volume` branch of `onSettingChanged` runs before any check that needs an enabled demodulator.
- Same-value recreate glitch (deferred): deleting and recreating a stream must not publish defaults first — `core_settings::addStream` stores the stream's real values into the descriptors' current values before `replaceDescriptors`, so no `SETTING_CHANGED` with the default (`volume 1.0`) appears.

- [ ] **Step 1: Write failing tests** — `Instances.DisableAndEnableRadio` (`zse_enable_instance("Radio", 0)` → `VFO_CHANGED {"name":"Radio","removed":true}`, `MODULES_CHANGED`, `instanceInfo` shows `enabled:false`, `config.json` `moduleInstances.Radio.enabled == false`; enable again → VFO back at its persisted offset); `Instances.VolumeWorksWhileDisabled` (disabled, `zse_set_value("Radio","volume","0.3")` → `ZSE_OK`, `core/stream.Radio.volume == 0.3`); `Instances.DisableClearsTelemetry` (after disable `zse_get_telemetry("Radio")` → `{}`); `Instances.UnknownInstance` (`ZSE_ERR_NOT_FOUND`); `Instances.CreateDeleteEmitModulesChanged`. `test_audio_sink.cpp`: `AudioSink.UnregisterRemovesOwner` (delete the Radio instance → owner `sink.Radio.Audio` gone from `zse_list_owners`) and `AudioSink.RecreateKeepsVolumeWithoutDefaultGlitch` (volume 0.4, delete + recreate Radio → no `SETTING_CHANGED` for `stream.Radio.volume` with value 1.0; final value 0.4).
- [ ] **Step 2: Run** `-R "Instances|AudioSink"` → FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** → PASS.
- [ ] **Step 5: Commit** — `feat(engine): zse_enable_instance, MODULES_CHANGED; radio volume while disabled`

### Task 11: RTL-SDR source on the new hooks

**Files:**
- Modify: `engine/sdrpp/source_modules/rtl_sdr_source/src/main.cpp`, `overload_meter.h`, `docs/upstream-sync.md`
- Test: `engine/tests/test_rtl_sdr.cpp`

**Interfaces:**
- Consumes: `reportSourceLost`, `reportSourceAvailability` (Tasks 3–4), `telemetry()` + readOnly descriptors (Tasks 7–8).
- Produces:
  - `OverloadMeter`: `std::optional<double> takeWindowFraction()` — the fraction of the last completed ~100 ms window, once per window (alongside the unchanged `process()` reports).
  - `worker()`: on unexpected `rtlsdr_read_async` return calls `zeesdr::reportSourceLost(SOURCE_NAME, <existing message>)` instead of emitting `DEVICE_LOST` itself; the module's own running flag is cleared by its stop handler as before.
  - `asyncHandler`: publishes `telemetry().publish("source.RTL-SDR", "overloadFraction", fraction)` per window; readOnly descriptor `overloadFraction` (Float, no unit, range 0..1, group "Signal level", help.short "How much of the signal is clipping in the receiver. Above 0.01 means the gain is too high."). On stop: `clearOwner`.
  - Constructor/refresh: `reportSourceAvailability(SOURCE_NAME, <any identified device>)`.
  - Deferred fixes: edits to `gain`/`gainMode`/`ppm`/`biasT`/... while the saved device is not present ("(not found)" option) are written to that device's config entry and applied when it is opened; re-selecting the `(not found)` option is accepted as a no-op (`ZSE_OK`, nothing reopened).
- Note: the File source publishes no overload telemetry (a recording has no live ADC to protect; clipping in a file cannot be fixed by the user's gain).

- [ ] **Step 1: Write failing tests** — `OverloadMeter.WindowFractionReportedOncePerWindow` (feed 1.5 windows → one fraction; second call → nullopt); `RtlSdrSource.OverloadFractionDescriptorIsReadOnly`; `RtlSdrSource.NotFoundDeviceEditsPersist` (an `onPreInit` hook writes `rtl_sdr_config.json` selecting device key `"00000001"`, absent on CI → set `gainMode "manual"`, `gain 20` → `ZSE_OK`; within 3 s the module's autosave has written `rtl_sdr_config.json` with `devices["00000001"]` holding both); `RtlSdrSource.ReselectNotFoundIsNoop`.
- [ ] **Step 2: Run** `-R "OverloadMeter|RtlSdrSource"` → FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** → PASS (`LiveReceives` still skipped).
- [ ] **Step 5 [HW]:** plug in the dongle; run `zeesdr-cli --source RTL-SDR --freq <FM Hz> --mode WFM --bandwidth 200000 --gain auto --telemetry --seconds 60`, unplug mid-run → `[DEVICE_LOST]` then `[SOURCE_STOPPED] ... "reason":"lost"`, process keeps running; with a fresh config directory and the dongle plugged in, `--dump-schema` start-up selects `RTL-SDR`; set `--gain 49.6` on a strong station → `overloadFraction` lines > 0.
- [ ] **Step 6: Commit** — `feat(rtl_sdr): reportSourceLost, availability, overload telemetry; config fixes`

### Task 12: Install/export for the renderer, dependency cleanup

**Files:**
- Modify: `engine/zeesdr/CMakeLists.txt`, `engine/CMakeLists.txt`, `engine/vcpkg.json` (drop `glfw3`), `engine/vcpkg-ports/rtlsdr-blog/CMakeLists.txt`
- Create: `engine/cmake/ZeeSDREngineConfig.cmake.in`, `engine/tests/install_consumer/CMakeLists.txt`, `engine/tests/install_consumer/main.c`
- Test: CTest `Install.ConsumerBuilds` (added in `engine/tests/CMakeLists.txt`)

**Interfaces:**
- Produces:
  - In-tree: `add_library(zeesdr_abi INTERFACE)` + `add_library(zeesdr::abi ALIAS zeesdr_abi)` — include dir that exposes exactly `zeesdr/abi/zeesdr_engine.h` and `zeesdr/fft/fft_ring.h` (C headers; `fft_ring.h`'s C++ part stays behind `__cplusplus` and must not be needed by C consumers), links `zeesdr_core`'s import library only (no SDR++ include dirs, no C++ dependencies). A future `render/` target in the same tree links `zeesdr::abi`.
  - Install: `install(TARGETS zeesdr_core zeesdr_abi EXPORT ZeeSDREngineTargets RUNTIME DESTINATION bin ARCHIVE DESTINATION lib)`, headers to `include/zeesdr/abi/` and `include/zeesdr/fft/`, `install(EXPORT ZeeSDREngineTargets NAMESPACE zeesdr:: DESTINATION lib/cmake/ZeeSDREngine)`, `ZeeSDREngineConfig.cmake` + version file (version `0.1.0`). Consumers: `find_package(ZeeSDREngine CONFIG REQUIRED)` → `target_link_libraries(x PRIVATE zeesdr::abi)`.
  - `rtlsdr-config.cmake` (deferred): its `find_dependency` calls match the link interface recorded in `rtlsdr-targets.cmake` (if pthreads/libusb are linked PRIVATE to the shared lib, drop `find_dependency(PThreads4W)`; otherwise keep and add `libusb`). Bump the port's `port-version`.
- `Install.ConsumerBuilds` runs `cmake --install <build> --prefix <build>/stage`, then configures and builds `install_consumer` (C11 `main.c` calling `zse_abi_version()` and referencing `zse_fft_ring`) against `<build>/stage` with the same generator, and runs it: prints `2`.

- [ ] **Step 1: Write the consumer project and the CTest entry** (`add_test(NAME Install.ConsumerBuilds COMMAND ${CMAKE_COMMAND} -P ${CMAKE_CURRENT_SOURCE_DIR}/install_consumer/run.cmake ...)`; `run.cmake` performs install/configure/build/run and fails on any non-zero step).
- [ ] **Step 2: Run** `ctest ... -R Install.ConsumerBuilds` → FAIL (no install rules).
- [ ] **Step 3: Implement** the targets, install rules and config template; remove `glfw3` from `engine/vcpkg.json` (baseline-only builds add it via the upstream-baseline instructions — note it there); fix the rtlsdr port config.
- [ ] **Step 4: Run** → PASS; full `ctest` green after a clean configure (`cmake --preset windows-x64-debug -S engine --fresh`).
- [ ] **Step 5: Commit** — `build: zeesdr::abi target and install/export for the renderer; drop glfw3`

### Task 13: Dev-script and CI hygiene

**Files:**
- Modify: `scripts/bootstrap.ps1`, `scripts/devshell.ps1`, `scripts/fetch-pothos.ps1`, `engine/vcpkg-ports/libvolk/portfile.cmake`, `.github/workflows/engine.yml`

- [ ] **Step 1:** `bootstrap.ps1`: `$ErrorActionPreference = 'Stop'`; check `$LASTEXITCODE` after every native call (winget, VS installer, git, bootstrap-vcpkg) and `exit 1` with a message; VS Build Tools path found with `vswhere` (as `devshell.ps1`) instead of the hardcoded `C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools`; vcpkg location overridable by `-VcpkgRoot` (default `C:\dev\vcpkg`).
- [ ] **Step 2:** `devshell.ps1`: CMake directory from `Get-Command cmake` / registry instead of `C:\Program Files\CMake\bin`; fail clearly when ninja is not found; return a non-zero status (throw) on any failure since it is dot-sourced.
- [ ] **Step 3:** `fetch-pothos.ps1`: locate 7-Zip via `Get-Command 7z`, then `HKLM:\SOFTWARE\7-Zip` `Path`, then the default path; clear error naming all three.
- [ ] **Step 4:** libvolk portfile: `PACKAGES mako==1.3.5 MarkupSafe==3.0.2`; bump `port-version`.
- [ ] **Step 5:** `engine.yml`: pin every `uses:` to a full commit SHA with the tag in a trailing comment (`actions/checkout`, `ilammy/msvc-dev-cmd`, `lukka/run-vcpkg`, `actions/cache/restore`, `actions/cache/save`, `actions/upload-artifact`); resolve with `gh api repos/<owner>/<repo>/git/ref/tags/<tag>` (dereference annotated tags).
- [ ] **Step 6: Verify** — in a fresh PowerShell: `powershell -ExecutionPolicy Bypass -File scripts/bootstrap.ps1` exits 0 and prints versions; `. scripts/devshell.ps1; cmake --preset windows-x64-debug -S engine --fresh; cmake --build build/windows-x64-debug; ctest --test-dir build/windows-x64-debug` green; push the branch and `gh run watch` → CI green.
- [ ] **Step 7: Commit** — `chore: robust dev scripts, pinned MarkupSafe and CI action SHAs`

### Task 14: Documentation and roadmap

**Files:**
- Modify: `docs/superpowers/specs/2026-11-15-zeesdr-design.md`, `docs/upstream-sync.md`, `docs/module-porting.md`, `README.md`, `docs/superpowers/plans/ROADMAP.md`

- [ ] **Step 1: Spec** — §5 diagram/text: `zeesdr_engine.dll` → `zeesdr_core.dll` (the C ABI header stays `zeesdr_engine.h`); §5.1 ABI list: add enable instance, telemetry, tune VFO, view; §6.3: telemetry = generic read-only channel (`ZSE_EVT_TELEMETRY`, readOnly descriptors) feeding `meter` views; §7.1: max FFT size 524288 (what the engine offers) instead of 1,048,576; §6.5 security note: decision — `File` settings accept UNC paths when the user picks them; presets/imports still never carry `File` settings.
- [ ] **Step 2: upstream-sync.md** — rows for `utils/flog.cpp`, the second round of `config.cpp`, `file_source` (`setCenterLocked`, `fileExtensions`), `rtl_sdr_source` (Task 11), radio files and `squelch_probe.h` (Task 9) — check each task added its row; add SPDX comment at the top; reword "files inside subtree" to "files under `engine/sdrpp/`" (deferred).
- [ ] **Step 3: module-porting.md** — new sections: "Lost devices" (`reportSourceLost`, never stop from the worker), "Device availability" (`reportSourceAvailability`), "Telemetry" (`telemetry().publish`, readOnly descriptors, throttling, `clearOwner` on stop/disable, never take the module's main mutex on DSP threads), "Centre lock" (`setCenterLocked`), "File settings" (`fileExtensions`).
- [ ] **Step 4: README** — "Building" section: prerequisites, `scripts/bootstrap.ps1`, `. scripts/devshell.ps1`, configure/build/test commands, where `zeesdr-cli.exe` lands, install/export for consumers.
- [ ] **Step 5: ROADMAP** — insert row `1a | Engine ABI gaps | [link to this plan] | reportSourceLost, getters, tuner + VFO offsets, engine visibility, telemetry, LOG, enable/disable, config durability, install/export | After 0`; renumber Waterfall renderer → 1b, Shell + settings UI → 1c (after 1b), Beginner experience → 1d (after 1c), Packaging + v0.1 → 1e (after 1d); "All sources" → after 1e; mark Phase 0 "Done".
- [ ] **Step 6: Verify** — `git grep -n "zeesdr_engine.dll"` returns nothing outside history notes; links in ROADMAP resolve.
- [ ] **Step 7: Commit** — `docs: Phase 1a engine ABI, porting guide, roadmap 1a–1e`

---

## Phase 1a exit criteria
- `ctest` green locally (Debug + Release) and in CI; `check-no-imgui.ps1` clean; `engine/sdrpp/core/src/dsp` unchanged except the two documented `// ZeeSDR:` lost-wakeup fixes.
- `zse_abi_version() == 2`; `Install.ConsumerBuilds` passes.
- **[HW]** batch for the owner: Task 9 Step 5 (RDS, signal telemetry) and Task 11 Step 5 (unplug → lost/stopped, hardware-first default source, overload fraction).
