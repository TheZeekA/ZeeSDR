# Phase 3a pre-flight review: rulings (all accepted 2026-11-20 by the controller)

These rulings OVERRIDE the plan text where they conflict.

## Blocking
- **B1, threading (Tasks 3, 9, 10, 15):**
  - Task 3 exports `ZEESDR_API void postEngineTask(const std::string& owner, std::function<void()> fn)` and `cancelEngineTasks(owner)`. These wrap the existing TaskThread (engine.cpp ~278-350), which runs tasks with apiMutex held.
  - Module worker and DSP threads never take the API mutex; they set atomics and post tasks.
  - `unregisterOwner` cancels that owner's pending tasks.
  - Every retune, per-channel mode or bandwidth change, auto-stop and rate-change part rollover runs as a posted task. Workers wait on a condition variable with a stop flag.
  - Tests:
    - `AbiV3.PostedTaskDroppedAfterOwnerUnregistered`
    - `Scanner.StopWhileRetunePendingNoDeadlock` (`--repeat until-fail:20`)
    - `Recorder.AutoStopRacesUserStop` (`--repeat until-fail:20`)
- **B2, scanner hits (Tasks 10, 13):**
  - Telemetry `hitSeq` (int) is only a doorbell.
  - Method `hits {"sinceSeq":n}` returns `{"hits":[{seq,hz,dbfs,index,whenMs}],"lastSeq"}` from a ring of 256.
  - `state` and `notice` stay telemetry. The shell polls `hits` on every doorbell.
- **B3, renderer payload (Tasks 4, 5):**
  - The shell sends the matched bookmark first.
  - It resends only when the matched bookmark or the store changes, throttled to at most 4 per second.
  - In bulk JSON, `hint` is clipped to 160 bytes, and the payload stays at or under 900 KB, dropping hints first. No `hint` is sent until M3.
  - Task 5: an out-of-range `priority` is clamped, not a parse error.
  - Test: `MainViewModel.WaterfallBookmarksUnderRendererLimit` (16 384 bookmarks with 500-character notes → payload ≤ 900 KB, matched bookmark at index 0).

## Important
- **I1, WAV header (Task 9):**
  - The RIFF and data sizes are rewritten every 2 s under the writer mutex.
  - Shell `WavHeader.Read` treats a size of 0 or past end of file as "to end of file".
  - Test: `Recorder.HeaderPatchedWhileRecording`.
- **I2, recorder files (Task 9):**
  - Open files with `std::filesystem::path` from UTF-8, create-new only; on a clash append ` (2)`, ` (3)`.
  - Reserved Windows names get a `_` prefix; trailing dots and spaces are trimmed.
  - Tests: `RecorderLogic.ReservedNames`, `Recorder.NonAsciiFolder`, `Recorder.SameSecondDoesNotOverwrite`.
- **I3, recorder folder (Tasks 3, 9):**
  - The folder is created only at Start, never in the constructor.
  - In 3a, `folder` values must be local drive paths (`^[A-Za-z]:\`, no UNC or `\?\`), checked in both engine and shell with new validation code.
- **I4, baseband sample types (Task 9):**
  - Baseband offers only `int16` and `float32`.
  - "Play in ZeeSDR" sets the File source's float32 setting from the header.
- **I5, scanner timing (Task 10):**
  - Measure from FFT frames via `meter::vfoSignalInfo`.
  - Accept a frame only if its `center_hz` matches the expected centre and its `timestamp_ns` ≥ retune time + `dwellMs`.
  - Tune without snapping, and compare against the offset read back after the tune task.
  - Re-attach when the ring's generation changes.
  - Test: `ScanLogic.FrameGateRejectsStaleCentreAndEarlyFrames`.
- **I6, files to update for new modules (Tasks 9, 10):**
  - `test_engine_init.cpp` (the module list)
  - `defaultConfig` and `kDefaultModules` in engine.cpp
  - `package.ps1`'s required-file list
  - Regenerate `schema-v3.json` after M2 as well.
- **I7, lane setup:**
  - Lane S uses `ZEESDR_NATIVE_BIN=G:\ZeeSDR-wt\phase1d\build\all-x64-debug\bin` (ABI 2) until M1. From M1 on, it uses Lane N's build bin (`G:\ZeeSDR-wt\phase3a-native\build\all-x64-debug\bin`) after Lane N has built the merged commit.
  - CI is unavailable: record local totals instead.
- **I8, FM preset (Task 13):**
  - `fm-broadcast.json` gets `"stepHz": {"default": 100000, "regions": {"US": 200000, "CA": 200000}}`.
  - Tests assert the 87.5–108 MHz range.
  - The finder merges duplicates within 75 kHz.

## Minor
- **Task 1:** the version > 2 backup is new code. In the handoff, note that 1c/1d builds drop colour and notes when they save a v2 file.
- **Task 2:** on import, strip one leading `'` before `= + - @`, tab or CR.
- **Task 6:**
  - The band-hint normalisation must cover `LTE.FDD.*` (→ `lte`) and `aircraft`.
  - 243 MHz is within the RTL-SDR's range.
  - Lists below 24 MHz must say that they need direct sampling or an upconverter.
- **Task 3:** state in the header that `zse_call`'s BUFFER_TOO_SMALL is an explicit exception to the general buffer protocol. `EngineHost` must not use its generic retry helper for `zse_call`.
- **Task 9:**
  - Strip `[0-9]+Hz` from `$n`.
  - Add `Recorder.WriteFailureStopsWithSentence`.
- **Lanes:** Lane S stays out of the constants block in `ShellComposition.cs`.

## Trimmed scope for this session (the owner is away about 6 h; [HW] steps are batched for their return)
- **Lane S, must:**
  - Tasks 1, 2, 4, 7, 8 (the station list complete).
  - Task 6 trimmed: NZ band plan, band hints, and starter lists for marine VHF, UHF CB NZ/AU and aviation emergency; others only if cheap.
- **Lane N, must:**
  - Task 3 with B1, plus `zse_select_vfo`.
  - Task 5 trimmed to priority, colour and the payload limit.
- **Stretch, in order:**
  1. Task 10 range mode only (I5, `hits`), then in Lane S a Task 11-lite (`CallAsync`), the finder half of Task 13 and the dialog half of Task 14.
  2. Task 9 with I1–I4, then Tasks 11 and 12.
- **Deferred to 3b:** Tasks 15–17 (receivers), scanner list mode and the general scanner UI, the chip hover card and `ZSR_REQ_SELECT_VFO`.
