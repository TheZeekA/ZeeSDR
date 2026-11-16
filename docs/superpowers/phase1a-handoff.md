<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# Phase 1a handoff (engine ABI gaps)

Completed 2026-11-16 on branch `phase1a` (draft PR #1). Plan: [2026-11-16-phase1a-engine-abi.md](plans/2026-11-16-phase1a-engine-abi.md).
Tests: 315/316 Debug, `RtlSdrSource.LiveReceives` skipped without hardware. CI (Release) runs on draft PR #1
(`gh run list --branch phase1a`).

## What shipped
- **C ABI v2** (`engine/zeesdr/abi/zeesdr_engine.h`, `zse_abi_version()` = 2, additive only): selected source,
  running state, centre frequency + lock (`ZSE_EVT_FREQUENCY_CHANGED`), `zse_tune_vfo` (normal/centre tuning modes,
  snap, fixed-centre file source), view window (`zse_set_view`/`zse_get_view`, `ZSE_EVT_VIEW_CHANGED`), telemetry
  (`zse_get_telemetry`, `ZSE_EVT_TELEMETRY`: VFO `signalDbfs`/`snrDb`, radio `squelchOpen`/CTCSS/RDS readouts, RTL-SDR
  `overloadFraction`), engine-evaluated `visibleWhen` (`"visible"` in schemas, `ZSE_EVT_VISIBILITY_CHANGED`), `readOnly`
  readouts, `fileExtensions`, instance enable/disable (`zse_enable_instance`, `ZSE_EVT_MODULES_CHANGED`), warnings and
  errors as `ZSE_EVT_LOG` (throttled). The header now documents every JSON shape, string ownership for P/Invoke and
  which calls block.
- **Device loss**: `reportSourceLost` stops the source off-thread, emits `DEVICE_LOST` then `SOURCE_STOPPED
  {"reason":"lost"}`; stale reports after a restart are ignored; a loss during start is held back.
- **VFO offsets**: saved in `vfoOffsets`, restored and re-clamped on sample-rate changes with one clamp rule
  (`tuning::clampOffsetIntoBand`, also used by `zse_vfo_set_offset` since the final fix wave).
- **Config durability**: atomic, flushed saves with back-off retry; repair of wrong-typed values and colours;
  hardware-first default source; refused config instances reported. Final fix wave: a config nested deeper than 64
  levels is treated as corrupt (it crashed the engine on every start), corrupt files are kept as
  `<name>.corrupt-<YYYYMMDD-HHMMSS>` (newest 3), config `"modules"` entries must be bare file names in the modules
  directory, frequencies above 1e12 Hz are rejected, and a recording path from the config that is not a local drive path (UNC, device namespaces, relative) is opened only
  by the first Start (retried on each Start while it fails).
- **RTL-SDR**: device-lost reporting, availability for the start-up pick, overload telemetry, start/stop race fixes,
  gain kept while the dongle is absent, single-dongle fallback.
- **Upstream lost-wakeup fixes** in `dsp/buffer/ring_buffer.h` and `dsp/buffer/frame_buffer.h` (the only edits under
  `core/src/dsp`), which had hung the engine on FFT size/rate changes while streaming.
- **Install/export**: `cmake --install <build> --component engine` stages `zeesdr_core.dll`, its import library, its
  runtime DLLs, the two ABI headers and `ZeeSDREngineConfig.cmake` (`zeesdr::abi`). In-tree consumers link
  `zeesdr::abi`; `$<TARGET_RUNTIME_DLLS:consumer>` lists `zeesdr_core.dll` and its vcpkg DLLs.
- Per-test CTest timeouts (120 s), no crash dialogs in tests, `bootstrap.ps1`/`devshell.ps1` hardening, CI checkout
  without persisted credentials.

## Owner checklist [HW] (needs you and the RTL-SDR)
From the worktree after `. scripts/devshell.ps1`. `<FM Hz>` is a strong local FM station, e.g. `98500000`.
1. Task 9 Step 5 (RDS and signal telemetry):
   `build\windows-x64-debug\bin\zeesdr-cli.exe --source RTL-SDR --freq <FM Hz> --mode WFM --bandwidth 200000 --set Radio.rds=true --set Radio.rdsAdvanced=true --telemetry --seconds 30`
   -> `rdsPS`/`rdsPI` (and `rdsRT` if sent) within ~10 s; with `rdsAdvanced`, `rdsProgramType`/`rdsCoverage`
   (`rdsCallsign` in region `na`); `signalDbfs`/`snrDb` about 10 times a second; `squelchOpen true`.
2. Task 11 Step 5:
   - Unplug: `build\windows-x64-debug\bin\zeesdr-cli.exe --source RTL-SDR --freq <FM Hz> --mode WFM --bandwidth 200000 --gain auto --telemetry --seconds 60`;
     unplug mid-run -> `[DEVICE_LOST]` with `"message"` and `"code"`, then `[SOURCE_STOPPED] ... "reason":"lost"`; the
     process keeps running to the end. Ctrl+C (or the normal end) without unplugging prints no DEVICE_LOST.
   - Start-up pick: `build\windows-x64-debug\bin\zeesdr-cli.exe --config <new empty dir> --dump-schema` with the dongle
     plugged in -> selected source `RTL-SDR`, not `File`.
   - Overload: `build\windows-x64-debug\bin\zeesdr-cli.exe --source RTL-SDR --freq <strong FM Hz> --mode WFM --bandwidth 200000 --gain 49.6 --telemetry --seconds 20`
     -> `overloadFraction` lines > 0 (about 0 with `--gain auto`); a `null` at stop.
   - Optional: `$env:ZEESDR_HW_RTLSDR=1; ctest --test-dir build/windows-x64-debug -R RtlSdrSource.LiveReceives --output-on-failure` -> PASS.
   - Optional (edits while unplugged): with the dongle unplugged run
     `--set source.RTL-SDR.gainMode="manual" --set source.RTL-SDR.gain=20`, plug it in and start -> manual mode at 19.7 dB.
3. The Phase 0 checklist ([phase0-handoff.md](phase0-handoff.md), "Owner checklist") is still open (tag
   `v0.0.1-engine`).

## Notes for later phases
- **1b (renderer)**: the engine has ONE event callback; the shell owns it and forwards view/FFT events
  (`FFT_RING_CHANGED`, `VIEW_CHANGED`, `FREQUENCY_CHANGED`, `VFO_CHANGED`, `SAMPLE_RATE_CHANGED`) to the renderer.
  VFO `offsetHz` is the offset of the REFERENCE POINT (`reference` 0 = lower, 1 = centre, 2 = upper); draw the passband
  from it as the header describes. Link `zeesdr::abi` and copy `$<TARGET_RUNTIME_DLLS:render>` next to the exe
  (its link line also carries zeesdr_core's unused vcpkg import libraries, harmless).
- **1c (shell)**: do not expose enable/disable on source/sink instances until it is tested (only radio instances
  are); map owner names (source events use the bare source name, settings/telemetry `source.<name>`); P/Invoke
  `zse_last_error` as `nint` + `Marshal.PtrToStringUTF8`; never call `zse_*` on the UI thread (start/stop/select can
  block for seconds); copy callback strings before posting them.
- **1e (packaging)**: install with `cmake --install <build> --component engine` (a plain install also installs
  upstream plugins under `lib/sdrpp/plugins`); exclude the PDB from the installer; ship the MSVC runtime
  (vcruntime140*/msvcp140*, not installed by the engine component).

## Rulings made on your behalf (cost if wrong)
From the build ledger (local, not committed):
- Ruling (planner decisions, accepted): VISIBILITY_CHANGED event (flip-only) vs SCHEMA_CHANGED — avoids panel rebuild; "locked" in FREQUENCY_CHANGED + VfoRegistry::setCenterLocked; visible reflects only visibleWhen (tier filtering in shell); parse-failure -> visible; zse_set_view/zse_get_view + VIEW_CHANGED; tuner offsets as reference-point offsets; restored offsets clamped; zse_tune_vfo always snaps; signal dBFS/SNR computed by engine from FFT; squelchOpen via pass-through probe block; radio telemetry tick never takes radioMtx; read-only values not stored in registry (value null; zse_get_telemetry); File publishes no overload; uiTier config key, tuning.mode <-> centerTuning; ABI shapes per plan; API mutex -> Engine::apiMutex(); reportSourceAvailability hook; File settings accept UNC when user-picked.
- Ruling: accept preflight P1–P12, P14–P17 as written in the pre-flight scan — they fix ordering/lifetime/ABI-additivity issues the plan missed — cost if wrong: small rework.
- Ruling: reject P13 — user authorized autonomous pushes of phase branches; Task 13 may push phase1a and watch CI (never main, never force).
- Ruling (Task 3): persist hardware-first pick only when saved source empty; unregistered -> session-only override.
- Accepted deviation (Task 2): flog sink before console block (GUI host has no console).
- Ruling: CMAKE_CXX_SCAN_FOR_MODULES OFF + tests link support/no_crash_dialogs.cpp + gtest DISCOVERY_MODE PRE_TEST — the owner reported ninja.exe Abort/Retry popups (ninja assert build.cc:423 on stale dyndep after a failed compile; test aborts would also pop CRT dialogs) — cost if wrong: test listing moves to ctest time, no module support (none used).
- Ruling: reset view only when effective SR changes — device refresh/re-select at same rate must not drop user zoom — cost: diverges from upstream core.cpp:49-52.
- Ruling: re-clamp-induced offset moves are not persisted — saved position survives a temporary rate drop (upstream saved only on user moves) — cost: stored offset may differ from live until user tunes.
- Accepted (Task 6 fix round 1): restore clamp also not persisted.
- Ruling: on rate change, restored VFOs go to clamp(stored) — VFO returns to saved spot on rate rise without restart — cost: module-made moves of restored VFOs get overridden by stored value on rate change.
- Ruling: leaf mutex around visible() re-read + emit in ABI subscriber (and SETTING_CHANGED if same) — header promises last event is final — cost: one more leaf lock.
- Ruling: engine clears every VFO owner's telemetry on every stop + exported publishIfStreaming gate on meterMtx/meterActive for module publishes — no stale readouts after Stop — cost: one more exported symbol, late block in a new run may pass gate.
- Ruling: P6(b) openOwner not required — superseded by publishIfStreaming gate + VFO-removal clear + clear-after-join — add only if a concrete republish path is found.
- Ruling: fix RTL minors now (owner's only hardware path) — start-then-quick-stop hang (cancel before RUNNING; upstream), gain drift with default table, auto-pick single new dongle on Start, round overloadFraction 0.001, restore device:0/placeholder coverage — cost: extra round, small upstream divergence.
- Ruling: upstream deadlock (RingBuffer::stopWriter/stopReader set flag+notify without holding mutex -> lost wakeup; Reshaper::doStop join hangs on fft.size/rate change while streaming) fixed in place in engine/sdrpp/core/src/dsp/buffer/ring_buffer.h with // ZeeSDR: comments + upstream-sync row, as a documented exception to byte-identical dsp — smallest divergence and upstreamable; copy-of-Reshaper (b) diverges more — cost if wrong: one upstream-sync conflict on that file. (frame_buffer.h got the same fix in round 2.)
- Ruling: Task 12 concerns 2-4 (Release unverified locally -> CI covers; COMPONENT engine install scope; PThreads4W kept since targets file records it) accepted pending review.
- Ruling: no UAC/installs during bootstrap verify — verify in already-installed state.
- Ruling: exit criterion 'dsp unchanged' amended to allow the two documented lost-wakeup fixes.
- Ruling: fix wave scope in final-fix-wave.md — all Important + security minors (B-M2 module path, B-M3 UNC at startup) + clamp consistency + header P/Invoke contract + handoff; remaining minors 'can wait' recorded in handoff — cost if wrong: deferred minors resurface in 1b/1c.
- Ruling-by-fixer (final fix wave): a stored recording path that is not a local drive path (allowlist) opens on the first **Start**, not on select — the engine selects the saved source automatically at start-up, so opening on select would still connect at start-up — cost if wrong: the File source shows the default rate/centre until Start (a 1b/1c UI may want to say "opens on Start").
- Ruling-by-fixer (final fix wave): "modules" entries containing ".." anywhere (also `a..dll`) are refused, as the item asked — cost: a module file literally named with ".." cannot be listed.
- Ruling: the final re-review found `\??\UNC\...` bypassing the network-path check, so the start-up open now uses an allowlist (local drive paths only), plus corrupt-config backup edge cases, fixed after the single fix wave as a small security residual — cost if wrong: one extra commit (72131705).

Pre-flight rulings P1–P17 (from the pre-flight conflict scan; P13 rejected above, the rest accepted — cost if wrong: small rework each):
- P1 shared ABI test fixtures moved into `engine/tests/abi_test_util.h`, one global environment per executable — cost: none beyond a header.
- P2 shutdown deadlock: dedicated `std::atomic<bool> stopTasks`, task thread joined before `engineMtx` — cost: one more flag.
- P3 default-source pick written into `conf["source"]` under `ConfigLock`; hardware-first when empty or unregistered (refined by the Task 3 ruling) — cost: config churn on first start.
- P4 WFM off-carrier test: carrier at +200 kHz (snap multiple) — cost: weaker off-snap coverage.
- P5 VFO offset persistence: `restored` filled for every VFO; ONE `clampOffsetIntoBand` on the centre-referenced offset — cost: none.
- P6 telemetry lifecycle: flusher started/stopped by `Engine::init/shutdown`; (b) superseded by a later ruling — cost: none.
- P7 signal meter edge: indices clamped to `bins-1`, false when no side bins — cost: none.
- P8 install/export: `zeesdr_core` not exported; `install(FILES)` + config template with IMPORTED `zeesdr::core`/INTERFACE `zeesdr::abi`; `ZSE_FFT_RING_NO_CXX` — cost: hand-written package config.
- P9 every task adds its files to the right CMake list — cost: none.
- P10 one `emitSourceStopped(name, reason)` for all SOURCE_STOPPED sites — cost: none.
- P11 `reportSourceLost(source, message, extra = {})` keeps RTL's `code` key — cost: none.
- P12 Task 14 grep restricted to exclude plans and phase0-handoff — cost: none.
- P13 rejected (see above).
- P14 duplicate SOURCE_STOPPED row edit dropped from Task 4 — cost: none.
- P15 global constraint exception for `zse_abi_version` — cost: none.
- P16 assert-nothing/weak tests strengthened (runtime pinned-number checks, exact edge-VFO asserts) — cost: none.
- P17 wrong claims in the plan corrected (VFO creation offset, which lock shutdown holds, the RefusedInstance path) — cost: none.

## Deferred minors ("can wait", from the ledger, by task)
- **Task 1**: `REQUIRE_ENGINE` double meaning (rename `REQUIRE_ABI_ENGINE` / `#ifndef`); CLI `kEventCount` must be bumped for every new event; `PrintsNewEventNames` uses a clumsy find. (The "an ZSE_ERR" typo and wrap width were fixed in the final wave.)
- **Task 2**: suppressed count lost if the sink throws / no later warning; `LogFromInsideEmitPath` 60 s wait, no LOG assert, leaves throttle state; sink stays installed on a Failed init; `flog.cpp` does not include `log_sink.h`.
- **Task 3**: `GetLastError` stale after `n == 0`; share mode 0; timing-based retry test; save-attempt test seam in production code; 15 s test; a changed failure cause is not logged.
- **Task 4**: `sourceStarting`/`startInProgress` not reset if the start handler throws (scope guard); `handleSourceLost`/`stopSource` check-then-act (exchange the running flag, emit once); `engine.h` notes (current-run threads only; non-object `extra` ignored); 500 ms negative waits -> drain-task sentinel.
- **Task 6**: restore clamps with creation-time bandwidth/reference (radio creates Center 200k); `vfoOffsets` keys never pruned (as upstream); a user tune to the already-held clamped offset is not persisted (`persistVfoOffset` early return; consider an explicit persist from `Engine::tuneVfo`); `onSampleRateChanged` has no try/catch around `applyVfoOffset` (pre-existing).
- **Task 7**: `EngineAbi.FftSettingsAreCoreSettings`/`VfoListControlAndEvents` fail under `--gtest_repeat` (pre-existing); `ConcurrentFlipsEndConsistent` weak; a throwing `onValueChanged` observer skips its own flips (unreachable, `noThrow`); `ui.tier` comment narrower than the real failure set; lifecycle test formatting.
- **Task 8**: `zse_init` failure leaves the telemetry flusher running (as the EventBus dispatcher); upper-edge equality case untested; `WaitDeliveredWaitsForOtherDeliverer` terminates on ASSERT failure (joinable thread).
- **Task 9**: RDS G0 charset -> UTF-8 mapping (later phase); synthetic RDS decoder unit test (hand-built groups); AGC defaults text hardcoded; `rdsCoverage` help lists only 4 values and is noise in the NA region (gate on `rdsRegion=='eu'` or reword); `rdsCallsign` may show "Not Assigned"; `StopClearsRadioTelemetry` weakly tests the gate; plan text near line 380 stale (squelchOpen formula, new RDS readouts).
- **Task 10**: `waitDelivered()` before `instancesChanged()` in `enableInstance`; `test_instances` isolation (`vfoOffsets.Radio`, File source state); `Radio.SettingsLoadedFromConfigAtStartup` order dependence (fails under shuffle+repeat); `zse_enable_instance` on source/sink modules untested (disabling the selected source while streaming).
- **Task 11**: redundant publish after a failed switch revert; refresh may flip the selection after a failed switch; `CancelKeepsGoingAfterSlowLog` hangs rather than fails on regression; `AbsentDeviceKeepsStoredGain` order-dependent.
- **Task 12**: package config lacks `IMPORTED_CONFIGURATIONS` + file-exists check (M2); plain `cmake --install` installs upstream plugins -> 1e uses `--component engine` (M3); dead null check in `install_consumer/main.c` (M4); `//` comments in `fft_ring.h` (M5); an `upstream-sync.md` phrase split across lines. (M1 runtime DLLs fixed in the final wave.)
- **Task 13**: `Refresh-Path` drops the process PATH; vswhere `modify` lacks `-requires`; `devshell.ps1` leaks variables; `-notlike` wildcard. (Exit-code capture and `-ErrorAction Stop` fixed in the final wave.)
- **Final review ("can wait")**: pip hash pinning in the libvolk vcpkg port (mako/MarkupSafe); A-m4 source events use the bare source name while settings/telemetry use `source.<name>` (map in 1c); A-m8 single event callback, the shell forwards renderer events (1b); B-M6 `zeesdr_core.pdb` is installed with the engine component and carries build paths, so exclude it in 1e packaging.
