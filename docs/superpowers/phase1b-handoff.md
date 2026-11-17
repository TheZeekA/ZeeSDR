<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# Phase 1b handoff (D3D11 waterfall renderer)

Completed 2026-11-17 on branch `phase1b` (draft PR #2). Plan: [2026-11-16-phase1b-renderer.md](plans/2026-11-16-phase1b-renderer.md).
Tests after the final fix wave (superbuild, this machine, WARP): Debug 618 passed + 3 expected skips of 621; Release 619 passed + 2 expected skips of 621; standalone render (Release, WARP, `-LE bench`) 296 passed + 1 expected skip of 297. `Render.NoForbiddenImports` passes and `check-no-imgui` is clean.
CI runs on draft PR #2 (`gh run list --branch phase1b`).

## What shipped
- **`zeesdr_render.dll`** (`render/`, C ABI `zeesdr_render.h`, prefix `zsr_`, ABI v1). Three layers: `src/core/` is pure
  C++ with no D3D (view maths, motion, layout, VFO geometry, ticks and formatting, auto-levels, palettes, JSON input, the
  FFT ring reader, the interaction state machine); `src/gpu/` is the D3D11/D2D/WIC code (device, targets, history,
  passes, text, snapshot, timing); `src/abi/` holds the exports. It imports neither `zeesdr_core.dll` nor
  `d3dcompiler_47.dll` (`Render.NoForbiddenImports`), and the header compiles as C11.
- **Targets**: HWND, `ISwapChainPanelNative` (or any `IUnknown*` of the panel, QI'd), and offscreen (frames produced by the
  `zsr_render_frame` caller). Own render thread for HWND and panel targets, waitable-object frame pacing, idle when
  nothing changed, `max_fps` cap, device-loss request plus `zsr_recover`.
- **Waterfall**: raw dB history in an R16_FLOAT ring texture (colouring in the pixel shader, so palette, min, max and
  contrast recolour the whole history at once), a horizontal reduction pyramid with peak/average reduction, sub-row
  scrolling at display refresh, per-row centre and span so retunes stay at true frequencies.
- **Spectrum**: anti-aliased line, gradient fill, peak hold, averaging, phosphor persistence (R32_FLOAT density),
  grid, light and dark themes. Auto-levels (p50 - 3 dB / p99.5, smoothed; final review ruling). Seven palettes (Aurora, Ember, Ocean, Viridis,
  Turbo, Grayscale, Cividis), JSON palette import.
- **Overlays and text**: VFO passbands (body and edge handles, locked VFOs), band strip with a clickable "Tune here"
  card, bookmark chips, crosshair readout (frequency, dB, "x s ago"), time ticks, vignette, bloom. Text is
  DirectWrite through Direct2D 1.1 on the same device.
- **Interaction** (computed in the renderer, reported as requests through one callback): wheel zoom around the cursor,
  drag pan with inertia, double-click to tune, VFO move and edge-drag bandwidth, keys, precision-touchpad pinch and
  scroll (`zsr_manipulation`), cursor shape requests.
- **Snapshot** (`zsr_snapshot_png`): PNG with margins, header, frequency axis and time labels, Unicode paths, atomic write.
- **Stats and timing**: GPU timestamp queries per pass, `zsr_get_stats`, `ZSR_BENCH` benchmark (4K p95 0.590 ms on the
  RTX 5070 Ti against the 2.0 ms budget; WARP report-only).
- **`zeesdr-waterfall-demo`** (`tools/zeesdr-waterfall-demo/`): Win32 host wiring engine events to the renderer and
  renderer requests to `zse_*`, with sample band plan and bookmarks, `--synth` source, `--offscreen`, `--stats`,
  `--self-test` (`Demo.SelfTest`: engine File source, ring, renderer, double-click, `zse_tune_vfo`, `VFO_CHANGED`).
- **Build and CI**: repo-root superbuild (`CMakeLists.txt`, `CMakePresets.json`, `all-x64-debug`/`all-x64-release`) plus
  a standalone `render/` configure against the installed engine package; `.github/workflows/engine.yml` builds and tests
  both; fxc compiles HLSL into embedded headers; `scripts/update-render-goldens.ps1`.
- The engine is unchanged apart from `engine/vcpkg.json` (`nlohmann-json`); `zse_abi_version()` is still 2.

## Expected skips (R31)
In the verification of Task 16 the only skips are:
- `RtlSdrSource.LiveReceives` (needs the dongle and `ZEESDR_HW_RTLSDR=1`).
- Debug only: `AutoLevels.StridedSamplingOver16384`.
- The debug-layer leg of `History.BinCountChangeResetsHistory` (no `d3d11_3SDKLayers.dll`; logs `[debug layer unavailable]`).
- On CI only, and only if DWM composition is off there: `Target.HwndPresents`, `Device.IdleLoopWakesWithin50ms`,
  `Snapshot.FromHwndTargetWorks`.

Any other skip is a failure to investigate.

## Known limitations
- **Above 16384 bins (R29)**: level 0 of the history is reduced at ingest with the mode active at the time. After a
  peak/average change, levels 1 and up are rebuilt, but level 0 stays as ingested, so the new mode is exact only for rows
  ingested afterwards. At 16384 bins or fewer a change is exact for the whole history (`Levels.ReductionChangeRebuildsPyramid`).
- **Aurora now has the §10 six colours (R35 superseded by the final review)**: Deep `#141B33` was added at 0.2
  (`#0B1020`, `#141B33`, `#22D3EE`, `#8B5CF6`, `#F472B6`, `#FFF7ED`), so the auto-levels noise floor stays between Night
  and Deep. Spec §7.2 still describes the 5-stop ramp of R35 and should be brought in line.
- Auto-levels do not recompute on zoom until the next frame (parked from Task 8).
- Waterfall detail is lost when zoomed in more than 32x on FFTs above 16384 bins (P4).
- Bloom is tuned by numbers, not by eye yet (gain 1.0, knee 0.55-0.80): see the [HW] list.

## Notes for 1c
- **WinUI hosting**: pass the `SwapChainPanel`'s native object as `target`. The renderer QIs for `ISwapChainPanelNative`
  (WinUI 3 IID `63aad0b8-7c24-40ff-85a8-640d944cc325`), so passing the panel's `IUnknown*` is enough.
- **Sizing**: pass physical pixels. Wire `CompositionScaleChanged` and size changes to `zsr_resize(width_px, height_px, dpi_scale)`.
- **Threading**: call `zsr_create`, `zsr_destroy` and `zsr_recover` on the UI thread (`SetSwapChain` needs it).
  `zsr_recover` runs on the thread that created the renderer, after `ZSR_REQ_DEVICE_LOST`; from another thread it returns
  `ZSR_ERR_STATE`, and `zsr_destroy` from another thread only logs and returns (nothing is freed).
- **Getting the panel pointer**: `((IWinRTObject)panel).NativeObject.ThisPtr` (CsWinRT), or
  `MarshalInterface<SwapChainPanel>.FromManaged(panel)`; pass it as `target` (the renderer QIs it and AddRefs what it keeps).
- **Blocking calls**: call `zsr_snapshot_png` off the UI thread (it blocks up to 5 s waiting for the render thread);
  `zsr_resize` waits up to 100 ms for the first present at the new size (fine on the UI thread).
- **Callback**: every callback runs on the render thread with no state lock held (P12). Declare it
  `[UnmanagedCallersOnly(CallConvs = new[] { typeof(CallConvCdecl) })]`; it must never throw (an exception cannot cross
  the native frame) and must never wait synchronously on the UI thread (post with `DispatcherQueue.TryEnqueue` and return).
  Copy strings before posting and never call `zsr_destroy`, `zsr_resize`, `zsr_recover`, `zsr_render_frame` or
  `zsr_snapshot_png` from inside it (`ZSR_ERR_STATE`).
- **Disposal**: dispose the renderer explicitly on the UI thread (page `Unloaded` / window `Closed`), after the request
  worker has stopped. No finalizer: a finalizer runs on the GC thread, where `zsr_destroy` is refused.
- **P/Invoke**: LibraryImport `zsr_last_error` returning `nint` and read it with `Marshal.PtrToStringUTF8`, as for `zse_last_error`.
- **Request worker**: post requests to a worker thread like the demo's (`tools/zeesdr-waterfall-demo/engine_bridge.cpp`).
  Never call `zse_*` on the UI thread (start/stop/select can block for seconds), and never from the render callback.
- **Touch and precision input**: `ManipulationDelta` goes to `zsr_manipulation`.
- **Cursor**: the cursor request sets `ProtectedCursor`, which is protected: it needs a `SwapChainPanel` subclass that
  sets it (`InputSystemCursor.Create(...)`). `ZSR_CURSOR_GRAB` maps to `InputSystemCursorShape.SizeAll` (as the demo's
  `IDC_SIZEALL`).
- **Struct mirrors**: the C# `[StructLayout(LayoutKind.Sequential)]` mirrors must match these x64 sizes and offsets
  (pinned in `render/tests/abi_c_compile.c` and `test_abi_layout.cpp`; assert them with `Marshal.SizeOf` /
  `Marshal.OffsetOf` in a test):

  | struct | size | fields (offset) |
  |---|---|---|
  | `zsr_request` | 152 | struct_size 0, kind 4, a 8, b 16, vfo[128] 24 |
  | `zsr_create_desc` | 56 | struct_size 0, target_kind 4, target 8, width_px 16, height_px 20, dpi_scale 24, adapter 28, flags 32, callback 40, user 48 |
  | `zsr_display_settings` | 52 | struct_size 0, palette 4, auto_levels 8, min_db 12, max_db 16, contrast 20, reduction 24, split 28, features 32, spectrum_averaging 36, peak_hold_decay_db_s 40, max_fps 44, theme 48 |
  | `zsr_pointer_event` | 48 | struct_size 0, kind 4, device 8, pointer_id 12, x 16, y 20, button 24, modifiers 28, wheel_delta 32, time_us 40 |
  | `zsr_cursor_readout` | 24 | struct_size 0, region 4, hz 8, db 16, seconds_ago 20 |
  | `zsr_stats` | 88 | struct_size 0, adapter_is_warp 4, frames_rendered 8, fft_frames_ingested 16, fft_frames_dropped 24, gpu_ms_last 32, gpu_ms_p50 36, gpu_ms_p95 40, gpu_ms_p99 44, frame_interval_ms_p50 48, frame_interval_ms_p99 52, render_thread_cpu_pct 56, refresh_hz 60, present_count_delta 64, present_refresh_count_delta 72, history_width 80, history_rows 84 |
- **Events to forward** (the engine has one callback, the shell owns it): `FFT_RING_CHANGED` (attach the ring),
  `VIEW_CHANGED`, `FREQUENCY_CHANGED`, `VFO_CHANGED`, `SAMPLE_RATE_CHANGED`. Set the display centre and band span with
  `zsr_set_center_frequency` and `zsr_set_sample_rate` (P7a, R10).
- **Battery**: the renderer has no power policy. Clear `ZSR_FEAT_BLOOM` on battery (P17).

## Owner checklist [HW] (needs you, the RTL-SDR and an unlocked desktop)
From the worktree after `. scripts/devshell.ps1` and a Release build (`cmake --preset all-x64-release`,
`cmake --build build/all-x64-release`). `<FM Hz>` is a strong local FM station, for example `98500000`.
1. **RTL-SDR waterfall:** `build\all-x64-release\bin\zeesdr-waterfall-demo.exe --source RTL-SDR --freq <FM Hz> --stats`. Check:
   - FM stations appear in Aurora, and the noise floor is dark without touching the levels.
   - Scrolling is smooth with no periodic stutter.
   - The wheel zooms around the cursor, and a drag pans and glides.
   - Double-clicking a station tunes it (you hear it) and the VFO slides there.
   - Dragging a VFO edge changes the bandwidth, and the chip reads like "WFM · 98.500 MHz · 200 kHz".
   - The crosshair shows frequency, dB and "x s ago".
   - `P` recolours the whole history at once.
   - `B`, `F` and `H` work.
   - `S` writes a PNG with readable axes.
   - The band strip and the sample bookmarks show.
2. **Frame time and pacing:** maximise the demo on the 4K/180 Hz display for 30 s and note the `--stats` line (GPU p95,
   CPU %, frame interval p99, PresentCount vs PresentRefreshCount). Repeat with `--max-fps 90`: the cadence should stay
   regular (refresh/2) and the CPU should drop. If the CPU is above about 50 %, check the NVIDIA "Max Frame Rate"
   setting, as in spike step 2, and note the result.
3. **Hardware bench:** `$env:ZSR_TEST_ADAPTER='1'; $env:ZSR_BENCH_ENFORCE='1'; ctest --test-dir build/all-x64-release -L bench --output-on-failure`.
   Adapter 1 is the AMD iGPU, the integrated-graphics proxy for the ≤ 2 ms target. Repeat with `ZSR_TEST_ADAPTER='0'`
   (RTX 5070 Ti). Record both `ZSR_BENCH` lines.
4. **DPI:** change the display scale 150 % → 100 % → 125 % → 150 % while the demo runs. Text and the waterfall should
   stay sharp, with no stretch and no black or magenta flash.
5. **Device loss:** unplug the RTL-SDR mid-run. The waterfall freezes, the title shows "device lost", and there is no
   crash. Optionally, also run `pnputil /restart-device` on the display adapter, or press Win+Ctrl+Shift+B to restart the
   graphics driver. Rendering should resume.
6. **Optional touchpad:** on a precision touchpad, pinch to zoom and two-finger scroll horizontally to pan.
7. **D3D debug layer (R23):** install the Windows optional feature "Graphics Tools"
   (`DISM /Online /Add-Capability /CapabilityName:Tools.Graphics.DirectX~~~~0.0.1.0`), then run
   `ctest --test-dir build/all-x64-debug -L gpu --output-on-failure`. The debug-layer leg of
   `History.BinCountChangeResetsHistory` now runs instead of skipping, and reports no D3D11 errors.

Added from the build ledger:

8. **Bloom gain and knee, by eye:** the gain is 1.0 and the knee is `1 - smoothstep(0.55, 0.80, tSelf)`, chosen from
   pixel measurements on WARP (a gain of 0.4 gave 7-9/255, not visible). Look at strong stations with `B` on and off;
   retune the two constants if the glow is too strong or too faint (Task 10 rulings).
9. **Aurora noise-floor contrast at auto-levels:** after the final review (median - 3 dB floor, Deep stop) the synth
   noise floor renders dark navy (Night to Deep) in the demo snapshot. Judge it on real RTL-SDR data; the knobs are the
   floor offset (`min = p50 - 3 dB`, `core/auto_levels.cpp`) and the Deep stop position in `palettes/aurora.json`.
10. **Render-thread CPU and present deltas on a real HWND:** `render_thread_cpu_pct` and the present counters measured
    on WARP/offscreen are not representative. Record them on the real window (the same `--stats` run as item 2).
11. **History VRAM on the iGPU:** up to about 256 MiB at 16384 x 4096 (history plus pyramid). Check the usage on the AMD
    iGPU with a large FFT and a tall window.
12. **Still pending from Phase 1a:** the owner HW batch in [phase1a-handoff.md](phase1a-handoff.md) (RDS and telemetry,
    unplug, start-up pick, overload) and the Phase 0 checklist in [phase0-handoff.md](phase0-handoff.md) (tag
    `v0.0.1-engine`).

## Planner's calls P1-P22 (decisions in the plan; cost if wrong in brackets)
- **P1 Build:** repo-root superbuild (presets `all-x64-debug`/`all-x64-release`) adds `engine/` then `render/`, which uses
  the in-tree `zeesdr::abi`. `render/` also configures standalone against an installed `ZeeSDREngine 0.1` package (its own
  `render/CMakePresets.json` and `render/vcpkg.json`); CI builds that as the contract test. The demo is skipped
  standalone. [Two manifests to keep in sync, gtest and nlohmann-json only.]
- **P2 vcpkg:** the superbuild uses `VCPKG_MANIFEST_DIR=${sourceDir}/engine`, so `engine/vcpkg.json` gains
  `nlohmann-json` (header-only, MIT, already used by the engine). [An engine manifest entry the engine does not use.]
- **P3 Text:** DirectWrite through Direct2D 1.1 interop on the same D3D11 device, not a glyph atlas. About 50 cached
  `IDWriteTextLayout`s. [A move to an atlas if a profile shows D2D over budget.]
- **P4 History width capped at 16384 columns** (D3D11 texture limit; 524,288 x 2048 x 2 B would be 2 GiB). Wider FFTs
  are reduced by a compute shader (peak or average). The spectrum line always uses the full-resolution latest frame.
  [Waterfall detail loss only when zoomed in more than 32x on FFTs above 16384 bins.]
- **P5 Zoomed-out decimation** by a horizontal reduction pyramid built per inserted row; about 2x the base texture
  memory (128 MiB at 16384 x 2048). Mode change rebuilds levels 1 and up. [Above 16384 bins only rows ingested after a
  change are exact (R29).]
- **P6 History rows** = max(2048, waterfall height in physical px rounded up to a multiple of 256), capped at 4096.
  Reallocating clears the history.
- **P7 Retunes:** each history row keeps its own centre and span, uploaded as float offsets relative to the current
  centre. Old rows stay at their true frequencies.
- **P7a Display centre and band span (R10):** host-set values once set, otherwise the latest frame's. Rows always use
  their own frame values.
- **P8 Scrolling:** `head` is the newest written row; `R(y) = head - 1 - y + p`; `rowIntervalEma` (alpha 0.1) rebases on a
  delta more than 2x off. One row interval of display latency, deliberately.
- **P9 Auto levels:** p20 and p99.5 over the visible bins (at most 16384 strided samples), floor EMA tau 1.0 s, peak
  tau 0.25 s up and 2.0 s down; `min = floor - 1 dB`, `max = max(peak + 3 dB, min + 25 dB)`. **Superseded by the final
  review ruling:** the floor is p50 and `min = floor - 3 dB` (the 25 dB minimum range still grows upward).
- **P10 Palettes:** JSON in `palettes/`, embedded at configure time, 256-entry RGBA8 LUTs interpolated in sRGB space.
  Order: Aurora, Ember, Ocean, Viridis, Turbo, Grayscale, Cividis.
- **P11 Frame pacing:** waitable object (`SetMaximumFrameLatency(1)`) plus `Present(k,0)`. The loop waits on the waitable
  only when the previous iteration presented, otherwise on a wake event with a 50 ms timeout. Idle when nothing changed.
  `k = min(ceil(refresh / max_fps), 4)`, so the lowest cap is refresh/4. No VRR detection. [Driver busy-wait CPU stays
  visible in stats; [HW] item 2 measures it.]
- **P12 Threads:** every host callback runs on the render thread (or the `zsr_render_frame` caller offscreen) with no
  renderer lock held. Input is queued and consumed at the start of the next frame.
- **P13 Device loss:** the renderer stops drawing and sends `ZSR_REQ_DEVICE_LOST` once; the host calls `zsr_recover` on
  the creating thread (same contract for all targets).
- **P14 Interaction values:** wheel notch = span x0.8 around the cursor; shift/horizontal wheel pans 10 % per notch;
  critically damped spring omega = 34 rad/s (about 180 ms); inertia tau 325 ms, stops below 20 px/s; a drag needs 4 DIP;
  minimum span `max(16 * span / bins, 100 Hz)`; double-click with no VFO tunes the centre; VFO body drag moves, edge
  zones are +-6 DIP (none under 18 DIP); arrow keys pan 10 %, `+`/`-` zoom x0.8/x1.25.
- **P15 Band "Tune here" card** is drawn by the renderer, not a WinUI tooltip (separate popup HWND, not clickable in
  place). Bookmark chips tune to the bookmark.
- **P16 Band-plan and bookmark formats:** SDR++ band-plan JSON plus optional `"hint"`; bookmarks
  `[{"name","frequency","color"?}]`. 1b ships only demo samples.
- **P17 Bloom on battery:** no power policy in the renderer; the host clears `ZSR_FEAT_BLOOM` (the demo does).
- **P18 Golden images** are rendered with text disabled; tolerance 0.5 % of pixels above 6 per channel and none above 48.
  Regenerate with `ZSR_UPDATE_GOLDENS=1` or `scripts/update-render-goldens.ps1`. All of `zsr_gpu_tests` is labelled
  `gpu;golden`.
- **P19 Benchmark:** GPU timestamp queries per pass, `ZSR_BENCH` lines. p95 <= 2.0 ms at 3840x2160, 65536 bins, all
  effects on, enforced only with `ZSR_BENCH_ENFORCE=1` on hardware. CI on WARP reports only.
- **P20 CI:** `engine.yml` extended (one runner, one vcpkg restore): superbuild, then standalone render against the
  installed engine package. Artifact upload stays `continue-on-error`.
- **P21 Light theme** changes only the spectrum background (`#F8FAFC`), axis text and card colours; the waterfall stays
  Night in both themes.
- **P22 Spectrum vertical range** `[min - 0.1(max-min), max + 0.25(max-min)]` of the active levels.

## Pre-flight rulings R1-R39 (all accepted and written into the task texts; cost if wrong)
Blocking:
- **R1** FakeRing takes `slotCount` and `firstSeq`; `feedSceneA` takes `rows`, `bins`, `centerHz`, `firstRow`;
  `Offscreen::drain` renders until ingestion stops. Cost: goldens bake in a 32-row image.
- **R2** Offscreen defaults to `drawText = false`, `features = 0`; waterfall and spectrum goldens compare only their own
  rect; "clears to Night" tests use split 0, features 0. Cost: golden churn every task.
- **R3** `Snapshot.FromCallbackIsStateError` moved to Task 13. Cost: Task 12 would not compile.
- **R4** Offscreen `zsr_snapshot_png` renders synchronously on the caller at the last frame's `now_ns`; the one-thread
  rule extends to it. Cost: every offscreen snapshot test deadlocks.
- **R5** Snapshot has a top margin (image `(w+56) x (h+20+28)` DIP) so the header never overlaps the compared crop.
  Cost: a test that cannot pass.
Important:
- **R6** RingReader is "unstarted" until `write_seq >= 0`, so a reallocation counts no false drops
  (`RingReader.ReattachAfterReallocationCountsNoDrops`). Cost: meaningless drop statistic.
- **R7** `render/CMakeLists.txt` sets the runtime output dir and `enable_testing()` when top level. Cost: standalone tests fail.
- **R8** `History::latestFrame()`/`latestBins()` for the spectrum pass. Cost: ad hoc class changes.
- **R9** `head()` is the newest written row. Cost: off-by-one scrolling.
- **R10** Display centre and span: host-set, then latest frame (P7a). Cost: overlays drift from the waterfall.
- **R11** `host_data` accepts `bandwidthHz >= 0` (zero draws a line), `dragEdge` uses the engine rule (clamp only when
  `maxBw > 0`). Cost: VFOs vanish, edge drags snap to 0.
- **R12** `Demo.SelfTest` uses a fresh config, counts only `VFO_CHANGED` after the TUNE, moves the VFO away first if it is
  already at +200 kHz, and sets `deviceLost` only for source owners. Cost: flaky gate.
- **R13** Persistence texture is R32_FLOAT; no compute shader reads a non-R32 typed UAV. Cost: broken persistence on some iGPUs.
- **R14** The loop waits on the waitable only after a present; `Present(min(k,4), 0)`. Cost: 1 s stalls after idle.
- **R15** `Levels.RejectedDisplayLeavesStateUnchanged` through the `internalRenderer()` seam; no ABI getter. Cost: partial apply unnoticed.
- **R16** Draft PR and CI after Task 1, again after Tasks 7 and 10; HWND tests skip only on DWM off. Cost: environment issues surface at the end.
- **R17** Interaction fixtures: view `{0, 0.5e6}`, VFO `minBw 1000, maxBw 400000, snap 100000`. Cost: ad hoc test changes.
- **R18** All of `zsr_gpu_tests` is `gpu;golden`; the goldens script fails if no tests are selected. Cost: goldens never generated.
Minor:
- **R19** `zsr_shaders` INTERFACE target; `Shaders.BytecodeEmbedded` in `test_shaders.cpp`. **R20** a task may always edit the
  two render CMake files. **R21** `check_dependents.cmake` fails if dumpbin is missing. **R22** `Spectrum.HiddenWhenSplitZero`
  replaced by layout and pixel checks. **R23** debug-layer leg skips and logs; `History.BinCountChangeWithoutReallocation`
  added; [HW] item 7. **R24** named-only tests need at least one assertion that fails if the behaviour is removed.
  **R25** small-height layout rule. **R26** `VfoBand`, `gridX`/`gridY` spans, `centerHz` param. **R27** `zsr_request.vfo` is
  `char[128]`; a truncated name is drawn but sends no requests. **R28** spectrum dB tests fix `auto_levels = 0, -110..-30`.
  **R29** known limitation above. **R30** anchored ctest regexes. **R31** expected skips above. **R32** `Demo.SelfTest`
  registered under `if(TARGET zeesdr-waterfall-demo)`; the demo installs the no-crash handlers. **R33** `setTarget(View,
  anchorFraction)` keeps the anchor frequency under the cursor during zoom. **R34** the font family is "Segoe UI Variable
  Text". **R35** Aurora 5 stops (above). **R36** `check-no-imgui.ps1 -BuildDir build/all-x64-*` works; the engine script's
  stale-database hint is unchanged. **R37** CI uploads `golden_out` on failure. **R38** snapshot reuses `frequencyTicks` and
  `TextLayer::drawAxes`. **R39** `qpcToNs` factored out and tested against the engine formula.
  Cost if wrong for the minors: small rework or a weaker test each, as listed in `preflight.md` (local, not committed).

## Rulings made on your behalf during execution (cost if wrong)
From the build ledger (local, not committed):
- Ruling: accept R1-R39 as proposed and fold them into the plan before Task 1 - cost: one plan revision.
- Ruling (Task 3): Layout 1000x100 at split 0.3 gives spectrum 48 (the brief's formula; the "64" in the brief was an
  arithmetic slip) - cost: one test value.
- Ruling (Task 5): bookmark and band names are also truncated to 127 B at a UTF-8 boundary, for consistency - cost: trivial.
- Ruling (Task 6): the renderer polls `maxFrames = 4096`, not 32 (the reader caps at `min(maxFrames, slot_count)`), so live
  behaviour is unchanged and 300-row scenes drain - cost: one constant.
- Ruling (Task 7): the waterfall pixel shader combines 3 texels per pixel, not 2, because 2 can drop an edge carrier under
  peak (P5) - cost: slight 2-px carrier widening.
- Ruling (Task 8): the offscreen *test helper* (`render/tests/support/offscreen.h`) sets `auto_levels = 0` as well as
  `features = 0`, keeping goldens and `levelAt` deterministic; auto-levels tests opt in. The renderer itself uses
  `zsr_display_defaults` (auto-levels on) for every target kind - cost: none for hosts.
- Ruling (Task 9): light-theme peak-hold colour is `#475569` at alpha 0.6 (warm white is invisible on `#F8FAFC`) - cost: one colour constant.
- Ruling (Task 10): bloom gain 1.0 (0.4 gave 7-9/255, not visible) - cost: retune one constant after the [HW] look.
- Ruling amended (Task 10): bloom self-mask is `1 - smoothstep(0.55, 0.80, tSelf)` (a 0.8 factor left an 11/255 hue shift) -
  cost: retune the knee.
- Ruling (Task 11): axis, band-strip and time labels on Night use `#E5E7EB` in both themes (P21's `#1F2937` is unreadable
  on Night) - cost: one colour rule.
- Ruling (Task 11 review): readouts report what is drawn (spectrum from the columns buffer, waterfall from the displayed
  pyramid level reduced by the active reduction) - cost: the readout can differ from the raw bin.
- Ruling (Task 12): spring settle tolerance 1e-4 in log-span (<= 0.1 px) so a 300 ms snap holds with omega = 34;
  `zsr_set_view` echo filter (1 s) accepted - cost: a genuine host set equal to a just-sent value is ignored.
- Ruling (Task 13): snapshot is `Renderer::snapshotPng` (needs private state), not a free `renderSnapshot` - cost: none externally.
- Ruling (Task 15 review): the self-test deletes only the engine's exact config file names and stamped backups (no
  `remove_all` on `--config`); a stuck worker's join times out, logs and calls `TerminateProcess`; the snapshot suppresses
  in-frame time labels; dB labels get a Night backing plate; the synth adds a fixed-seed noise floor of about -90 dBFS -
  cost: a user's `--config` directory is never wiped; the synth is no longer noise-free.
