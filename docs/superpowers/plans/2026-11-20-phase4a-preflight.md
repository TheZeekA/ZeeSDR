# Phase 4a pre-flight review: rulings (accepted 2026-11-20 by the controller)

These rulings OVERRIDE the plan text where the two conflict.

## Branching (B4)
- Lane N continues in the G:\ZeeSDR-wt\phase3a-native worktree on a new branch, `phase4a-native`. It is created from the phase3a-native tip once the list-mode and RDS review fixes have landed, and it keeps the existing build directory.
- Lane S starts 4a in phase3a-shell once its 3b shell tasks are done.
- There is no 3b dependency, and the renderer stays at ABI 2. The two lanes are expected to conflict in engine.cpp (`kDefaultModules`/`kBundledModules`) and package.ps1. Whoever merges second resolves those conflicts.

## Blocking
- **B1, POCSAG rewrite:** the upstream pocsag.cpp is DSP and framing only, with no error correction and alphanumeric messages only. Task 2 rewrites the decode logic:
  - BCH(31,21) syndrome correction of up to 2 bits, plus the even-parity check.
  - Two corrupt codewords in a row end the message.
  - Flush on desync.
  - Message kind comes from the function bits: 0 = Numbers, 3 = Text, any other value = Text unless the payload is only valid BCD. Document this heuristic.
  - Tone-only means an address followed by idle or by another address.
  - Mark each change `// ZeeSDR:`.
- **B2, decoder state at launch:**
  - Every decoder's `enable()` and `disable()` must be idempotent.
  - Decoders always start off at launch: `Engine::init` rewrites `enabled` to false for instances in `kDecoderModules`.
  - Test: `Decoders.EnabledInConfigStartsOffAndDoesNotCrash`.
- **B3, doorbell:**
  - `outSeq` uses the throttled `telemetry().publish` (the final value is never lost), not `publishIfStreaming`.
  - The shell ignores a null `outSeq`. It runs a fetch round on SOURCE_STOPPED, SOURCE_STARTED and MODULES_CHANGED, plus a 2 s backstop poll while a tab exists.
  - On/Off comes from `instanceInfo`; a null `state` while enabled shows the waiting copy.
  - `running` and `ringAgain` are guarded by one lock.
  - Tests: `DoorbellDuringRoundEndNotLost`, `NullOutSeqIgnored`, `Pager.LastMessageFetchedAfterSourceStop`.

## Important
- **I1, following the radio:**
  - Moves use `zse_vfo_set_offset` through a new `IEngineClient.SetVfoOffsetAsync`, never `zse_tune_vfo`.
  - A move is skipped if the passband would leave the band.
  - "Moved by the user" means a VFO_CHANGED that the follower did not send. Engine clamps never turn following off.
  - Moves are throttled to 4 per second, and the last move is always sent.
- **I2, chip labels:** the sticky `instance → label` map lives in RendererHost and is applied when the VFO appears. `IWaterfall.SetVfoLabel` is added. Test: `RendererHost.DecoderLabelSurvivesReAdd`.
- **I3, selection:**
  - `VfoState.selectable` defaults to true; decoder VFOs are created with `selectable=false`.
  - The add and remove fallbacks and the selectedVfo restore all skip non-selectable VFOs. So does the shell's VfoTracker fallback.
  - Clicking a decoder chip never selects it.
- **I4, Meteor and VOR:**
  - Meteor (Tasks 3, 4 and the image half of Task 10) moves to 4b, with the reviewer's requirements: published RS/MCU test vectors or a GPL SatDump port, ambiguity search before Viterbi, a cap on strip jumps, and the colour picture composed in the shell.
  - VOR (Task 5) becomes a Lane N must-have after the pager.
  - `image` stays reserved in protocol 1.
- **I5, self-test fixture:**
  - The `pager-decode` and `decoders-close` self-test steps report "skipped (fixture absent)" and pass when the fixture file is missing. The fixture is not shipped.
  - Pre-accepting the self-test notice never persists PagerNoticeAccepted.
- **I6, encoder pins:**
  - Idle codeword `0x7A89C197` and sync `0x7CD215D8`.
  - FSK follows ITU-R M.584 (binary 1 = −deviation).
  - One hand-computed alphanumeric codeword literal.
  - Pin the polarity of upstream's `-4500`.
- **I7, rebuild and disable:**
  - Settings rebuild synchronously in the handler, under the module lock, and only while enabled.
  - `disable()` order: join the tick and DSP threads → `cancelEngineTasks` → delete the VFO → `clear()` → `setState(off)`.
- **I8, last pictures:** disable, then a final fetch, then `EndNow`, then clear. This applies to 4b images.

## Minor
- **M1:** `BundledModule` gets an `enabledByDefault` field; `defaultConfig` loops over `kBundledModules`.
- **M2:** create `IDialogs` in Shell. Paths: Native/Engine/EngineHost.cs and Interop/ZseApi.cs. Reuse the existing `instanceInfo` parsing (SettingsSync.cs:281); there is no `zse_list_instances`.
- **M3:** `seq` is monotonic per instance and never restarts.
- **M4:** add `DecoderText.Clean` to remove C1 controls, U+2028/2029, U+FEFF and zero-width characters, with max 1024. In the engine's `cleanText`, U+2028/2029 become a space.
- **M5:** the table view-model inserts only the newest MaxRows of a batch.
- **M6:** "memory only" means not zeroised; note this in the handoff. No exception may embed cell text.
- **M7:** the owner confirms the s133 reading; the UI never cites the section.
- **M8:** the tick detects out-of-band from telemetry only, never `isSourceRunning()`.
- **M9:** fix the VOR signal naming: the 30 Hz AM is the variable signal and the 9960 Hz FM subcarrier is the reference. Pin the sign convention to upstream.

## Trimmed scope
- **Lane N, must:**
  - Task 1 with B2, B3 and I3, without image support.
  - Task 2 with B1, I6 and I7. M1 is merged after this task.
- **Lane N, then:** Task 5 (VOR). M2 is merged after this task.
- **Lane S, must:**
  - Task 6 with the B3 client rules, `SetVfoOffsetAsync` and `IDialogs`.
  - Task 7: table, log and meter only.
  - Task 8 with I1 and I2. Presets cover pagers only; `app.decoders` holds `followRadio` only.
  - Task 9 with I5.
- **Lane S, stretch:** Task 10 with the compass only, the `decoders-off-cost` self-test and the VOR preset.
- **Deferred to 4b:** Meteor, the image view, PictureSaver, the pictures folder settings, and the weather-satellite preset change. The preset keeps its current note and adds "NOAA stopped in 2025".
