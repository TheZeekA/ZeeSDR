# Spike findings: WinUI 3 SwapChainPanel + D3D11 waterfall (Task 14, throwaway)

Read this before writing the Phase 1 renderer plan.

## Summary

| Check | Result | Key number |
|---|---|---|
| (a) smooth scroll at refresh, p99 < 1.5x refresh | **PASS pending unlocked re-run** | p99 5.78 ms against a 1.5x limit of 8.33 ms (refresh 5.55 ms). 0 late frames in 10 s. This is the render loop's wake-to-wake interval, not the cadence actually displayed; displayed cadence was not measured in the headline run. |
| (b) resize without black flashes or stretching | **PASS (automated part)** + **NEEDS HUMAN CHECK** | 14 programmatic resizes + 2 drag runs: backbuffer matched the panel's physical size every time, 0 magenta (uncovered panel) samples, 0 interior flashes, 0 device-removed. Window-edge black slivers for up to ~14 ms after a grow (window level, see below). |
| (b) DPI change between 100 % / 150 % monitors | **NEEDS HUMAN CHECK** | Only one display on this machine (3840x2160 at 150 %), so this could not be automated. |
| (c) flyout / tooltip over the panel (airspace) | **PASS (automated, via PrintWindow)** + **NEEDS HUMAN CHECK** (on screen, hover) | Flyout: 98.7 % of the expected pixels, composited above the swap chain, 0 flyout pixels in the backbuffer. Tooltip: own popup HWND, 32400/32400 px, 100 % over the panel. |
| (d) render-thread CPU < 5 % of a core at 1080p | **FAIL as configured on this machine**; mitigation found but **not acceptable as tested** | Default loop: 57.8 % (time is spent inside `Present()`, consistent with a driver busy-wait). The plain HWND swap chain shows the same 56.5 %, so SwapChainPanel is not the cause. App-side pacing at 171 Hz cuts CPU to 1.5 %, but it repeats about 9 frames per second on this fixed 180 Hz display (PresentCount 1710 vs PresentRefreshCount 1801 in 10 s; frameStatsOk=1 for this window), against about 3 per second by default. That is likely judder (inferred from repeat counts, not seen by eye). |
| (e) palette LUT change recolours the whole history in the next frame | **PASS** | LUT applied on the first frame after the request. That frame is 100 % grayscale in the oldest 64 rows and the whole frame. Level correlation before/after the switch is 0.995 (scroll baseline 0.982). |

**Bottom line:** WinUI 3 SwapChainPanel hosting works for the Phase 1 renderer. Nothing found here blocks Phase 1, but (a) is PASS pending an unlocked re-run. The open issue is frame pacing. On this machine hardware presents run at 177 Hz and the render thread spends the frame inside `Present()` burning CPU. The **hypothesis** is an external cap (an NVIDIA driver setting); that is not yet confirmed. The quick fix tried here (app-side pacing at 171 Hz) causes likely judder (inferred from repeat counts, not seen by eye). Phase 1 needs a pacing design validated on displayed cadence (see R3).

**Important caveat:** the workstation was **locked** during every automated run (`metrics.json` → `env.session_locked: true`). The lock screen means:
- GDI screen grabs return the lock screen. The harness detects this and switches to `PrintWindow(PW_RENDERFULLCONTENT)` on the app window. That shows what DWM composes for the window, not what is on the monitor.
- Frame pacing was measured with the window not visible. The owner should re-run `run.ps1 -Measure` once while unlocked (see "NEEDS HUMAN CHECK: exact steps").

## Environment