- Accepted deviation (Task 9): `GoldenLightTheme` enables `PEAK_HOLD` so it shows the ruling colour.
- Accepted (Task 12 concern 5): see the Task 12 report; concern 4 fixed (preview hold until echo match or 1 s).
- Accepted (Task 8): the waitable-after-present rule is unpinned by tests (timing-fragile).
- NOTE (Task 5): colours are internal `0xRRGGBBAA`; convert for D2D `ColorF` (`0xRRGGBB`) and R8G8B8A8 (little-endian
  `0xAABBGGRR`).
- NOTE (Task 10): text must be drawn on the backbuffer after the composite (scene alpha is the bloom key).
- NOTE (Task 7): history VRAM can reach about 256 MiB at 16384 x 4096 ([HW] item 11).
- NOTE (Task 10): `HostDataSettersRaceRenderThread` frame count may flake on CI if the window is occluded.
- NOTE (Task 14): the CI standalone step runs `-LE bench` (the bench takes about 176 s on WARP and already runs in the
  superbuild step).
- NOTE (Task 14): bench RTX 5070 Ti 4K p95 0.590 ms; render-thread allocations fell from 57.5 to 9.1 per frame.
- NOTE (Task 15): the demo reached 177 fps with GPU 0.27 ms on the owner's hardware; Aurora renders the synth noise floor
  as mid-teal at auto-levels ([HW] item 9).