- Windows 11 Pro 10.0.26300. One display, 3840x2160 at 180 Hz, 150 % scale (CompositionScale 1.5).
- GPUs: NVIDIA GeForce RTX 5070 Ti (default adapter, drives the display) and AMD Radeon iGPU.
- .NET SDK 10.0.404. Microsoft.WindowsAppSDK **1.8.260921001**, unpackaged (`WindowsPackageType=None`, `WindowsAppSDKSelfContained=true`, no MSIX, no bootstrapper). Runs straight from `bin\`.
- MSVC (VS 17 generator via `scripts/devshell.ps1`), C++20, runtime HLSL via `D3DCompile` (vs_5_0/ps_5_0).

## What was built

- `spike_render/` (C++ DLL). Required exports: `sr_attach(ISwapChainPanelNative*, w, h, dpiScale)`, `sr_resize(w, h, dpiScale)`, `sr_detach()`. `w,h` are **physical pixels** (`ActualSize * CompositionScaleX`). The rest of the exports are instrumentation only: stats, readback, grabs, PNG, HWND comparison run.
  - D3D11 device. `CreateSwapChainForComposition` with `FLIP_SEQUENTIAL`, 2 buffers, `B8G8R8A8`, `SCALING_STRETCH`, `ALPHA_MODE_IGNORE`, `FRAME_LATENCY_WAITABLE_OBJECT`, `SetMaximumFrameLatency(1)`.
  - `SetMatrixTransform(1/scale)` so backbuffer pixels map 1:1 to physical pixels.
  - Dedicated render thread: wait on the waitable, apply pending resize/palette, push synthetic FFT rows, draw, `Present(1,0)`.
  - History: `R16_FLOAT` 2048 bins x 2048 rows ring, one `UpdateSubresource` per FFT row. The ring is pre-filled so the panel is full at start.
  - Pixel shader: wrap-V sampling of the ring, offset uniform = head row + fractional progress toward the next row. That gives sub-row interpolation, so scrolling runs at display rate and is decoupled from the 20 Hz FFT rate. dB → [0,1] → 256-entry `R8G8B8A8` 1D LUT.
  - Synthetic data: exponential-distributed noise around -100 dB, plus 3 drifting carriers (-45/-60/-72 dB).
- `SpikeApp/` (C# WinUI 3, mostly code-only). Toolbar (palette cycle, "Show flyout over panel", "Sync resize" toggle), a SwapChainPanel with a XAML stats overlay as its child, a tooltip on the panel, and a magenta backdrop behind the panel. `--measure` runs the automated checks, writes `findings/metrics.json` and the PNGs, and exits.
- Interop choice: **C# QIs the panel** (`((IWinRTObject)panel).NativeObject.ThisPtr` → `Marshal.QueryInterface` with the WinUI 3 IID). It passes the raw `ISwapChainPanelNative*` to `sr_attach` and releases its own reference. Native QIs again defensively, so passing the panel's `IInspectable*` would also work. `SetSwapChain` runs on the UI thread, inside `sr_attach`, from `Panel.Loaded`.

## Measurement method

- Frame time = QPC interval between successive returns of the waitable wait. That is what the compositor paces when the waitable works. p50/p95/p99/max over a 10 s window. "Late" = interval > 1.5x refresh. Refresh comes from `DwmGetCompositionTimingInfo`. **This measures the render loop's wake cadence, not what the display shows.** Displayed cadence comes only from `DXGI_FRAME_STATISTICS` (PresentCount vs PresentRefreshCount), and `GetFrameStatistics` failed (`frameStatsOk=0`) for the headline 10 s default window and the HWND run. The repeated-frame figures below come from the 5 s extra windows and the self-paced window, where it succeeded.
- Render-thread CPU, two ways: `GetThreadTimes` (tick-sampled at ~15.6 ms, coarse at low load) and `QueryThreadCycleTime` / elapsed TSC (the pass/fail number). `cpuCyclesPct` is approximate: thread cycles divided by elapsed `__rdtsc`, which assumes the thread-cycle counter and the TSC tick at the same invariant rate. Also recorded: % of wall time spent in the waitable wait and inside `Present()`.
- Readback: on request the render thread `CopyResource`s the backbuffer it is about to present into a staging texture and maps it. Each readback records its frame index, the frame on which the current palette was first used, and the frame counter when the request arrived.
- Screen evidence: a GDI screen grab is compared against the readback first. If the grab doesn't match (locked session), the harness falls back to `PrintWindow(PW_RENDERFULLCONTENT)`. `metrics.json` → `grab_sanity` shows which source was used: here screen diff 28 (invalid), window diff 2.8 (valid).
- Hardware-independent control: the same render loop on a plain Win32 HWND flip swap chain (`sr_hwnd_test`), and runs on other adapters (`SPIKE_ADAPTER`).

## (a) Smooth scroll at monitor refresh: PASS pending unlocked re-run

Default configuration, panel 1920x1080 physical, 10 s:

| | fps | p50 | p95 | p99 | max | late (>1.5x) |
|---|---|---|---|---|---|---|
| SwapChainPanel (default) | 176.9 | 5.649 | 5.658 | 5.779 | 5.936 ms | 0 / 1770 |
| SwapChainPanel, self-paced 171 Hz | 170.9 | 5.858 | 6.187 | 6.307 | 6.847 ms | 0 |
| SwapChainPanel, panel 3200x1800 | 177.0 | | | 5.807 | | 0 |
| Plain HWND swap chain, 1920x1080 | 176.9 | | | 5.773 | | 0 |
| WARP adapter (earlier run) | **180.0** | 5.553 | | 5.608 | 5.650 | 0 |

Refresh interval is 5.5536 ms (180.08 Hz). The criterion (p99 < 8.33 ms) passes with a wide margin in every configuration, and the wake intervals are extremely regular. These are loop wake intervals measured while the session was locked; they are not displayed frame times.

What the numbers also show: on the hardware adapters the present rate is **exactly 177.0 Hz, not 180**. By `DXGI_FRAME_STATISTICS` that is 15 refreshes per 5 s without a new frame (PresentCount 886 vs PresentRefreshCount 901), i.e. 3 per second. Either a frame repeats roughly every 59 frames (fixed refresh) or the display runs at 177 Hz (VRR). On a fixed-refresh panel that is a 5.5 ms hitch about 3 times a second. The criterion doesn't flag it, but a human might see it. The display did refresh at 180 Hz during these runs (PresentRefreshCount rose 180 per second), so it was not running VRR. WARP runs at a clean 180.0. See (d) for the cause.

The self-paced 171 Hz run is worse for cadence: PresentCount 1710 vs PresentRefreshCount 1801 over 10 s (frameStatsOk=1 for this window) is about **9 repeated frames per second**. Its wake-interval p99 (6.31 ms) passes the criterion anyway, which shows the criterion can't see judder.

## (b) Resize: PASS (automated part) + NEEDS HUMAN CHECK

Seven programmatic `AppWindow.ResizeClient` steps (shrink, grow, 800x500 up to 3000x1600). Each step was sampled at 44-176 Hz for 600 ms. Then a "drag" of 60 resizes 16 ms apart (1200x700 → 2000x1150), sampled continuously. Everything ran twice: with sync resize (`sr_resize` blocks the UI thread up to 100 ms until the render thread has presented at the new size) and with async resize.

| | sync resize | async resize |
|---|---|---|
| settled, and backbuffer == panel physical px | 7/7 | 7/7 |
| black pixels in the settled backbuffer readback | 0 | 0 |
| magenta (panel not covered by the swap chain) in any sample | **0** | **0** |
| interior flash samples (black or magenta inside the old∩new area) | **0** of 459 | **0** of 474 |
| edge black after the window reached its new size (steps) | 4 samples, max 1.7 % of the panel area, gone by 13 ms | 2 samples, max 0.8 %, gone by 14 ms |
| drag: interior flash / edge-black samples | 0 / 62 of 92 (max 2.7 %) | 0 / 85 of 128 (max 2.7 %) |
| device removed / present errors | 0 / 0 | 0 / 0 |

Reading this:
- The swap chain never lagged XAML layout at the sampled rate (magenta never appeared). The backbuffer size always ended equal to the panel's physical size, with the matrix transform at 1/1.5. So there was no lasting stretch.
- The black edge slivers are **window level**: the newly exposed area of the window is black before WinUI/DWM fill it. They show up the same with sync and async, and they aren't magenta, so they aren't swap-chain gaps. This matches the known WinUI 3 resize behaviour. PrintWindow evidence may not equal what the monitor shows.
- A 1-2 frame **stretch** while the old buffer is still bound at a new panel size can't be ruled out at this sampling rate. Human eye needed.
- Sync vs async made no measurable difference here.

**DPI change:** wired up (`CompositionScaleChanged` → `sr_resize(physical px, new scale)` → `ResizeBuffers` + `SetMatrixTransform(1/scale)`) but **not exercised**. There is only one display, and changing the system scale programmatically is too invasive. NEEDS HUMAN CHECK.

## (c) Flyout / tooltip over the panel (airspace): PASS (automated) + NEEDS HUMAN CHECK

- **Flyout** (`Flyout.ShowAt(panel)` with a 320x160 pure-green border): 113,701 of 115,200 expected green pixels (98.7 %; the rest is the rounded presenter edge) inside the panel area of the window capture. There are **0** green pixels in the swap-chain backbuffer, so the flyout is composited above the swap chain, not drawn into it. No extra HWND was created: in WinUI 3 1.8 the flyout lives in the main window's composition tree. See `findings/flyout_over_panel.png`.
- **Tooltip** (`ToolTip.IsOpen = true`, 240x60 orange): it does **not** render in the main window. WinUI 3 creates a separate top-level popup HWND (class `Microsoft.UI.Content.PopupWindowSiteBridge`). It contains all 32,400 expected pixels, and 100 % of its rect lies over the panel. A separate top-level window is z-ordered above the app window by DWM, so it can't conflict with the swap chain (the swap chain is a visual inside the main window, not an HWND). See `findings/tooltip_popup_window.png`.
- The XAML stats overlay (a child of the SwapChainPanel, semi-transparent) also composites over the waterfall. It is visible in `flyout_over_panel.png`.
- Not verified: the on-monitor result while unlocked, hover-triggered tooltip timing, and flyout light-dismiss over the panel (pointer input on a SwapChainPanel).

## (d) Render-thread CPU at 1080p: FAIL as configured on this machine; tested mitigation likely judders (inferred from repeat counts, not seen by eye)

| configuration (1920x1080, 10 s) | CPU, cycles | CPU, GetThreadTimes | time in wait | time in Present() |
|---|---|---|---|---|
| SwapChainPanel, default (waitable + `Present(1,0)`) | **57.8 %** | 56.5 % | 0.07 % | 99.8 % |
| Plain HWND swap chain, same loop | 56.5 % | | 0.05 % | 99.9 % |
| SwapChainPanel, panel 3200x1800 | 57.3 % | | | |
| SwapChainPanel, FFT rows at 60 Hz | 56.9 % | | | |
| **SwapChainPanel, app-side pacing at 171 Hz** | **1.5 %** | 1.1 % | | 1.25 % |
| WARP adapter (earlier run, default loop) | | 2.0 % | 98 % | 1 % |

Diagnosis, from env-var experiments (`SPIKE_*` knobs, see below). **The raw outputs of these runs were not retained.** Each run overwrote `findings/metrics.json`. Only the configurations in the table above (plus the 5 s extras) are in the committed `metrics.json`. Items 3-5 come from that session's console output, transcribed here; they were run with the session locked.
1. With the default loop the waitable returns instantly and **`Present()` blocks for the whole frame while spinning the CPU**. So the waitable isn't what paces the loop.
2. It happens **identically on a plain HWND swap chain**, so it isn't SwapChainPanel or composition related.
3. Transcribed: 2 buffers gave 176.9 fps, 59.0 % CPU (GetThreadTimes), 99.8 % in Present; 3 buffers gave 176.9 fps, 57.8 %, 99.8 %; `Present(0,0)` gave 176.9 fps, 57.0 %; `Present(2,0)` gave 176.9 fps, 59.2 %; `DO_NOT_WAIT` + Sleep(1) retry gave 176.9 fps, 56.7 %, 99.8 % in Present. So the behaviour doesn't change with 3 buffers, `Present(0,0)`, `Present(2,0)` (sync interval 2 still ran at 177 fps, so vsync is overridden), or `DXGI_PRESENT_DO_NOT_WAIT` (Present still blocks; it never returns `WAS_STILL_DRAWING`).
4. Transcribed: the AMD iGPU path (`SPIKE_ADAPTER=1`) also ran at 176.9 fps, with 45.8 % CPU, 88 % in Present, 11.7 % in the wait, p99 8.25 ms and 15 late frames. That path presents onto the NVIDIA-driven display.
5. Transcribed: WARP (`SPIKE_ADAPTER=2`) rendered at 180.0 fps with the waitable working as designed: 98 % of the time waiting, 2.0 % CPU, p99 5.61 ms.
6. In the committed run, pacing the loop in-app at 171 Hz with a high-resolution waitable timer removed the busy time: 1.5 % CPU, 1.25 % in Present. A 120 Hz cap (transcribed) also removed it. **But 171 Hz pacing on this fixed 180 Hz display repeats about 9 frames per second** (see (a)), so it is not an acceptable fix as tested.

**Hypothesis, not confirmed:** something outside the app caps hardware presents at 177 Hz and busy-waits inside `Present()` to enforce it. 177 = 180 − 3 is the classic G-SYNC frame-cap value, which points to an NVIDIA Control Panel global setting ("Max Frame Rate" = 177 and/or forced V-Sync / Low-Latency mode). Every run was done with the session locked, and the setting could not be inspected from here. To confirm or refute it: human step 1 (unlocked re-run), then step 2 (Max Frame Rate off, re-run). Away from `Present()`, the renderer's own per-frame CPU work is small: about 1.5 % of a core at 1080p when the loop is not stuck in `Present()`, synthetic data generation included.

## (e) Palette LUT change recolours the whole history next frame: PASS

The palette switch (Aurora → Grayscale) and a readback request go to native as one locked request. Result: request registered while frame 5993 was in flight. The LUT was first used on frame **5994**, and the readback is of frame **5994** (`apply_latency_frames = 1`, i.e. the first frame started after the request).
- Oldest 64 visible rows (2048 bins of history that are many seconds old): gray fraction **0 %** before, **100 %** after. The whole frame is 100 % gray after.
- Same data, only recoloured: the normalised level recovered from Aurora (nearest-LUT inversion) vs Grayscale (G/255) on those rows correlates at **0.995**. Two consecutive Aurora frames (scroll baseline) correlate at 0.982.
- Screenshots: `findings/palette_aurora.png`, `palette_grayscale.png`, `palette_ember.png` (512x256 crops of the oldest rows).

This is the spec's §7.1 claim working as intended: raw dB in `R16_FLOAT` plus a LUT in the shader means palette (and by extension min/max/contrast) changes are free and instant.

## NEEDS HUMAN CHECK: exact steps (batch these)

Prerequisite: unlock the workstation. Build with `spikes/swapchain/build.ps1` if not already built.

1. **Unlocked re-run of the automated checks.** Run `powershell spikes\swapchain\run.ps1 -Measure`. Don't touch the mouse or keyboard for about 70 s: the window is always-on-top and resizes itself; a second plain window appears for the last 10 s. Then open `spikes\swapchain\findings\metrics.json` and record:
   - `env.session_locked` should be `false`, and `grab_sanity.source_used` should be `screen (GDI BitBlt)`.
   - `a_d_1080p.stats.p99Ms` should be < 1.5x `refreshMs`, and `a_d_1080p.stats.cpuCyclesPct`.
   - `b_resize.*.steps[*].transition` and `b_resize.*.drag`: interior flash / edge numbers, now from real screen grabs.
   - `c_airspace.*.pass`.
2. **NVIDIA frame cap (tests the (d) hypothesis).** Open NVIDIA Control Panel → Manage 3D settings → Global: note "Max Frame Rate", "Vertical sync" and "Low Latency Mode". If Max Frame Rate is 177 (or V-Sync is forced), temporarily set Max Frame Rate = Off, re-run step 1, and check whether `a_d_1080p` shows about 180 fps, `waitPct` around 98 % and `cpuCyclesPct` < 5 %. Restore the setting afterwards.
3. **Resize by hand.** `powershell spikes\swapchain\run.ps1`. Drag the right and bottom window edges quickly back and forth for about 10 s, and also maximise and restore.
   - **Magenta** anywhere means the swap chain isn't covering the panel (a renderer bug).
   - **Black** at the window edges means window level (WinUI/DWM).
   - The waterfall visibly **stretching or squashing** for a frame means a matrix/resize ordering problem.
   - Toggle "Sync resize" off and repeat. Note any difference.
4. **DPI change.** With the app running, Settings → System → Display → Scale: change 150 % → 100 % → 125 % → 150 %. If a second monitor at a different scale is available, also drag the window across it slowly. Expected: the overlay line `bb WxH @ scale` updates to the new scale, the waterfall stays sharp (1:1 pixels, not blurry or stretched), there are no black or magenta flashes, and `devRemoved 0`.
5. **Airspace by hand.** Hover the waterfall: the tooltip should appear on top. Click "Show flyout over panel": the green flyout should draw over the waterfall, the waterfall should keep scrolling underneath, and clicking on the waterfall should dismiss the flyout.
6. **Smoothness by eye.** Watch the carriers scroll for about 10 s. They should move continuously with no periodic stutter. (Relevant because of the 177/180 cadence in (a).)

## Recommendations for the Phase 1 renderer

R1. **Keep this hosting architecture.** It works as tested: C++ DLL, composition swap chain, `ISwapChainPanelNative::SetSwapChain` on the UI thread, a dedicated render thread, and the waitable object. Rendering never touches the UI thread except for the one `SetSwapChain` call and the bounded sync-resize wait.

R2. **API shape.** Something like `zr_attach(panelNative, physW, physH, scale)`, `zr_resize(physW, physH, scale)`, `zr_detach()`, plus a lock-free "view state" block (palette id, min/max dB, zoom, VFOs) that the render thread latches once per frame. That is the same pattern as `pendingPalette` here; one frame of latency was verified. Pass sizes in **physical pixels** from C#, computed from `ActualWidth * CompositionScaleX`, and apply `SetMatrixTransform(1/scale)` on every resize/scale change. Have C# QI for `ISwapChainPanelNative` and pass the raw pointer; native QIs defensively.

R3. **Frame pacing: design it in Phase 1 and validate it on displayed cadence before adopting it.** The spike's app-side pacing is **unvalidated by eye; likely judder (inferred from repeat counts, not seen by eye)**. At 171 Hz on a fixed 180 Hz display it repeated about 9 frames per second (PresentCount 1710 vs PresentRefreshCount 1801 over 10 s; frameStatsOk=1 for this window), against about 3 per second with the default loop. Requirements for Phase 1:
- Judge pacing on **displayed cadence**: `DXGI_FRAME_STATISTICS` PresentCount vs PresentRefreshCount (handle `GetFrameStatistics` failures, which happened here), or PresentMon. Don't judge it on loop wake intervals.
- **Never pace below refresh on a fixed-refresh display.** Options to evaluate:
  - (i) Keep `Present(1,0)` cadence and only relieve the busy-wait, e.g. sleep until shortly before the expected vblank / waitable signal so that `Present()` has less to spin on, without lowering the frame rate.
  - (ii) Apply a lower app-side cap only when VRR is detected and active, where presenting at 171 Hz doesn't repeat frames.
  - (iii) Otherwise accept the driver's cap and its CPU cost, and surface it, e.g. a "max fps" user setting.
- The spike's timer wait sits **before** the waitable wait. That adds a phase offset between when the frame is built and the vblank it lands on, plus up to a timer period of extra input/data latency. A Phase 1 design should place any sleep relative to the waitable/vblank, not ahead of it.
- Pause rendering when the panel is hidden or minimised.

Without some mitigation, on systems with such a cap the render thread burns about 55-60 % of a core (assuming the hypothesis in (d) holds).

R4. **Resize.** `ResizeBuffers` on the render thread, after releasing RTV/staging and calling `ClearState`, passing the same `FRAME_LATENCY_WAITABLE_OBJECT` flag. Keep the sync-resize handshake (UI thread waits ≤ 100 ms for the first present at the new size). It is cheap and showed no downside. Re-evaluate after human step 3.

R5. **Instrumentation is worth keeping in debug builds.** Frame-time percentiles, cycle-accurate render-thread CPU, wait vs `Present()` split, backbuffer readback on demand, and the HWND control run. They turned a vague "CPU is high" into a diagnosis in a few runs.

R6. **History ring ≥ panel height.** Spike limitation: the ring is 2048 rows at 1 row per pixel, so a full-height 4K panel (2160 px) wraps. Size the ring from the panel height and the rows-per-pixel setting, or use the spec's default 2048 with ≥ 1.06 px per row at 4K.

R7. **Trim the Windows App SDK payload.** The 1.8 metapackage, self-contained, puts **140 MB** next to the exe, including DirectML (18.7 MB), ONNX Runtime and the Windows AI assemblies. Phase 1 should reference only the component packages it needs (WinUI, Foundation, InteractiveExperiences) or evaluate framework-dependent deployment.

R8. **GPU time was not measured here** (spec target ≤ 2 ms at 4K on Intel Xe). Add timestamp queries in Phase 1 and test on an iGPU.

## Pitfalls hit (save Phase 1 the time)

1. **WinUI 3 `ISwapChainPanelNative` IID is `63aad0b8-7c24-40ff-85a8-640d944cc325`** (`microsoft.ui.xaml.media.dxinterop.h`, WindowsAppSDK.WinUI 1.8). It is not the UWP `f92f19d2-…`, and not the `cb7ab3a2-…` mentioned in the task notes.
2. **`SwapChainPanel.Background` throws** ("Setting 'Background' property is not supported on SwapChainPanel"). Put a backdrop element behind the panel instead.
3. **A code-only `Application` can't create `XamlControlsResources`** ("Cannot find a resource with the given key: AcrylicBackgroundFillColorDefaultBrush"), because no `IXamlMetadataProvider` is generated. A minimal `App.xaml` that merges `XamlControlsResources` fixes it.
4. **`DisplayArea.FindAll()` can't be enumerated with `foreach`/LINQ** (CsWinRT `InvalidCastException`). Index it with `Count` and `[i]`.
5. **WinUI 3 tooltips are separate popup HWNDs** (`Microsoft.UI.Content.PopupWindowSiteBridge`); flyouts (1.8 defaults) live in the main window's tree. Window captures (PrintWindow, Windows.Graphics.Capture on the main HWND) won't include tooltips.
6. **GDI screen grabs return the lock screen** when the session is locked. `PrintWindow(hwnd, PW_RENDERFULLCONTENT)` still captures the DWM-composed window, swap chain included.
7. **WIC PNG encoder:** `SetPixelFormat` can silently change the format. Ignoring the returned GUID produced striped PNGs. Use `32bppBGRA` and verify the returned GUID.
8. **A frame cap of unconfirmed origin (see (d)) spins inside `Present()`** and overrides sync interval and `DO_NOT_WAIT`.
9. **`GetThreadTimes` is tick-sampled.** It read 0 % for a lightly loaded thread at 120 Hz. Use `QueryThreadCycleTime` for per-thread CPU.
10. **Changing the FFT rate needs a rebased row clock** (`rowsF = base + (t - tBase) * rate`). The naive `t * rate` jumps, then freezes the waterfall for a long time. That bug was caught by a visible step in a screenshot.
11. **Unpackaged works with no bootstrapper code** when `WindowsAppSDKSelfContained=true` (plus `WindowsPackageType=None` and a `RuntimeIdentifier`).

## Files, build, run

- `build.ps1` builds both parts: CMake (VS generator) for the DLL, then `dotnet build` for the app, which copies `spike_render.dll` next to the exe.
- `run.ps1` launches interactively. `run.ps1 -Measure` runs the automated checks (about 60-70 s), writes `findings/metrics.json` and the PNGs, and exits.
- Experiment knobs, read once at attach: `SPIKE_ADAPTER=<n>` (DXGI adapter index), `SPIKE_BUFFERS=2..4`, `SPIKE_LATENCY=1..3`, `SPIKE_PRESENT_SYNC=0..4`, `SPIKE_PRESENT_DNW=1`, `SPIKE_SELF_CAP_HZ=<hz>`. Set `SPIKE_ONLY=ad` to run only the (a)/(d) windows plus the HWND comparison.
- `findings/`: `metrics.json` (the run these numbers come from), `palette_*.png`, `flyout_over_panel.png`, `tooltip_popup_window.png`. `findings/debug/` (raw grabs) is gitignored.