- Pushed for CI during execution: Tasks 1, 6, 7, 10, 11, 12, 13, 14, 15; Task 10's first push failed CI on a Release-only
  lambda-capture error in `test_abi_display.cpp` (Task 8 code), fixed in `acb8ccd6`.

## Deferred minors and parked items ("can wait", by task)
- **Task 1**: `check-no-imgui` stale-database hint for root/render edits (R36: README mentions it); `TIMEOUT 0` ignored;
  `dumpbin` cached path.
- **Task 2 (carried to Task 12)**: confirmed fixed in Task 12 (`142607b9`): the anchored zoom-out clamp, the
  anchored-to-unanchored velocity resync, the 100 ms inertia window bound, the `reset({NaN, span})` guard and the
  compounding test's cursor.
- **Task 3**: `hitTestVfo` body extension kept as is.
- **Task 4**: stride aliasing in auto-levels sampling (by design).
- **Task 5 to Task 11**: done. The band `hint` cap is 512 B (cut at a UTF-8 boundary); names and types stay at 127 B.
- **Task 6**: reworded `zeesdr_render.h` at `zsr_destroy` (done in Task 16): after an abandoned destroy, at most one
  already-dispatched callback may still run or return; no new callback starts.
- **Task 8**: auto-levels do not recompute on zoom until the next frame.
- **Task 9**: N1 done in the final fix wave (item 13: unseeded bins are out of the sum, the count and the min); N2 no test
  for the under-one-bin-per-pixel interpolation; M7 averaging smears across a retune.
- **Task 11**: done (U+2028, U+2029 and U+0085 map to spaces in `layoutFor`; the layout cache is keyed on the raw string).
- **Task 12**: an edge drag (`VFO_BANDWIDTH`) is not clamped to the engine's limits (it waits 1 s for the echo); harden the
  `CANCEL` seamless test with 1 ms ticks and a fixture comment.
- **Task 14**: done in the final fix wave (item 10: the present samples and intervals are cleared on recover).
- **Task 15**: time label was drawn twice in snapshots (fixed in `ae2ff446`); the synth had no noise floor (fixed).
- Items marked "fix wave" in the ledger go to the final whole-branch review and fix wave, which run after Task 16.

## Task list
Tasks 1-16 are complete. The final whole-branch review and the fix wave come after Task 16.

## Final fix wave (whole-branch review items 1-17)
Every behavioural fix has a test that failed first (`render/tests/test_final_review.cpp` unless noted).
1. Device loss found while the render thread serves an HWND snapshot now reaches the callback (`deliverRequests()` after
   `serviceSnapshots()` and in the lost branch).
2. **Ruling: offscreen lock.** `zsr_render_frame`, `zsr_read_pixels`, offscreen `zsr_snapshot_png` and `zsr_recover` take
   one recursive per-renderer lock with try-lock and return `ZSR_ERR_STATE` with a message on contention (header
   "Threading").
3. The creating thread is recorded: `zsr_recover` elsewhere returns `ZSR_ERR_STATE`; `zsr_destroy` elsewhere logs and
   returns without freeing. The panel is detached and released on the creating thread.
4. Struct layouts pinned in C11 (`abi_c_compile.c`) and C++ (`test_abi_layout.cpp`); every size matched the expected value
   (request 152, create_desc 56 with callback at 40, display 52, pointer 48 with time_us at 40, readout 24, stats 88).
5. `zsr_display_defaults` already kept a larger `struct_size` and refused a short one; now pinned by
   `AbiDisplay.DefaultsKeepCallerStructSize`.
6. **Ruling: auto-levels floor and Deep stop.** min = p50 - 3 dB (25 dB minimum range applied upward); Aurora gained Deep
   `#141B33` at 0.2. Nine goldens regenerated and inspected; the demo snapshot shows a dark navy noise floor.
7. `zsr_snapshot_png` sets the render thread's event while still holding the state lock.
8. **Ruling: ring bounds.** `slot_count <= 65536` and `slot_stride_bytes == round_up(64 + max_bins * 4, 64)` exactly (the
   engine's `strideFor`); `RingReader.HeaderBoundsMatchEngineLayout`.
9. Untrusted timestamps: saturating differences (`satSubNs`) everywhere a ring timestamp is subtracted; the time-tick
   boundary cannot underflow.
10. `zsr_recover` clears the frame intervals and the DXGI present samples.
11. Band columns in one pass (newest segment first, each column written once); at most 64 band labels per frame.
12. Bookmark-chip and "Tune here" clicks act on the frequency/band captured at DOWN; the hover card hides when the index no
    longer names the hovered band (`Interaction.*CapturedAtPress`).
13. Spectrum columns leave never-finite bins out of max, min, sum and count (the block level carries a count).
14. Demo: size-checked `readFile`; console close/logoff/shutdown posts `WM_CLOSE` and waits up to 5 s for the orderly
    shutdown (atomic `hwnd`); `--self-test` capped at 86400 s (`Demo.SelfTestRejectsHugeTimeout`); seqlock read of the
    ring's sample rate.
15-16. This document (corrections above and the 1c notes).
17. **CI crash after the self-test PASS (no audio device).** The engine was initialised on the bridge worker and shut down
    on the UI thread after the worker had exited, so the audio sink (RtAudio WASAPI: `CoInitialize` in its constructor,
    `CoUninitialize` in its destructor) was created and destroyed on different threads and undid a COM initialisation it
    never made. The worker now runs `zse_stop` + `zse_shutdown` itself; `FFT_RING_CHANGED` no longer calls
    `zse_fft_attach` outside init/shutdown ("the engine is not running"). `Demo.SelfTestNoAudioDevice` fakes a machine
    without audio endpoints (`ZEESDR_DEMO_FAKE_NO_AUDIO_DEVICES`: rtaudio's `CoCreateInstance` gets an empty
    `IMMDeviceEnumerator`; its `CoInitialize`/`CoUninitialize` are tracked per thread) and fails on a cross-thread
    `CoUninitialize` (red before the fix) or a crash. The access violation itself did not reproduce locally, even with
    the fake and one CPU core; the demo now prints the faulting module and a symbolised stack on any unhandled exception
    (minidump in `ZEESDR_DEMO_DUMP_DIR`), so the next CI run shows where it crashes if it still does.

## Final review
Two opus seats reviewed the whole branch (dd899e4f..59d48608): one for spec/plan alignment and 1c readiness, one for bugs and security. Neither found anything Critical, and both said "ready to merge with fixes". A single fix wave (`d9009c00..15d170e1`, plus `98ad22e1`) addressed all 17 items. Item 17 is the CI demo crash that appeared on the no-audio-device runner.

- **Must-fix items, all done:**
  - device loss during an HWND snapshot is now delivered to the host
  - offscreen `zsr_render_frame`/`read_pixels`/`snapshot`/`recover` are serialised (contention returns `ZSR_ERR_STATE`)
  - `zsr_destroy`/`zsr_recover` are thread-affine (wrong thread: recover returns `STATE`, destroy leaks safely)
  - ABI struct size/offset pins
  - `zsr_display_defaults` keeps the caller's `struct_size`
  - the auto-levels floor moved to p50 − 3 dB and Aurora gained the Deep `#141B33` stop at 0.2, so the noise floor now renders dark navy (§7.2)
  - snapshot `SetEvent` moved under the lock
  - ring header bounds: `slot_count ≤ 65536`, stride equals the engine's `strideFor`
  - saturating timestamp arithmetic
  - present stats reset on recover
- **Should-fix items, all done:**
  - one-pass band painting and a 64-label cap
  - press-time capture of bookmark and band targets
  - never-finite bins left out of the spectrum mean
  - demo hardening: bounded file reads, orderly console close, `--self-test` cap, seqlock ring read
- **Item 17:** `zse_init`/`zse_stop`/`zse_shutdown` now all run on the demo's worker, and `FFT_RING_CHANGED` is ignored outside the init/shutdown window. CI run on `15d170e1` passed `Demo.SelfTest`, `Demo.SelfTestNoAudioDevice` and `Demo.SelfTestKeepsForeignFiles` on the no-audio runner. The re-reviewer doubted that the cross-thread COM imbalance alone could cause an access violation. The demo now prints the faulting module and stack, and writes a minidump when `ZEESDR_DEMO_DUMP_DIR` is set, so any recurrence can be diagnosed.
- **Residual found by the re-review and fixed:** `98ad22e1`. Offscreen `zsr_destroy` now waits for an in-flight `zsr_render_frame` to release its lock.
- **Declined, with reasons:**
  - Pinning the ring's `slot_count == 32`: the tests use larger rings, and the engine is in-process. The cost if wrong is that a corrupted header claiming 33–65536 slots could over-read.
- **Spec §7.2:** updated to the 6-stop Aurora ramp as built.
