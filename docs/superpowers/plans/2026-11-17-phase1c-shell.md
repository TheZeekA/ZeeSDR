<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# ZeeSDR Phase 1c: WinUI 3 Shell and Settings UI Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Ship `ZeeSDR.exe`, a C# WinUI 3 shell that hosts the D3D11 waterfall, drives the engine through its C ABI, and generates every settings control from the engine's descriptors. It includes Simple/Advanced, pinning, a Ctrl+K command palette and a one-click SDR++ import. A beginner with an RTL-SDR whose WinUSB driver is already installed can start the app, press Start and hear FM without touching an advanced setting.

**Architecture:** Three C# projects under `app/src/`.
- `ZeeSDR.Shell` (`net10.0`, no WinUI) holds the logic and the view-models. It contains schema parsing, the settings catalog, tier filtering, section and control-kind mapping, the command palette, the SDR++ import, app storage and every view-model (CommunityToolkit.Mvvm). It sees the engine and the renderer only through the `IEngineClient` and `IWaterfall` interfaces, so it is unit-tested with fakes.
- `ZeeSDR.Native` (`net10.0`, Windows-only) is the interop layer. It has `LibraryImport` declarations for `zse_*` and `zsr_*`, one dedicated engine worker thread that makes every `zse_*` call, `UnmanagedCallersOnly` callbacks, a batching event pump to the UI thread, and the renderer host. It is tested against the real `zeesdr_core.dll` (File source) and `zeesdr_render.dll` (offscreen, WARP).
- `ZeeSDR.App` (`net10.0-windows10.0.26100.0`, WinUI 3, unpackaged, self-contained Windows App SDK) holds the XAML. It has the window, the custom title-bar toolbar, the side panel, the SettingsRenderer templates, the waterfall `SwapChainPanel` host, the status bar, the palette overlay and the import dialog. It is tested by a built-in `--self-test` mode and by FlaUI UI smoke tests.

**Tech Stack:** .NET SDK 10.0.404 (C# 14), Windows App SDK 1.8 (`Microsoft.WindowsAppSDK.WinUI` 1.8.260803003, unpackaged, self-contained), CommunityToolkit.Mvvm 8.4.2, System.Text.Json (source-generated contexts), MSTest 4.5.3 (VSTest runner), Microsoft.Extensions.TimeProvider.Testing 10.11.0, FlaUI.UIA3 4.0.0. The native side is unchanged: `zeesdr_core.dll` ABI v2 and `zeesdr_render.dll` ABI v1, from the CMake superbuild.

**Spec:** `docs/superpowers/specs/2026-11-15-zeesdr-design.md`. Binding: §5.3 (shell), §6.1 (descriptor), §6.4 (Simple/Advanced, pinning), §3 (constraints), §10 (brand), §11 (layout), §12 (testing). §6.2, §6.5 and §6.6 are 1d, but 1c carries what they need (see "Hooks for 1d"). Inputs:
- `docs/superpowers/phase1a-handoff.md` ("Notes for later phases → 1c")
- `docs/superpowers/phase1b-handoff.md` ("Notes for 1c", struct table)
- `engine/zeesdr/abi/zeesdr_engine.h`
- `render/include/zeesdr_render.h`
- `tools/zeesdr-waterfall-demo/engine_bridge.cpp` (the reference host wiring that `EngineHost` + `RendererHost` re-implement)
- `spikes/swapchain/FINDINGS.md` (pitfalls 1–11, R7)

**Pre-flight rulings applied:** R1–R40 (all accepted; scan `.superpowers/sdd/2026-11-17-phase1c-shell/preflight.md`). Each fix is written into the affected task's own text, so implementers never need the scan. Contested rulings: none.

## Global Constraints

- Every new source file starts with `// SPDX-License-Identifier: GPL-3.0-or-later` (C#), `<!-- SPDX-License-Identifier: GPL-3.0-or-later -->` (XAML, csproj, props, runsettings, Markdown) or `# SPDX-License-Identifier: GPL-3.0-or-later` (PowerShell, YAML). JSON fixtures can't carry comments.
- **Platform:** Windows 10 1809 (build 17763)+, x64. App TFM is `net10.0-windows10.0.26100.0` with `TargetPlatformMinVersion` `10.0.17763.0`. `ZeeSDR.Shell` and `ZeeSDR.Native` are `net10.0`, and Native is marked `[assembly: SupportedOSPlatform("windows")]`. Test TFMs: `ZeeSDR.Shell.Tests` is `net10.0`; `ZeeSDR.Native.Tests` and `ZeeSDR.App.Tests` are `net10.0-windows10.0.26100.0` (FlaUI needs `-windows`, and it avoids CA1416). Every test csproj links the shared helpers with `<Compile Include="..\Shared\*.cs" LinkBase="Shared" />`. `app/global.json` pins SDK `10.0.404` with `rollForward: latestFeature`.
- **Windows App SDK from NuGet only. Nothing needs admin or UAC.** Use `WindowsPackageType=None`, `WindowsAppSDKSelfContained=true`, `EnableMsixTooling=false`, `RuntimeIdentifier=win-x64`, and no bootstrapper code (spike pitfall 11). Reference the **component** package `Microsoft.WindowsAppSDK.WinUI` `1.8.260803003`, not the metapackage. The build output must not contain `DirectML.dll`, `onnxruntime.dll` or `Microsoft.Windows.AI.*` (spike R7; test `AppOutput.NoAiPayload`).
- Package versions live only in `app/Directory.Packages.props` (central package management): `Microsoft.WindowsAppSDK.WinUI` 1.8.260803003, `CommunityToolkit.Mvvm` 8.4.2, `MSTest` 4.5.3, `Microsoft.Extensions.TimeProvider.Testing` 10.11.0, `FlaUI.UIA3` 4.0.0. Any other package is out of scope.
- **The engine and renderer are not modified.** `zse_abi_version()` must return `2` and `zsr_abi_version()` must return `1`. The app checks both at startup and shows the startup error page on a mismatch. Every existing CTest stays green.
- **Threading (1a/1b handoffs, verbatim rules):**
  - Never call `zse_*` on the UI thread or from a renderer callback. Every `zse_*` call runs on the one `EngineWorker` thread, including `zse_init`, `zse_stop` and `zse_shutdown`, so the RtAudio COM objects are created and destroyed on one thread (1b item 17). Exemptions: `zse_set_event_callback` and `zse_abi_version`. The header allows them on any thread, and they are outside the API mutex. They bypass the worker's `Call` helper. The `null` callback set runs on the shutdown thread (Task 3). `zse_fft_attach` (no API lock) is also allowed in the dispatcher-thread tap.
  - The worker thread is created with `ApartmentState.MTA`.
  - `zse_set_event_callback` is called before `zse_init`, and with `null` after `zse_shutdown`.
  - Callback `owner`/`payload` strings are copied (`Marshal.PtrToStringUTF8`) before the callback returns.
  - Callbacks never throw and never wait on the UI thread.
  - `zsr_create`, `zsr_destroy` and `zsr_recover` run on the UI thread. `zsr_snapshot_png` runs off it.
  - `zse_last_error` and `zsr_last_error` are imported returning `nint` and read with `Marshal.PtrToStringUTF8`, never as `string`.
  - No finalizer ever calls a native destroy.
- **Owner names:** source events (`SOURCE_STARTED`, `SOURCE_STOPPED`, `DEVICE_LOST`, `OVERLOAD`), `zse_list_sources` and `zse_select_source` use the bare name (`RTL-SDR`). Settings and telemetry use `source.<name>`. A `DEVICE_LOST` whose owner starts with `sink.` is an audio-output problem, never a lost source.
- Do not expose enable/disable for source or sink instances (1a note). Only radio instances may be enabled or disabled, and 1c exposes none.
- **Brand (§10), exact:** Night `#0B1020`, Deep `#141B33`, Signal cyan `#22D3EE`, Violet `#8B5CF6`, Magenta `#F472B6`, Warm white `#FFF7ED`. Fonts are `Segoe UI Variable` for the UI and `Cascadia Mono, Consolas` for frequencies and numbers. The About text includes "Built on SDR++ by Alexandre Rouma and contributors."
- **Storage:**
  - Shell files live under `%APPDATA%\ZeeSDR\` (§5.3). The engine's config dir is `%APPDATA%\ZeeSDR\engine\`, and its modules dir is `<exe dir>\modules\`.
  - Shell settings go in `%APPDATA%\ZeeSDR\shell.json`, and bookmarks in `%APPDATA%\ZeeSDR\bookmarks.json`.
  - Imported palettes go in `%APPDATA%\ZeeSDR\palettes\` and imported band plans in `%APPDATA%\ZeeSDR\bandplans\`.
  - Logs go to `%LOCALAPPDATA%\ZeeSDR\logs\zeesdr-YYYYMMDD.log`; the newest 7 are kept.
  - `--config-root <dir>` replaces `%APPDATA%\ZeeSDR` (tests, portable use). Logs then go to `<dir>\logs`.
- **Security (§6.5):** an SDR++ import never sets a `file`-type setting (for example `source.File/path`). It never reads or sets the config keys `modules`, `modulesDirectory` or `resourcesDirectory` as values, and it never follows a UNC, device or absolute `resourcesDirectory`. The shell treats JSON from disk as untrusted: at most 4 MiB per file, `JsonDocumentOptions.MaxDepth = 64`, at most 4096 bookmarks and 2048 bands, finite numbers only.
- **Product rules (§1):**
  - A control hidden by `visible == false` or by the tier is `Visibility.Collapsed`, never disabled.
  - Only the selected source's settings are shown.
  - A section with no shown setting is hidden.
  - UI copy is plain language. A setting's text comes from its descriptor.
- **Tests:**
  - Every test method has `[Timeout(ms, CooperativeCancellation = true)]`. The values are maxima, and stricter is allowed: Shell tests at most 10 000, Native tests at most 60 000, App tests at most 180 000. Tests that launch `ZeeSDR.exe` use 180 000, and pure file checks use 30 000.
  - Every `Bounded`/async wait receives `TestContext.CancellationToken`. `app/tests/zeesdr.runsettings` sets `MSTest/TestTimeout` 30 000, `MSTest/AssemblyInitializeTimeout` 90 000, `MSTest/AssemblyCleanupTimeout` 60 000 and `RunConfiguration/TestSessionTimeout` 1 800 000.
  - A cooperative timeout can't stop a test blocked in native code, so the `Bounded` helpers are the real guard.
  - An MSTest analyzer that fires on this pattern is configured in `app/.editorconfig`, never with a blanket `NoWarn`.
  - `scripts/test-app.ps1` always passes `--blame-hang-timeout 5m --blame-hang-dump-type mini`.
  - Any wait inside a test uses the `Bounded` helpers (`app/tests/Shared/Bounded.cs`) with an explicit timeout below the test's, so a hang fails instead of blocking.
  - Every test that starts `ZeeSDR.exe` kills the child in `finally` if it is still running.
  - Tests never play sound. The Native `EngineFixture` sets `core/stream.Radio.sink` to `"None"`, and app launches in tests pass the test-only `--mute` flag.
  - Native and App test assemblies are `[assembly: DoNotParallelize]`.
  - Tests never need hardware or a GPU (WARP). Hardware checks are marked **[HW]** and batched for the owner.
- A test named in this plan without listed assertions still needs at least one assertion that fails if the named behaviour is removed.
- **Build:** run from a shell that has run `. scripts/devshell.ps1` (PowerShell 5.1, no `&&`).
  - Native: `cmake --preset all-x64-debug`, then `cmake --build build/all-x64-debug`.
  - App: `scripts/build-app.ps1 -Configuration Debug` (`dotnet build app/ZeeSDR.sln -c Debug -p:Platform=x64`), then `scripts/test-app.ps1 -Configuration Debug [-Filter <expr>]`.
  - The app copies native binaries from `build/all-x64-<config>/bin`.
- C# builds with `<Nullable>enable</Nullable>`, `<TreatWarningsAsErrors>true</TreatWarningsAsErrors>`, `<AnalysisLevel>latest-recommended</AnalysisLevel>` and `<AllowUnsafeBlocks>true</AllowUnsafeBlocks>` (Native only). JSON uses System.Text.Json with source-generated contexts and no reflection-based serialisation.
- One developer with Claude: the tasks are strictly sequential.

## Review Focus

1. **A slow or blocking engine call while the user keeps clicking.** For example, an RTL-SDR start that takes 3 s, or a source switch while the dongle is busy. The UI must never freeze. Start shows "Starting…" and ignores repeat clicks. A source switch shows progress. Commands issued meanwhile are queued, not lost or reordered. A job running past 15 s puts "The radio engine is busy…" in the status bar. Tests: Task 9 `MainViewModel.SlowStartKeepsUiResponsiveAndIgnoresRepeats`, Task 3 `EngineWorker.LongJobRaisesBusy`.
2. **The RTL-SDR unplugged mid-run, then plugged back in.** The user expects:
   - a clear "disconnected" message,
   - the Start button back to ▶,
   - no stale signal readouts,
   - Start working again after replugging.

   An audio-output `DEVICE_LOST` must not be mistaken for this. Tests: Task 9 `MainViewModel.DeviceLostShowsNotificationAndStops`, `MainViewModel.SinkDeviceLostIsInformationalOnly`, `MainViewModel.StartAfterDeviceLostClearsNotification`.
3. **Event floods.** Telemetry runs at 10 Hz per key, a gain-slider drag generates `SETTING_CHANGED` storms, and `EVENTS_DROPPED` arrives after a stall. The UI thread must stay responsive (events are batched, one dispatcher post at a time), and dropped events trigger a full resync. Tests: Task 3 `EventPump.FloodIsBatched`, Task 5 `SettingsSync.EventsDroppedResyncsEverything`, Task 8 `SettingViewModel.EchoesDuringDragDoNotMoveTheSlider`.
4. **A hostile or broken SDR++ folder.** Examples: a 50 MB `config.json`, nesting 10 000 deep, wrong-typed values, a `File` path, a `modules` list, a UNC `resourcesDirectory`, missing files. The import continues with per-item warnings, applies nothing forbidden and never crashes. Tests: Task 11 `SdrppImporter.HostileFolderYieldsWarningsOnly`, `SdrppImporter.NeverCarriesFileSettingsOrModules`.
5. **A non-ASCII user profile path** (for example `C:\Users\Zoë\AppData\Roaming\ZeeSDR`) for the engine config dir, the shell files, an imported SDR++ folder and the snapshot path. Everything must round-trip as UTF-8. Tests: Task 3 `EngineHost.NonAsciiConfigDirWorks`, Task 7 `AppSettingsStore.NonAsciiRootRoundTrips`, Task 11 `SdrppImporter.NonAsciiFolderParses`.

## Planner's calls (decisions made without asking; cost if wrong in brackets)

- **P1 Packaging: unpackaged + self-contained Windows App SDK**, with no bootstrapper and no runtime installer. Reasons:
  - The 1e installer is Inno Setup, unsigned and per-user. A framework-dependent app would need the Windows App Runtime MSIX installed first, which needs `Add-AppxPackage`/deployment rights, may be blocked by policy and is a second failure point for beginners.
  - Self-contained copies the runtime next to the exe, so the Inno script is a plain file copy and the portable zip works.
  - The spike proved this configuration (1.8, `WindowsAppSDKSelfContained=true`, no bootstrapper).

  The size cost of the metapackage (140 MB, R7) is avoided by referencing only `Microsoft.WindowsAppSDK.WinUI`, which pulls Foundation, InteractiveExperiences and Base. [If the component package alone fails to launch self-contained, add `Microsoft.WindowsAppSDK.Runtime` 1.8.260921001. If that still fails, use the metapackage 1.8.260921001 plus a `RemoveAiPayload` MSBuild target that deletes the AI/ML files after build. Task 1 decides by running the app.]
- **P2 Projects:** `app/ZeeSDR.sln` with
  - `src/ZeeSDR.Shell` (logic + view-models, `net10.0`)
  - `src/ZeeSDR.Native` (interop, `net10.0`)
  - `src/ZeeSDR.App` (WinUI exe, `AssemblyName` `ZeeSDR`)
  - `tests/ZeeSDR.Shell.Tests`
  - `tests/ZeeSDR.Native.Tests`
  - `tests/ZeeSDR.App.Tests`
  - `tests/Shared` (linked source files: `Bounded.cs`, `IqWavWriter.cs`, `TestPaths.cs`)

  Native references Shell, because it implements `IEngineClient`/`IWaterfall`. App references both. View-models sit in a non-WinUI assembly, so ~80 % of the shell is tested without a window. [A view-model that needs a WinUI type must go through an interface.]
- **P3 MVVM:** CommunityToolkit.Mvvm 8.4.2 with `[ObservableProperty]` partial properties and `[RelayCommand]`. There is no DI container: one composition root (`ShellComposition.Create`) builds the graph in `App.OnLaunched`. XAML binds with `x:Bind`. View-models are thread-affine to the UI thread, and every engine event reaches them through `IUiDispatcher`. [A container can be added later without touching view-models.]
- **P4 Interop:**
  - `LibraryImport` (source-generated) for every export, with `StringMarshalling.Utf8` for inputs and `nint` for `*_last_error`.
  - JSON results use the `(byte* buf, nuint cap, out nuint needed)` loop (initial 4096 bytes, up to 8 tries, as the demo's `fetchJson`).
  - Callbacks are `static` `[UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]` methods passed as `delegate* unmanaged[Cdecl]`, so there is no delegate to keep alive. `user` is a `GCHandle` to the host object, freed only after the native side guarantees no further call (`zse_set_event_callback(null)` returned; `zsr_destroy` returned).
  - The engine is a process singleton (`zse_init` succeeds once per process), so it is a plain `EngineHost` class, not a handle.
  - The renderer is a `RendererHost : IDisposable` with no finalizer that records its creating thread. `Dispose` from another thread throws `InvalidOperationException`. No `SafeHandle`, because its release can run on the finalizer thread, where `zsr_destroy` is refused.

  [Leaks if the app forgets `Dispose`; the process is exiting then anyway.]
- **P5 One worker thread** (`EngineWorker`, MTA) runs every `zse_*` call in FIFO order. Two kinds of job are coalesced: the latest `VIEW` (as the demo) and the latest pending `SetValue` per `(owner, key)` (slider drags). A job running longer than 15 s raises `Busy` (status bar text). `Stop()` waits up to 20 s for the worker to drain and run `zse_stop` + `zse_shutdown`, then gives up and logs. `EngineHost.ShutdownAsync` runs this blocking join on its own thread, never the caller's.

On a timeout the app does the following, rather than freeing objects a stuck native call may still use:
- logs "engine did not stop within 20 s" and flushes the log
- skips `RendererHost.Dispose`
- calls `TerminateProcess(GetCurrentProcess(), 4)` (`--self-test` uses exit code 3), as the 1b demo does

It does not use `Environment.Exit`: DLL detach could hang behind the held API mutex, and exit code 0 would hide the failure. [A stuck engine call means exiting without a clean config save.]
- **P6 Event pump:** the engine callback copies the strings, runs the synchronous *taps* on the dispatcher thread, then enqueues to `EventPump`.
  - Taps are the renderer forwarding of `FFT_RING_CHANGED`, `VIEW_CHANGED`, `FREQUENCY_CHANGED`, `VFO_CHANGED`, `SAMPLE_RATE_CHANGED` and the VFO mode labels. `zsr_*` setters only latch, so the waterfall never waits for the UI thread (as the demo).
  - `AddTap` returns an `IDisposable` registration. Taps run under a tap lock, and disposing the registration takes that lock, so no tap is mid-call once it returns. `RendererHost.Dispose` removes its taps before `zsr_destroy`, so a freed renderer is never called.
  - `EventPump` keeps at most one outstanding `IUiDispatcher.Post`. The UI drains up to 512 events per post and re-posts if more remain.
  - `TELEMETRY` events are coalesced in the pump: only the latest value per `(owner, key)` is kept.
- **P7 Settings model:**
  - The catalog keeps descriptors per owner, values and telemetry separately.
  - `visible` comes from the engine (1a ruling: engine-evaluated `visibleWhen`), updated in place by `VISIBILITY_CHANGED`.
  - The tier filter is in the shell: shown = `visible && (tier == Advanced || descriptor.Tier == Simple || pinned)`.
  - `SCHEMA_CHANGED` refetches that owner. `MODULES_CHANGED` and `EVENTS_DROPPED` resync everything (owners, schemas, telemetry, modules, VFOs, source state).
- **P8 Source of truth for Simple/Advanced is the engine's `core/ui.tier`**, because `@tier` in `visibleWhen` reads it and the engine saves it. The toolbar's `Simple | Advanced` control sets it through the worker and updates optimistically.
- **P9 Sections** (`SectionMapper`, rules in Task 6): Radio, Source, Audio, Display, Bookmarks, General, then one section per unknown owner, titled with the owner name. Phase 3 modules therefore appear without shell changes. The toolbar owns `Radio/mode`, `core/ui.tier` and the source choice, so these never appear in the panel. `core/stream.<inst>.volume` duplicates `<inst>/volume`, which the radio already mirrors, so only the radio's is shown. `signalDbfs`, `snrDb` and `overloadFraction` are shown in the status bar, not the panel. Sections can be collapsed and reordered by drag, and both are persisted. **Detaching a panel into a floating window is deferred to Phase 5** (see Spec issues). [A Phase 5 change to the panel host only.]
- **P10 Control mapping** (`ControlKindMapper`, Task 6):
  - `readOnly` → Readout; `bool` → ToggleSwitch.
  - `enum` → segmented `RadioButtons` when there are 1–3 options and every label is at most 12 characters, else `ComboBox`. Zero options → ComboBox with an empty-state message.
  - `frequency` → `FrequencyBox`; `int` → NumberBox.
  - `float` → Percent slider when `min == 0`, `max == 1` and `unit == ""`; Slider when `min < max`; else NumberBox.
  - `string` → TextBox; `file` → path + Browse; `action` → Button; `color` → swatch button + `ColorPicker` flyout.
  - An unknown type → no control, and a log line.
- **P11 Display settings are app-owned descriptors** (owner `app.display`, Task 6). They have the same shape as engine descriptors, with help texts, so the SettingsRenderer, the tier filter, pinning and the palette treat them identically. Their values live in `shell.json` and go to `zsr_set_display`. Visibility is computed in C# (for example `minDb`/`maxDb` only while `autoLevels` is off). Simple shows only palette and auto-levels (§6.4). `bandPlan` and `theme` are advanced-tier, and the owner can pin them.

`MainViewModel.InitializeAsync` inserts the `app.display` owner into the catalog and rebuilds it when the palette or band-plan names change. `SettingsSync` never touches owners whose name starts with `app.`.
- **P12 Pins** are stored in `shell.json` as `[{"owner","key"}]` and survive the owner being absent (for example a pinned RTL-SDR setting while File is selected). Only advanced-tier, non-readOnly settings can be pinned. The pin toggle appears on each row in Advanced. In Simple a pinned row shows a filled pin that unpins it.
- **P13 Command palette** (Ctrl+K and the ⌕ button): a centred overlay with a search box and results list. Sources, in result order on ties:
  - a parsed frequency ("Tune to 100.300 MHz")
  - modes ("Mode: WFM")
  - settings, including advanced ones, labelled "Advanced", and enum options ("Gain mode: Automatic")
  - actions
  - bookmarks
  - bands of the active band plan, with type synonyms (aviation → "airband aircraft")

  Settings hidden by `visible == false` are excluded (product rule 2). Choosing an advanced setting while in Simple reveals it with an inline "Pin to Simple" / "Show Advanced" choice. Matching is an in-house fuzzy subsequence scorer (Task 10), with no dependency.
- **P14 SDR++ import reads a user-picked SDR++ folder.** SDR++ on Windows keeps its config in its own folder (`root = "."`), so there is no fixed location. The import builds an `ImportPlan` preview from:
  - `config.json`
  - `radio_config.json`
  - `rtl_sdr_config.json`
  - `audio_sink_config.json`
  - `frequency_manager_config.json`
  - `<root>/res/bandplans/*.json`
  - `<root>/res/colormaps/*.json`

  The plan has settings ops, bookmarks, band plans, palettes and display changes, each with a checkbox. It is applied through `zse_set_value` on the worker, so the engine validates every value. Per-demodulator radio settings are applied by switching `Radio/mode` to each demodulator in turn and then back to the selected one, because radio settings apply to the current mode. Mapping tables are in Task 11. [About 8 mode switches of about 100 ms at import time.]
- **P15 Storage:** the engine config goes in a subfolder (`%APPDATA%\ZeeSDR\engine\`), so its `*_config.json` files don't mix with the shell's.
  - `shell.json` is versioned (`"version": 1`), unknown top-level keys are kept (`[JsonExtensionData]`), and writes are atomic (temp file + `File.Move(overwrite: true)`) and debounced (500 ms).
  - A corrupt file is renamed `shell.json.corrupt-YYYYMMDD-HHMMSS` (newest 3 kept, as the engine) and defaults are used.
  - Save failures are logged and reported once in the status bar, never thrown.
- **P16 Error and device-lost UX:**
  - **Notifications:** keyed `InfoBar`s (one per id, newest replaces) overlaid at the top of the waterfall, at most 3 shown:
    - `device-lost` (Warning, "Start again")
    - `start-failed` (Error, engine message, "Try again")
    - `audio-output` (Informational, "Audio settings")
    - `render-device` (Warning, "Retry")
    - `engine-error` (Error)
    - `import-result` (Success/Warning)
  - **Setting errors:** shown inline under the control, and the value reverts to the engine's.
  - **LOG events:** `error` goes to the status bar for 8 s plus the log file; `warning` goes to the log file only.
  - **Startup failures** (DLL missing, ABI mismatch, `zse_init` error) show a full-window `StartupErrorPage` with the message, "Open log folder" and "Quit".
  - **Renderer `DEVICE_LOST`:** `zsr_recover` on the UI thread, retried after 1, 2 and 4 s. After that, the `render-device` notification.
- **P17 Single instance:** custom `Program.Main` (`DISABLE_XAML_GENERATED_MAIN`) with `AppInstance.FindOrRegisterForKey("ZeeSDR-" + hash(configRoot))`. A second launch with the same config root redirects its activation and exits, and the first brings its window to the front. Tests use distinct config roots, so they never collide.
- **P18 Testing:**
  - MSTest 4.5.3 on the VSTest runner. It has per-method `[Timeout]`, a runsettings default and `--blame-hang-timeout` as a process-level backstop.
  - Native tests share one engine per test process (`[AssemblyInitialize]`).
  - UI coverage comes from two layers:
    - `ZeeSDR.exe --self-test <seconds> --self-test-out <file>`: an in-process scenario runner that exercises startup, the renderer, tuning, settings, the palette, import and shutdown. It is robust on CI.
    - FlaUI UIA tests that click real controls by `AutomationId`.
  - Both run in CI on `windows-2025`.

  [If the hosted runner has no interactive desktop, the FlaUI tests go `Inconclusive` with the reason "no interactive desktop". That is the only allowed skip. The self-test still gates.]
- **P19 CI:** extend `.github/workflows/engine.yml`, keeping one runner and one native build. After the superbuild "Test" step it runs `actions/setup-dotnet` (pinned `26b0ec14cb23fa6904739307f278c14f94c95bf1`, v5, `global-json-file: app/global.json`), caches `~/.nuget/packages` keyed on `app/Directory.Packages.props`, then runs `scripts/build-app.ps1 -Configuration Release -NoNative` and `scripts/test-app.ps1 -Configuration Release`. `timeout-minutes` goes from 90 to 120.
- **P20 Frequency text:**
  - **Input** (`FrequencyText.TryParse`):
    - Accepted suffixes are `Hz`, `k`/`kHz`, `M`/`MHz`, `G`/`GHz` (case-insensitive).
    - Spaces, `_`, `'` and U+2009/U+202F are ignored.
    - `,` is a decimal separator only when it is the sole separator, otherwise a thousands separator.
    - A bare number below 10 000 is MHz, otherwise Hz.
  - **Display** in the toolbar: always MHz with 6 decimals, grouped `100.300 000 MHz`. The group separator and the space before the unit are both U+0020. Short form: `100.3 MHz`, `12.5 kHz`, `150 kHz`.
  - Negative numbers use U+2212 in UI text.
- **P21 Sliders:** every local change calls `SetValueCoalesced`. The worker keeps only the latest pending value per setting, which bounds the engine load, so there is no separate time throttle. Engine echoes for that setting are applied to `EngineValue` but not to the displayed value while the user is editing and for 300 ms after the last local change. The display then snaps to the engine value. A failed set reverts the display and shows the error.
- **P22 Theme:** follow Windows by default, with an advanced-tier override in Display (`app.display/theme`: System, Dark, Light).
  - Accent: Signal cyan `#22D3EE` in dark, `#0E7490` in light (contrast 5.4:1 on white).
  - Mica backdrop. The waterfall area stays Night in both themes (1b P21).
  - The renderer's `theme` follows `ActualTheme`. Bloom is cleared while `PowerManager.PowerSourceKind == DC` (1b P17).
- **P23 `DeferredWaterfall`** (R2, Task 9): the view-models need an `IWaterfall` before a `SwapChainPanel` exists, so `ShellComposition` owns a `DeferredWaterfall : IWaterfall` proxy.
  - It keeps the latest display, bookmarks, band plan and imported palettes.
  - `Attach(real)` replays them: palettes first, then display, bookmarks and band plan.
  - `WaterfallView.Loaded` creates the `RendererHost` only after the composition's startup task has finished, then runs `SyncFromEngineAsync`, then calls `Attach`.

  [One small class.]
- **P24 Imported palettes persist** (R15): at startup the composition loads `PalettesDir\*.json` (at most 32 files of at most 4 MiB, the renderer's cap) into `DeferredWaterfall`, which re-imports them on every attach before applying the display. Otherwise a restart would fall back to Aurora.
- **P25 Timers post to the UI thread** (R8): every component that owns a `TimeProvider` timer takes an `IUiDispatcher` and posts the callback body. This covers `SettingViewModel` (echo window), `StatusBarViewModel` (message expiry, CPU sampling) and `AppSettingsStore` (debounced save; it serialises a snapshot taken on the UI thread and writes the file on the thread pool). View-models are never touched off the UI thread.
- **P26 Untrusted local state is clamped** (R40): on load, `AppSettingsStore` clamps every numeric `DisplayPrefs` field to its descriptor range (non-finite → default), `SidePanelWidth` to 240–520, and the window placement to a visible display area. One bad value can't make `zsr_set_display` refuse the whole struct.
- **P27 Import file safety** (R33–R35):
  - Imported file names are sanitised to `[A-Za-z0-9 _.-]` (at most 64 characters), with dots and spaces trimmed. Empty names and reserved DOS stems (CON, PRN, AUX, NUL, COM1–9, LPT1–9, any case, with or without an extension) get a `_` prefix. `Path.GetFullPath(target)` must stay inside the target directory.
  - Reading skips any file or directory with `FileAttributes.ReparsePoint` and warns "skipped a link".
  - It reads at most 256 band-plan files and 64 colormap files.
  - `Read` runs in `Task.Run`, never on the UI thread.

## Spec issues found (for the owner)

- §5.3 "panels … can be detached into floating windows": deferred to Phase 5 polish. 1c delivers collapse and reorder (P9).
- §6.1 "Help strings live in resource files (.resw) keyed by setting id": 1c shows the engine's English strings through `SettingHelp`. A `.resw` lookup layer belongs with Phase 5 localisation.
- §6.4 Simple lists "What are you listening to?" (1d) and "record" (recorder, Phase 3). 1c leaves a toolbar slot for the preset picker and no recorder.
- §5.3 "Import from SDR++ … band plans": 1c ships SDR++'s band plans (copied from `engine/sdrpp/root/res/bandplans/` at build time) and imports user-added ones. The band-plan hover hints (1b P16 `"hint"`) have no data source until Phase 3.
- §12 "WinAppDriver/FlaUI": FlaUI (WinAppDriver is unmaintained), plus an in-process self-test (P18).
- §6.4 Advanced lists "decimation, IQ correction, DC blocking" (and §8 puts invert IQ in Phase 1). The engine exposes no such core settings yet (only `fft.*`, `tuning.mode`, `ui.tier` and `stream.*`), so 1c can't show them. This needs an engine task before 1e, and the handoff records it under "Notes for later phases".
- §10 exe icon: there is no `ApplicationIcon` until the 1e ICO exports. In 1c the title-bar glyph is the only brand mark.

## Hooks for 1d (what 1c must carry, not render)

- `SettingDescriptor.Help` (`Short`, `Detail`, `Effect`, `WhenToChange`) and `SettingOption.Help` reach `SettingViewModel.Help` / `OptionViewModel.Help`, unchanged.
- `SettingRow` contains an empty `ContentPresenter x:Name="HelpSlot"` right of the label. It handles `F1` by calling `IHelpPresenter.Show(SettingViewModel, FrameworkElement anchor)`, where `ShellServices.HelpPresenter` is `null` in 1c. `AutomationProperties.HelpText` is set to `Help.Short` (accessibility, not a tooltip).
- `StatusBarViewModel.PostMessage(string text, StatusPriority priority, TimeSpan? duration)` is the coaching slot. `MainViewModel` raises `SourceStarted`, `SourceStopped(string reason)`, `OverloadChanged(bool)` and `TelemetryUpdated(SettingId, JsonElement)` as C# events for the 1d coach.
- A `ContentPresenter x:Name="PresetSlot"` sits in the toolbar between the mode picker and the tier toggle, empty in 1c.
- `AppSettings.FirstRunCompleted` (default `false`, untouched in 1c) and `AppSettings.TipsSeen` (`string[]`, empty) are persisted for 1d.
- Stable `AutomationId`s on the waterfall, frequency box, mode picker, start button and gain row (`AutomationIds.cs`), so TeachingTips can target them.
- `NotificationCenter.Show(ShellNotification)` accepts actions, so 1d's driver wizard can be offered from `start-failed`.

---

## Shared contracts (`ZeeSDR.Shell`)

Tasks implement these exactly. Each task's Interfaces block names the ones it adds. Bodies are the implementer's.

```csharp
namespace ZeeSDR.Shell.Engine;
public interface IUiDispatcher { bool HasThreadAccess { get; } bool Post(Action action); }
public enum EngineStatus { Ok = 0, NotInitialized, AlreadyInitialized, NotFound, InvalidArg, TypeMismatch, OutOfRange,
                           Rejected, BufferTooSmall, Device, Internal, Unavailable = 100, Timeout = 101 }
public readonly record struct EngineResult(EngineStatus Status, string Message)
{ public bool Ok => Status == EngineStatus.Ok; public static EngineResult Success => new(EngineStatus.Ok, ""); }
public readonly record struct EngineResult<T>(EngineStatus Status, string Message, T? Value)
{ public bool Ok => Status == EngineStatus.Ok; }
public enum EngineEventType { SettingChanged = 1, SchemaChanged, SourceStarted, SourceStopped, DeviceLost, Overload,
    SampleRateChanged, VfoChanged, FftRingChanged, Log, EventsDropped, Telemetry = 12, VisibilityChanged = 13,
    FrequencyChanged = 14, ViewChanged = 15, ModulesChanged = 16 }
public sealed record EngineEvent(EngineEventType Type, string Owner, string PayloadJson);

public interface IEngineClient
{
    event Action<IReadOnlyList<EngineEvent>>? EventsReceived;   // UI thread, in emission order (telemetry coalesced)
    event Action<bool>? BusyChanged;                            // UI thread; true while a job runs > 15 s
    Task<EngineResult> InitAsync(string configDir, string modulesDir);
    Task<EngineResult> ShutdownAsync(TimeSpan timeout);
    Task<EngineResult<IReadOnlyList<string>>> ListOwnersAsync();
    Task<EngineResult<string>> GetSchemaJsonAsync(string owner);
    Task<EngineResult<string>> GetValueJsonAsync(string owner, string key);
    Task<EngineResult> SetValueAsync(string owner, string key, string jsonValue);
    void SetValueCoalesced(string owner, string key, string jsonValue, Action<EngineResult> done); // done on UI thread
    Task<EngineResult> InvokeActionAsync(string owner, string key);
    Task<EngineResult<string>> ListModulesJsonAsync();
    Task<EngineResult<IReadOnlyList<string>>> ListSourcesAsync();
    Task<EngineResult<string?>> GetSelectedSourceAsync();
    Task<EngineResult> SelectSourceAsync(string name);
    Task<EngineResult> StartAsync();
    Task<EngineResult> StopAsync();
    Task<EngineResult<bool>> IsRunningAsync();
    Task<EngineResult<(double Hz, bool Locked)>> GetCenterFrequencyAsync();
    Task<EngineResult<string>> ListVfosJsonAsync();
    Task<EngineResult> TuneVfoAsync(string? vfo, double hz);
    Task<EngineResult<string>> GetTelemetryJsonAsync(string owner);
}

namespace ZeeSDR.Shell.Settings;
public enum SettingType { Bool, Int, Float, Enum, Frequency, String, File, Action, Color, Unknown }
public enum Tier { Simple, Advanced }
public readonly record struct SettingId(string Owner, string Key) { public override string ToString() => $"{Owner}/{Key}"; }
public sealed record SettingHelp(string Short, string Detail, string Effect, string WhenToChange);
public sealed record SettingOption(string Value, string Label, string Help);
public sealed record SettingDescriptor(SettingId Id, string Group, string Label, string Unit, SettingType Type,
    string RawType, double Min, double Max, double Step, IReadOnlyList<SettingOption> Options, JsonElement Default,
    Tier Tier, string VisibleWhen, SettingHelp Help, IReadOnlyList<string> Related, bool Visible, bool ReadOnly,
    IReadOnlyList<string> FileExtensions);
public enum ControlKind { Toggle, Number, Slider, Percent, Choice, Segmented, Frequency, Text, File, Action, Color,
                          Readout, Unsupported }

namespace ZeeSDR.Shell.Waterfall;
public sealed record DisplaySettings(int Palette, bool AutoLevels, float MinDb, float MaxDb, float Contrast,
    int Reduction, float Split, uint Features, float SpectrumAveraging, float PeakHoldDecayDbS, int MaxFps, int Theme);
public sealed record Bookmark(string Name, double FrequencyHz, double? BandwidthHz, string? Mode, string List);
public interface IWaterfall
{
    IReadOnlyList<string> PaletteNames { get; }          // built-ins + imported, in index order
    void ApplyDisplay(DisplaySettings s);                // validates via the renderer; logs and keeps the old on refusal
    void SetBookmarks(IReadOnlyList<Bookmark> shown);    // max 4096
    void SetBandPlan(string? bandPlanJson);              // null clears
    int ImportPalette(string json);                      // new index, or -1 (logged) on refusal
    Task<EngineResult> SnapshotAsync(string pngPath);    // off the UI thread
    void ResetView();                                    // full band: zsr_set_view(0, band, 1) + Worker.PostView(0, band)
}
// Task 9: the proxy view-models hold. Until Attach, PaletteNames = the 7 built-ins (Aurora … Cividis) + stored palettes;
// SnapshotAsync returns Unavailable and ResetView does nothing.
public sealed class DeferredWaterfall : IWaterfall
{
    public void Attach(IWaterfall real);   // replays palettes (in import order), then display, bookmarks, band plan
    public void Detach();                  // before the real renderer is disposed
    public void AddPersistedPalette(string json); // loaded at startup from PalettesDir; replayed on every Attach
    public bool IsAttached { get; }
}
```

`DisplaySettings.Features` uses the `ZSR_FEAT_*` bit values (GLOW `0x001` … CROSSHAIR `0x200`). The defaults equal `zsr_display_defaults`: palette 0, auto-levels on, −110/−30 dB, contrast 1, PEAK, split 0.3, features `0x3E7` (GLOW|FILL|PEAK_HOLD|TIME_TICKS|VIGNETTE|BAND_STRIP|BOOKMARKS|CROSSHAIR), averaging 0.3, decay 10 dB/s, max_fps 0, theme DARK.

## File Structure

```
app/
  ZeeSDR.sln  global.json  Directory.Build.props  Directory.Packages.props  NativeBinaries.targets      CREATE (T1)
  src/ZeeSDR.Shell/      ZeeSDR.Shell.csproj
     Engine/      IUiDispatcher.cs EngineResult.cs EngineEvent.cs IEngineClient.cs EventPump.cs (T3)
     Settings/    SettingDescriptor.cs SchemaParser.cs SettingsCatalog.cs SettingsSync.cs ShellJsonContext.cs (T5)
                  TierFilter.cs SectionMapper.cs ControlKindMapper.cs AppDisplaySchema.cs DisplayPrefs.cs SchemaLint.cs (T6)
     Text/        ValueText.cs (T6)  FrequencyText.cs (T9)
     Storage/     AppPaths.cs AtomicFile.cs AppSettings.cs AppSettingsStore.cs BookmarkStore.cs FileLog.cs (T7)
     ViewModels/  SettingViewModel.cs OptionViewModel.cs SettingGroupViewModel.cs SectionViewModel.cs
                  SettingsPanelViewModel.cs SettingBackends.cs (T8)
                  MainViewModel.cs VfoTracker.cs StatusBarViewModel.cs NotificationCenter.cs BookmarksViewModel.cs (T9)
                  PaletteViewModel.cs (T10)  ImportViewModel.cs (T11)
     Palette/     FuzzyMatcher.cs PaletteItem.cs PaletteProvider.cs (T10)
     Import/      SdrppImporter.cs SdrppMaps.cs ImportPlan.cs ImportApplier.cs (T11)
     Waterfall/   IWaterfall.cs DisplaySettings.cs Bookmark.cs (T4)  DeferredWaterfall.cs (T9)
  src/ZeeSDR.Native/     ZeeSDR.Native.csproj
     Interop/     ZseApi.cs ZsrApi.cs ZsrStructs.cs NativeJson.cs (T2)  ProcessExit.cs (T3)
     Engine/      EngineWorker.cs EngineHost.cs EngineCallbacks.cs (T3)
     Render/      RendererHost.cs RendererCallbacks.cs DisplayMapping.cs (T4)  PointerMapping.cs (T13)
  src/ZeeSDR.App/        ZeeSDR.App.csproj app.manifest Program.cs App.xaml(.cs) CommandLine.cs AutomationIds.cs (T1, T12)
     Themes/Brand.xaml  MainWindow.xaml(.cs)  Views/StartupErrorPage.xaml(.cs) Views/StatusBar.xaml(.cs) (T12)
     Services/WinUiDispatcher.cs Services/WindowPlacement.cs Services/PowerWatcher.cs (T12) Services/FilePickerService.cs Services/ShellServices.cs (T14)
     Composition/ShellComposition.cs  SelfTest/SelfTestRunner.cs (T12; extended T13–T15)
     Controls/WaterfallView.xaml(.cs) Controls/WaterfallPanel.cs (T13)
     Controls/SettingRow.xaml(.cs) Controls/FrequencyBox.xaml(.cs) Controls/SettingTemplates.xaml
     Controls/SettingTemplateSelector.cs Views/SidePanel.xaml(.cs) (T14)
     Views/CommandPalette.xaml(.cs) Views/BookmarksSection.xaml(.cs) Views/ImportDialog.xaml(.cs) Views/AboutDialog.xaml(.cs) (T15)
  .editorconfig  tests/zeesdr.runsettings  tests/Shared/{Bounded.cs,IqWavWriter.cs,TestPaths.cs}     CREATE (T1, T3)
  tests/ZeeSDR.Shell.Tests/   *.cs  Fixtures/schema-v2.json  Fixtures/sdrpp-basic/**  Fixtures/sdrpp-hostile/**
  tests/ZeeSDR.Native.Tests/  *.cs
  tests/ZeeSDR.App.Tests/     AppOutputTests.cs SelfTestTests.cs Ui*.cs UiSession.cs
scripts/build-app.ps1  scripts/test-app.ps1                                                        CREATE (T1)
.github/workflows/engine.yml                                                                        MODIFY (T1)
README.md  docs/superpowers/phase1c-handoff.md  docs/superpowers/plans/ROADMAP.md                   MODIFY/CREATE (T16)
```

`app/NativeBinaries.targets` (imported by `ZeeSDR.App`, `ZeeSDR.Native.Tests` and `ZeeSDR.App.Tests`) does the following:
- Sets `ZeeSdrNativeBin` to `$(MSBuildThisFileDirectory)..\build\all-x64-$(Configuration.ToLowerInvariant())\bin\`, unless the property or the `ZEESDR_NATIVE_BIN` environment variable overrides it.
- Copies `$(ZeeSdrNativeBin)*.dll`, except `gtest*.dll`, next to the output, `$(ZeeSdrNativeBin)modules\*.dll` into `modules\`, and `$(MSBuildThisFileDirectory)..\engine\sdrpp\root\res\bandplans\*.json` into `bandplans\`.
- Fails the build with `error ZSDR001: native binaries not found in <path>; run cmake --build build/all-x64-<config> first` when `zeesdr_core.dll` is missing.

---

### Task 1: App scaffold, build scripts, payload trim, CI

**Files:**
- Create: `app/ZeeSDR.sln`, `app/global.json`, `app/.editorconfig`, `app/Directory.Build.props`, `app/Directory.Packages.props`, `app/NativeBinaries.targets`, `app/src/ZeeSDR.Shell/ZeeSDR.Shell.csproj`, `app/src/ZeeSDR.Native/ZeeSDR.Native.csproj`, `app/src/ZeeSDR.App/{ZeeSDR.App.csproj,app.manifest,App.xaml,App.xaml.cs,MainWindow.xaml,MainWindow.xaml.cs}`, `app/tests/zeesdr.runsettings`, `app/tests/Shared/{Bounded.cs,TestPaths.cs}`, `app/tests/ZeeSDR.Shell.Tests/ZeeSDR.Shell.Tests.csproj`, `app/tests/ZeeSDR.Native.Tests/ZeeSDR.Native.Tests.csproj`, `app/tests/ZeeSDR.App.Tests/{ZeeSDR.App.Tests.csproj,AppOutputTests.cs}`, `scripts/build-app.ps1`, `scripts/test-app.ps1`
- Modify: `.github/workflows/engine.yml`, `.gitignore` (add `app/**/TestResults/`)

**Interfaces:**
- Produces:
  - The solution and project graph (P2).
  - `Directory.Build.props`: `LangVersion latest`, `Nullable enable`, `TreatWarningsAsErrors true`, `AnalysisLevel latest-recommended`, `Platforms x64`, `PlatformTarget x64`, `ManagePackageVersionsCentrally true`.
  - `scripts/build-app.ps1 -Configuration Debug|Release [-NoNative]`. Without `-NoNative` it dot-sources `devshell.ps1`, configures `all-x64-<cfg>` if `build/all-x64-<cfg>/build.ninja` is missing and runs `cmake --build`. It then runs `dotnet build app/ZeeSDR.sln -c <cfg> -p:Platform=x64` and throws on any non-zero `$LASTEXITCODE`.
  - `scripts/test-app.ps1 -Configuration Debug|Release [-Filter <expr>]`: `dotnet test app/ZeeSDR.sln -c <cfg> -p:Platform=x64 --no-build --settings app/tests/zeesdr.runsettings --blame-hang-timeout 5m --blame-hang-dump-type mini --logger "console;verbosity=normal"`, plus `--filter <expr>` when given. It throws on failure.
  - `TestPaths.RepoRoot`, `TestPaths.AppExe` (`app/src/ZeeSDR.App/bin/x64/<cfg>/net10.0-windows10.0.26100.0/win-x64/ZeeSDR.exe`, also through `ZEESDR_APP_EXE`), `TestPaths.NewTempDir(string prefix)` (unique, deleted at assembly cleanup).
  - Test csprojs per Global Constraints: TFMs, and the `..\Shared\*.cs` link glob.
  - `Bounded.Wait(Func<bool> cond, TimeSpan timeout, string what, CancellationToken ct = default)`, `Bounded.Run<T>(Func<T> f, TimeSpan timeout, string what, CancellationToken ct = default)` and `Bounded.RunAsync<T>(Func<Task<T>>, TimeSpan, string, CancellationToken ct = default)`. Tests pass `TestContext.CancellationToken`. Each throws `AssertFailedException("timed out after <t>: <what>")` and never blocks past the timeout. `Run` executes on a dedicated background thread.
  - `MainWindow`: an empty Night window titled "ZeeSDR" with a Mica backdrop. `App.xaml` merges `XamlControlsResources` (spike pitfall 3).

- [ ] **Step 1: Write failing tests** in `AppOutputTests.cs` (`[TestClass]`; the two file checks use `[Timeout(30000, CooperativeCancellation = true)]`, and the launch test uses 180 000):
  - `AppOutput.ExeAndNativeBinariesPresent`: `File.Exists` is true for `ZeeSDR.exe`, `zeesdr_core.dll`, `zeesdr_render.dll`, `modules\radio.dll`, `modules\file_source.dll`, `modules\rtl_sdr_source.dll`, `modules\audio_sink.dll` and `bandplans\general.json`.
  - `AppOutput.NoAiPayload`: there is no file named `DirectML.dll`, `onnxruntime.dll` or `Microsoft.Windows.AI*.dll` anywhere under the exe directory, and the directory's total size is logged in MB.
  - `AppOutput.LaunchesAndShowsWindow`: `Process.Start(TestPaths.AppExe, "--config-root <temp> --adapter warp")`. Task 12 adds `--mute` once it parses arguments. Wait (`Bounded.Wait`, 60 s) for `MainWindowHandle != 0`, assert the window title contains `ZeeSDR`, then `CloseMainWindow()` and wait 30 s for exit. Exit code 0. Kill the process in `finally` if it is still running.
- [ ] **Step 2: Run** `scripts/build-app.ps1 -Configuration Debug` → FAIL (no solution).
- [ ] **Step 3: Implement** the scaffold. `ZeeSDR.App.csproj` sets:
  - `OutputType WinExe`, `UseWinUI true`, `AssemblyName ZeeSDR`, `WindowsPackageType None`, `WindowsAppSDKSelfContained true`, `EnableMsixTooling false`, `RuntimeIdentifier win-x64`, `TargetPlatformMinVersion 10.0.17763.0`, `ApplicationManifest app.manifest`.
  - The manifest declares PerMonitorV2 DPI awareness, `supportedOS` Windows 10/11 and long-path awareness.
  - `PackageReference Microsoft.WindowsAppSDK.WinUI`, and it imports `NativeBinaries.targets`.

  `CommandLine.Parse(string[])` comes in Task 12; Task 1 only tolerates the arguments.

  Add the CI steps per P19, after "Test" and before "Check no ImGui":
  - setup-dotnet
  - a NuGet cache (`actions/cache` pinned `0057852bfaa89a56745cba8c7296529d2fc39830`, key `nuget-${{ runner.os }}-${{ hashFiles('app/Directory.Packages.props','app/**/*.csproj') }}`)
  - "Build app"
  - "Test app" (env `ZSR_TEST_ADAPTER: warp`, `timeout-minutes: 45`)

  Add no artifact upload for app test results. If one is ever added, it must be `if: failure()` and `continue-on-error: true`, like the existing ones.

  **MSTest timeout canary:** before writing the real tests, add a temporary test that blocks for 60 s under `[Timeout(2000)]`, run it and record in the commit message whether it was reported within about 2 s. Then delete it. Either way, the Global Constraints pattern applies (cooperative timeout plus `Bounded`). If an MSTest analyzer flags the pattern under `TreatWarningsAsErrors`, configure that rule in `app/.editorconfig`.
- [ ] **Step 4: Run** `scripts/build-app.ps1 -Configuration Debug`, then `scripts/test-app.ps1 -Configuration Debug -Filter "FullyQualifiedName~AppOutput"` → PASS. If `NoAiPayload` fails or the app does not launch, apply P1's fallback order and record which one was needed in the commit message.
- [ ] **Step 5: Commit:** `build(app): WinUI 3 shell scaffold (unpackaged, self-contained WinUI component), build/test scripts, CI`
- [ ] **Step 6: First CI run.** Push `phase1c` (never `main`, never force) and open a draft PR to `main`. Watch it with `gh run watch`. CI must pass before Task 2. Push again after Tasks 4, 9, 13 and 15.

### Task 2: Interop declarations and struct mirrors

**Files:**
- Create: `app/src/ZeeSDR.Native/Interop/{ZseApi.cs,ZsrApi.cs,ZsrStructs.cs,NativeJson.cs}`, `app/tests/ZeeSDR.Native.Tests/{InteropLayoutTests.cs,NativeJsonTests.cs,AbiVersionTests.cs}`

**Interfaces:**
- Produces:
  - `internal static unsafe partial class ZseApi` with one `[LibraryImport("zeesdr_core")]` per export in `zeesdr_engine.h`, named exactly as the C function. The details:
    - `ZseStatus` (`int` enum, same order as `zse_status`).
    - `string` parameters use `StringMarshalling.Utf8`, and `string?` is used where NULL is meaningful (`zse_tune_vfo`'s `vfo`).
    - JSON calls take `(…, byte* buf, nuint cap, out nuint needed)`.
    - `zse_last_error` returns `nint`.
    - `zse_set_event_callback(delegate* unmanaged[Cdecl]<int, byte*, byte*, void*, void> cb, void* user)`.
    - `zse_fft_attach(out nint ring)`, `zse_is_running(out int running)`, `zse_get_center_frequency(out double hz, out int locked)`, `zse_get_view(out double offset, out double span)`, `zse_abi_version()` → `uint`.
  - `internal static unsafe partial class ZsrApi` in the same style for every `zsr_*` export in `zeesdr_render.h`: `ZsrStatus`, `zsr_create(in ZsrCreateDesc desc, out nint renderer)`, `zsr_attach_ring(nint r, nint ring)`, and `zsr_last_error` returning `nint`.
  - `ZsrStructs.cs`, all **`public`** (they appear in `RendererHost`'s public API and the App uses `ZsrConst`; only `ZseApi`/`ZsrApi` stay internal): `[StructLayout(LayoutKind.Sequential)]` mirrors `ZsrRequest` (`fixed byte Vfo[128]`), `ZsrCreateDesc` (`delegate* unmanaged[Cdecl]<ZsrRequest*, void*, void> Callback`), `ZsrDisplaySettings`, `ZsrPointerEvent`, `ZsrCursorReadout` and `ZsrStats`, plus the `ZSR_*` constants as `const` (`ZsrConst.FeatGlow = 0x001` … `ZsrConst.AdapterWarp = -2`).
  - `NativeJson.Fetch(FetchFn fn, out string json) -> int status`, with `unsafe delegate int FetchFn(byte* buf, nuint cap, out nuint needed)`. It starts at 4096 bytes, regrows to `needed + 64`, makes at most 8 attempts, returns the last status, and decodes UTF-8 up to the NUL. `NativeJson.LastZseError()` / `LastZsrError()` → `Marshal.PtrToStringUTF8(...) ?? ""`.
  - `[assembly: InternalsVisibleTo("ZeeSDR.Native.Tests")]`.

- [ ] **Step 1: Write failing tests:**

```csharp
[TestMethod, Timeout(10000)] public void StructSizesMatchHeader() {
    Assert.AreEqual(152, Marshal.SizeOf<ZsrRequest>());   Assert.AreEqual(56, Marshal.SizeOf<ZsrCreateDesc>());
    Assert.AreEqual(52, Marshal.SizeOf<ZsrDisplaySettings>()); Assert.AreEqual(48, Marshal.SizeOf<ZsrPointerEvent>());
    Assert.AreEqual(24, Marshal.SizeOf<ZsrCursorReadout>()); Assert.AreEqual(88, Marshal.SizeOf<ZsrStats>()); }
[TestMethod, Timeout(10000)] public void StructOffsetsMatchHeader() {   // every offset of the 1b handoff table
    Assert.AreEqual(24, (int)Marshal.OffsetOf<ZsrRequest>("Vfo")); Assert.AreEqual(40, (int)Marshal.OffsetOf<ZsrCreateDesc>("Callback"));
    Assert.AreEqual(48, (int)Marshal.OffsetOf<ZsrCreateDesc>("User")); Assert.AreEqual(40, (int)Marshal.OffsetOf<ZsrPointerEvent>("TimeUs"));
    Assert.AreEqual(48, (int)Marshal.OffsetOf<ZsrDisplaySettings>("Theme")); Assert.AreEqual(80, (int)Marshal.OffsetOf<ZsrStats>("HistoryWidth"));
    /* … and every other field listed in the 1b table */ }
```
  - `AbiVersion.EngineIs2` (`ZseApi.zse_abi_version() == 2u`), `AbiVersion.RendererIs1`.
  - `NativeJson.GrowsUntilFits`: a fake `FetchFn` reports `needed = 10000` until `cap >= 10000`, then writes `"[1]"` → status 0, json `"[1]"`, called exactly twice.
  - `NativeJson.GivesUpAfterEightAttempts` (always BUFFER_TOO_SMALL → status 8 after 8 calls).
  - `NativeJson.RendererLastErrorIsCopied`: `zsr_set_view(0, 0, 1, 0)` (null renderer) → `ZsrStatus.InvalidArg`, and `LastZsrError()` is non-empty and unchanged after a second, successful `zsr_abi_version()` call.
- [ ] **Step 2: Run** `scripts/test-app.ps1 -Filter "FullyQualifiedName~ZeeSDR.Native.Tests"` → FAIL (types missing).
- [ ] **Step 3: Implement.** Keep the declarations alphabetical within each header section, with a one-line `///` naming the blocking class from the header ("blocks up to seconds: worker only").
- [ ] **Step 4: Run** the same filter → PASS.
- [ ] **Step 5: Commit:** `feat(native): LibraryImport declarations for zse_*/zsr_* and pinned struct mirrors`

### Task 3: Engine worker, event pump, EngineHost

**Files:**
- Create: `app/src/ZeeSDR.Shell/Engine/{IUiDispatcher.cs,EngineResult.cs,EngineEvent.cs,IEngineClient.cs,EventPump.cs}`, `app/src/ZeeSDR.Native/Engine/{EngineWorker.cs,EngineHost.cs,EngineCallbacks.cs}`, `app/src/ZeeSDR.Native/Interop/ProcessExit.cs`, `app/tests/Shared/IqWavWriter.cs`, `app/tests/ZeeSDR.Shell.Tests/{EventPumpTests.cs,Fakes/QueueDispatcher.cs}`, `app/tests/ZeeSDR.Native.Tests/{EngineFixture.cs,EngineWorkerTests.cs,EngineHostTests.cs}`

**Interfaces:**
- Consumes: Task 2 `ZseApi`, `NativeJson`.
- Produces:
  - The `Engine` namespace of the shared contracts.
  - `EventPump(IUiDispatcher ui, Action<IReadOnlyList<EngineEvent>> deliver, int maxBatch = 512)` with `Enqueue(EngineEvent e)`, which is thread-safe and coalesces `Telemetry` by `(Owner, key from payload)`, keeping position-of-first and value-of-last.
  - `EngineWorker(string name = "ZeeSDR engine worker", TimeProvider? time = null)` (MTA background thread) with:
    - `Task<T> Invoke<T>(Func<T> job)`
    - `void PostView(double offsetHz, double spanHz)` (latest wins)
    - `void PostSetValue(string owner, string key, string json, Action<int, string> done)` (latest per key wins, `done` runs on the worker)
    - `event Action<bool>? Busy` (true once a job passes `BusyThreshold` = 15 s, false when it ends)
    - `bool Stop(Action finalJob, TimeSpan timeout)`: refuses new work, finishes the current job, runs `finalJob` on the worker, and returns false if the join timed out. It blocks, so callers run it off the UI thread.
    - `internal Action<string>? JobRanForTest`: invoked on the worker with `"view"` for each view job, `"set"` for each set job and `"job"` for others. It is test-only (`InternalsVisibleTo`).
  - `QueueDispatcher : IUiDispatcher` (Shell.Tests `Fakes/`): collects posts and runs them on `RunAll()`. Later tasks reuse it.
  - `ProcessExit.Terminate(uint code)`: P/Invoke `TerminateProcess(GetCurrentProcess(), code)`, the stuck-engine exit (P5). It never returns.
  - `EngineHost : IEngineClient`, with constructor `EngineHost(IUiDispatcher ui, TimeProvider? time = null)` and:
    - `IDisposable AddTap(Action<EngineEvent> onDispatcherThread)`: taps run synchronously on the engine dispatcher thread, before the pump, under a tap lock. They must not block, and an exception is caught and logged. Disposing the returned registration removes the tap. It takes the tap lock, so once `Dispose` returns that tap is not running and never runs again. It must not be disposed from inside a tap.
    - `int TapCountForTest` (internal).
    - `bool IsInitialised` and `bool IsStopping` (both thread-safe).
    - `EngineWorker Worker { get; }`, for `RendererHost`.

    `InitAsync` sets the callback (GCHandle to `this`) and then calls `zse_init` on the worker. `zse_set_event_callback` and `zse_abi_version` bypass the worker's `Call` helper, which is allowed by the header.

    `ShutdownAsync(timeout)` returns at once with a Task completed from a dedicated shutdown thread, so the caller never blocks. That thread does the following:
    1. `IsStopping = true`
    2. `Worker.Stop(() => { zse_stop(); zse_shutdown(); }, timeout)`
    3. `zse_set_event_callback(null, null)`
    4. frees the GCHandle

    If the join timed out, it returns `EngineStatus.Timeout`, leaves the callback and handle in place and skips step 3.
  - `IqWavWriter.Write(string path, int sampleRate, double seconds, double toneOffsetHz, float amplitude, float noiseSigma, int seed)`: 16-bit stereo I/Q WAV, carrier tone plus seeded Gaussian noise. The file name must contain `<centre>Hz` (file_source reads the centre from it).
  - `EngineFixture` (`[AssemblyInitialize]`, 60 s budget):
    - Creates `TestPaths.NewTempDir("zeesdr-tëst-ζ")` (non-ASCII on purpose, Review Focus 5).
    - Writes `zeesdr-test_100000000Hz.wav` (1 024 000 S/s, 2 s, tone +200 kHz, amplitude 0.4, sigma 0.013, seed 0x2E5DA7) into it.
    - Initialises a shared `EngineHost` with an `ImmediateDispatcher` (runs inline).
    - Sets `core/stream.Radio.sink` to `"\"None\""` so tests never play sound.
    - Selects `File`, sets `source.File/float32=false` and then `source.File/path`, and starts.
    - Every step is wrapped in `Bounded` (the whole init stays under the runsettings' 90 s `AssemblyInitializeTimeout`).
    - Exposes `Events` (an `EventRecorder` with `WaitFor(Func<EngineEvent,bool>, TimeSpan)`) and `Task ResetVfoAsync()`, which tunes `Radio` to 100 000 000 Hz (offset 0) and waits until `ListVfosJsonAsync` shows offset 0 ±1 Hz. The tests share one engine, so a test that expects a `VfoChanged` calls it first: a tune to the VFO's current position may emit nothing.

    `[AssemblyCleanup]` calls `ShutdownAsync(20 s)` and asserts that it is Ok.

- [ ] **Step 1: Write failing tests:**
  - **Shell `EventPumpTests`**, with a `QueueDispatcher` that collects posts and runs them when the test pumps:
    - `EventPump.DeliversInOrder`.
    - `EventPump.FloodIsBatched`: 100 000 `SettingChanged` events enqueued from 4 threads cause at most 1 outstanding post at any time and at least 196 delivered batches (100 000 / 512). Each thread's own events arrive in its order, and all 100 000 arrive.
    - `EventPump.TelemetryCoalescedPerKey`: three telemetry events for `Radio`/`snrDb` with values 1, 2, 3 interleaved with one `SettingChanged` deliver one telemetry event with value 3 at the position of the first, plus the `SettingChanged`.
  - **Native `EngineWorkerTests`:**
    - `EngineWorker.RunsJobsFifoOnOneThread` (thread id constant, order kept).
    - `EngineWorker.ViewIsCoalesced`: while a 300 ms job blocks, `PostView` is called 100× and exactly one view, the last, runs.
    - `EngineWorker.SetValueCoalescedPerKey`: 50 posts for key A and 1 for key B during a blocking job → A's last value and B both run, and every superseded `done` callback is still invoked with status `Ok` and message `"superseded"`.
    - `EngineWorker.LongJobRaisesBusy`: with a `FakeTimeProvider`, a job blocked past 15 s fake-time raises `Busy(true)`, then `Busy(false)` when released.
    - `EngineWorker.StopRunsFinalJobOnWorkerThread`.
    - `EngineWorker.StopTimesOutOnStuckJob`: a job stuck on a `ManualResetEventSlim` makes `Stop(..., 200 ms)` return false within 2 s. The test then releases the event.
    - `EngineWorker.ApartmentIsMta`.
  - **Native `EngineHostTests`**, on the fixture's engine:
    - `EngineHost.NonAsciiConfigDirWorks`: init returned Ok and `config.json` exists in the non-ASCII dir.
    - `EngineHost.OwnersIncludeCoreRadioAndSources`: `core`, `Radio`, `source.File`, `source.RTL-SDR`, `sink.Radio.Audio`.
    - `EngineHost.SchemaIsJsonWithOwner`.
    - `EngineHost.SetValueRoundTripsAndEmitsSettingChanged`: `core`/`fft.rate` to `25` → `GetValueJsonAsync` returns `25` (parsed as a number), and a `SettingChanged` with owner `core`, key `fft.rate` and value `25` arrives within 5 s. Restore 20.
    - `EngineHost.ErrorsCarryEngineMessage`: `SetValueAsync("nope", "x", "1")` → `NotFound`, and the message contains `nope`.
    - `EngineHost.RunningFileSourceTunesVfo`: `IsRunningAsync` is true; after `EngineFixture.ResetVfoAsync()`, `TuneVfoAsync("Radio", 100_200_000)` (a multiple of the WFM snap of 100 kHz) → Ok, and a `VfoChanged` for `Radio` with `offsetHz` within 1 Hz of 200 000 arrives within 5 s.
    - `EngineHost.TapsRunBeforePump`: a tap records the thread id. It differs from the worker thread and the test thread, and the tap saw the event before the pump delivered it.
    - `EngineHost.CallbackNeverThrowsAcrossNative`: a tap that throws is logged, and later events still arrive.
    - `EngineHost.RemovedTapIsNeverCalledAgain`: add a tap, dispose its registration while another thread emits events (`SetValueAsync` loop on `core/fft.rate`), then check that no call happens after `Dispose` returned and that `TapCountForTest` is back to its earlier value.
  - **Native `EngineShutdownTests`**, on a separate `EngineHost` that never calls `zse_init`. They go through an internal constructor taking a fake final job, `EngineHost(IUiDispatcher, TimeProvider?, Action? finalJobForTest)`, so the shared engine stays up:
    - `EngineHost.ShutdownDoesNotBlockCaller`: with the final job held on a `ManualResetEventSlim`, `ShutdownAsync(5 s)` returns an incomplete Task within 50 ms. Releasing the event completes it with Ok.
    - `EngineHost.ShutdownTimeoutReportsTimeout`: a final job held past the timeout of 200 ms → `Timeout`. Then release it.
- [ ] **Step 2: Run** `scripts/test-app.ps1 -Filter "FullyQualifiedName~EventPump|FullyQualifiedName~Engine"` → FAIL.
- [ ] **Step 3: Implement.**
  - `EngineCallbacks.OnEvent` is the `[UnmanagedCallersOnly]` thunk. It recovers the host from `GCHandle.FromIntPtr(user)`, copies both strings and wraps everything in `try/catch`.
  - `EngineHost` methods are `Worker.Invoke` around the `ZseApi` call. They return `EngineResult` with `NativeJson.LastZseError()` read on the worker immediately after the call.
  - `InitAsync` refuses a second call with `AlreadyInitialized` without touching the engine.
  - Every `zse_*` call goes through the worker, except `zse_set_event_callback` and `zse_abi_version`. A debug-only assertion (`Debug.Assert(Thread.CurrentThread == workerThread)`) sits at the top of a private `Call` helper that every other method uses.
- [ ] **Step 4: Run** the filter → PASS. Then run the whole Native test project 3 times in a row (`for ($i=0; $i -lt 3; $i++) { scripts/test-app.ps1 -Filter "FullyQualifiedName~ZeeSDR.Native.Tests" }`) → PASS each time (no flakiness).
- [ ] **Step 5: Commit:** `feat(native): engine worker, batching event pump, EngineHost over zse_*`

### Task 4: Renderer host

**Files:**
- Create: `app/src/ZeeSDR.Shell/Waterfall/{IWaterfall.cs,DisplaySettings.cs,Bookmark.cs}`, `app/src/ZeeSDR.Native/Render/{RendererHost.cs,RendererCallbacks.cs,DisplayMapping.cs}`, `app/tests/ZeeSDR.Native.Tests/RendererHostTests.cs`

**Interfaces:**
- Consumes: Task 2 `ZsrApi`/structs, Task 3 `EngineHost` (`AddTap`, `Worker`, `IsInitialised`, `IsStopping`).
- Produces:
  - The `Waterfall` namespace of the shared contracts.
  - `RendererHost : IWaterfall, IDisposable`, created only by these factories:
    - `RendererHost.CreateOffscreen(EngineHost engine, IUiDispatcher ui, int widthPx, int heightPx, int adapter)`
    - `RendererHost.CreateForPanel(EngineHost engine, IUiDispatcher ui, nint panelUnknown, int widthPx, int heightPx, float dpiScale, int adapter)`

    Both call `zsr_create` on the calling thread, which becomes the owner thread, and throw `RendererException(status, message)` on failure. Members:
    - `Resize(int w, int h, float scale)`, `SetVisible(bool)`, `Pointer(in ZsrPointerEvent e)`, `Manipulation(float scale, float tx, float cx, float cy)` and `Key(int vk, bool down, uint mods)`.
    - `RenderFrameOffscreen(long nowNs)` and `ReadPixels() -> (byte[] bgra, int w, int h)` (offscreen only).
    - `ZsrStats Stats()` and `ZsrCursorReadout Readout()`.
    - `event Action<ZsrCursor>? CursorRequested`, `event Action<float>? SplitRequested` and `event Action? DeviceLost`, all raised on the UI thread through `IUiDispatcher`.
    - `bool TryRecover()`, owner thread only.
    - `void Dispose()`, owner thread only. It throws `InvalidOperationException("RendererHost must be disposed on the thread that created it")` elsewhere. The order is:
      1. stop routing requests
      2. dispose every tap registration (after this no engine event reaches the renderer)
      3. `zsr_destroy`
      4. free the GCHandle

      The app never disposes a `RendererHost` after an engine-shutdown timeout (P5).
  - `DisplayMapping.ToNative(DisplaySettings s) -> ZsrDisplaySettings` and `DisplayMapping.Defaults()` (from `zsr_display_defaults`).
  - **Routing** (as `engine_bridge.cpp`):
    - `VIEW` → `Worker.PostView`; `TUNE` → `TuneVfo(vfo == "" ? null : vfo, a)`; `VFO_OFFSET` → `zse_vfo_set_offset`.
    - `VFO_BANDWIDTH` → `zse_vfo_set_bandwidth`, then `zse_vfo_set_offset(b)` when `|known offset − b| > 0.5` or the VFO is unknown.
    - `SPLIT`/`CURSOR`/`DEVICE_LOST` → the UI events.
  - **Taps** (registered in the factory; the `IDisposable` registrations are kept for `Dispose`):
    - `FFT_RING_CHANGED` → `zse_fft_attach` + `zsr_attach_ring`, only while `IsInitialised && !IsStopping`. (`zse_fft_attach` takes no API lock and is legal on the dispatcher thread, as the demo.)
    - `VIEW_CHANGED` → `zsr_set_view(…, animate 1)`; `FREQUENCY_CHANGED` → `zsr_set_center_frequency`; `SAMPLE_RATE_CHANGED` → `zsr_set_sample_rate(effectiveSampleRate)`; `VFO_CHANGED` → `zsr_apply_vfo_event_json` plus the tracked VFO table.
    - `SETTING_CHANGED` key `mode` on an owner that is a known VFO → `zsr_set_vfo_label`.
  - `Task SyncFromEngineAsync()`: on the worker, attach the ring, list the VFOs (and the label of each), read the view and the centre. It is called after init and after `EVENTS_DROPPED` (as the demo's `refreshFromEngine`).

- [ ] **Step 1: Write failing tests** (fixture engine running the File source; offscreen 640×360, `ZsrConst.AdapterWarp`; each test creates and disposes its renderer on the test thread):
  - `RendererHost.IngestsFramesFromEngine`: after `SyncFromEngineAsync`, call `RenderFrameOffscreen(now)` every 20 ms until `Stats().FftFramesIngested > 0` (bounded 10 s). The `ReadPixels` buffer has at least 1 % of pixels whose colour differs from Night `#0B1020` by more than 24.
  - `RendererHost.TuneRequestReachesEngine`: after `EngineFixture.ResetVfoAsync()`, inject a `ZsrRequest{Kind=TUNE, A=100_200_000, Vfo="Radio"}` through the internal test seam `RendererHost.InjectRequestForTest`. A `VfoChanged` for `Radio` with `offsetHz` within 1 Hz of 200 000 arrives within 5 s.
  - `RendererHost.ViewRequestsCoalesce`:
    1. Block the worker with `Worker.Invoke(() => gate.Wait())` on a `ManualResetEventSlim`.
    2. Count `"view"` calls through `Worker.JobRanForTest`.
    3. Inject 200 `VIEW` requests with increasing offsets and release the gate.
    4. Expect at most 2 view jobs (Bounded 5 s), and a final `zse_get_view` equal to the last request (±1 Hz).
  - `RendererHost.DisposedRendererGetsNoTaps`: note `TapCountForTest`, create a renderer, dispose it, then `ResetVfoAsync` and tune `Radio` (which emits `VFO_CHANGED`/`VIEW_CHANGED`). There is no crash, `TapCountForTest` is back to its earlier value, and a new renderer created afterwards still ingests frames.
  - `RendererHost.DisposeFromOtherThreadThrows`: from `Task.Run`, `Dispose()` throws `InvalidOperationException`, and a later `Dispose()` on the owner thread succeeds.
  - `RendererHost.ApplyDisplayRejectsInvalidAndKeepsOld`: `MinDb = MaxDb` → nothing thrown, a log line is written, and `Stats()` is still readable. A valid display with `Palette = 5` is then accepted.
  - `RendererHost.PaletteNamesListsSevenBuiltIns` (`Aurora` … `Cividis` in order).
  - `RendererHost.CallbackExceptionsAreContained`: a `CursorRequested` handler that throws doesn't stop later requests.
  - `RendererHost.SnapshotWritesPngOffUiThread`: `SnapshotAsync` to a non-ASCII path → Ok, and the file starts with the PNG signature.
- [ ] **Step 2: Run** `scripts/test-app.ps1 -Filter "FullyQualifiedName~RendererHost"` → FAIL.
- [ ] **Step 3: Implement.** The callback thunk copies the struct, decodes `Vfo` with `strnlen` semantics (stop at NUL, max 128) and calls `HandleRequest`, all inside `try/catch`. `SnapshotAsync` runs `zsr_snapshot_png` on a `Task.Run` thread (not the engine worker, which must stay free). Offscreen snapshots need the last `zsr_render_frame`, so offscreen calls `RenderFrameOffscreen` first.
- [ ] **Step 4: Run** the filter → PASS. Run the full Native project → PASS.
- [ ] **Step 5: Commit**, push and check CI: `feat(native): RendererHost (offscreen/panel), request routing to the engine worker, event taps`

### Task 5: Schema model, catalog, sync

**Files:**
- Create: `app/src/ZeeSDR.Shell/Settings/{SettingDescriptor.cs,SchemaParser.cs,SettingsCatalog.cs,SettingsSync.cs,ShellJsonContext.cs}`, `app/tests/ZeeSDR.Shell.Tests/{Fixtures/schema-v2.json,SchemaParserTests.cs,SettingsCatalogTests.cs,SettingsSyncTests.cs,Fakes/FakeEngine.cs}` (`Fakes/QueueDispatcher.cs` comes from Task 3)

**Interfaces:**
- Consumes: Task 3 contracts.
- Produces:
  - The `Settings` namespace records of the shared contracts.
  - `SchemaParser.Parse(string json) -> ParsedSchema(string Owner, IReadOnlyList<SettingDescriptor> Settings, IReadOnlyDictionary<string, JsonElement> Values)`.
    - It never throws on content. Malformed input becomes `ParsedSchema` with what could be read, plus `IReadOnlyList<string> Problems`.
    - A setting without a string `key` is skipped. An unknown `type` becomes `SettingType.Unknown` with `RawType` kept.
    - Missing strings become `""`, missing numbers `0`, a missing `visible` is `true` and a missing `tier` is `Simple`.
    - It uses `JsonDocumentOptions { MaxDepth = 64 }` and refuses input over 4 MiB.
  - `SettingsCatalog` (UI thread only):
    - `ReplaceOwner(ParsedSchema s)`, `ReplaceOwner(string owner, IReadOnlyList<SettingDescriptor> d, IReadOnlyDictionary<string, JsonElement> values)` and `RemoveOwner(string owner)`.
    - `IReadOnlyCollection<string> Owners`, `bool TryGet(SettingId id, out SettingDescriptor d)`, `IReadOnlyList<SettingDescriptor> SettingsOf(string owner)`.
    - `JsonElement ValueOf(SettingId id)` (`Undefined` when unknown) and `JsonElement TelemetryOf(SettingId id)` (`Null` when unavailable).
    - `void SetValue(SettingId id, JsonElement v)`, `void SetVisibility(string owner, IReadOnlyDictionary<string, bool> flips)`.
    - `bool Apply(EngineEvent e)` for `SettingChanged`, `VisibilityChanged` and `Telemetry`. It returns false for unknown owners or keys and malformed payloads, which are logged and change nothing.
    - `event Action<SettingsCatalogChange>? Changed`, with `SettingsCatalogChange(SettingsChangeKind Kind, string Owner, IReadOnlyList<string> Keys)` and `enum SettingsChangeKind { OwnerReplaced, OwnerRemoved, Values, Visibility, Telemetry }`.
  - `SettingsSync(IEngineClient engine, SettingsCatalog catalog)`:
    - `Task LoadAllAsync()`: owners, then each schema, then `GetTelemetryJsonAsync(owner)` for owners with readOnly settings, then the modules JSON into `RadioInstances`.
    - `IReadOnlySet<string> RadioInstances`: enabled instances of the module named `radio` in `zse_list_modules`.
    - `event Action? Resynced`.
    - It handles `SchemaChanged` (refetch that owner), `ModulesChanged` and `EventsDropped` (`LoadAllAsync`), and forwards every other event to `catalog.Apply`. Concurrent resync requests collapse into one running and at most one queued.
    - It only adds, replaces and removes **engine** owners (those in `ListOwnersAsync`). It never touches catalog owners whose name starts with `app.`; those are inserted by `MainViewModel` (Task 9).
  - `FakeEngine : IEngineClient`, an in-memory engine loaded from `schema-v2.json`:
    - `SetValueAsync`/`SetValueCoalesced` parse `jsonValue` as JSON text. A bare word such as `advanced` instead of `"advanced"` fails with `TypeMismatch`. It then validates the type and enum options, stores the value and emits `SettingChanged`.
    - It has scriptable delays (`StartDelay`, `SelectDelay`) and failure injection (`FailNext(string method, EngineStatus, string message)`).
    - `Emit(EngineEvent)`, `Calls` (a log of method names and arguments) and a `ListVfosJson` it keeps in step with `TuneVfoAsync`.

- [ ] **Step 1: Write failing tests.** First generate the fixture from the engine's own dump. PowerShell 5.1's `>` would re-encode the output as UTF-16 and garble `µ`, so pass the bytes through `cmd`:

  `cmd /c "build\all-x64-debug\bin\zeesdr-cli.exe --config <new temp dir> --dump-schema > app\tests\ZeeSDR.Shell.Tests\Fixtures\schema-v2.json"`

  (stdout only; the log goes to stderr). The file is `{"owners": [...], "schemas": {"<owner>": {schema}}}`. Make it machine-neutral with an editor that keeps UTF-8 without a BOM:
  - Set the `sink.Radio.Audio` `device` options to `default` / `Speakers (Test)` / `none`.
  - Set the `source.RTL-SDR` `device` options to `[]`. This is a **synthetic edge case**: the real engine always lists the selected device or a placeholder. It exercises the empty-enum path. `FakeEngine` defaults: centre 100 000 000 Hz, not locked; one VFO `{"name":"Radio","offsetHz":0,"bandwidthHz":200000,"minBw":1000,"maxBw":250000,"snapInterval":100000,"reference":1,"bandwidthLocked":false,"selected":true}`; sources `["File","RTL-SDR"]` with `File` selected; `effectiveSampleRate` 1 024 000. Then write:
  - `SchemaParser.ParsesEveryOwnerOfTheRealDump`: 5 owners. `Radio/mode` is `Enum` with 8 options, the first `{"WFM","WFM",…}`, tier Simple and help.short starting `How the radio turns`. `source.RTL-SDR/gain` is `Float`, 0..49.6, step 0.1, unit `dB`, visibleWhen `gainMode=='manual'`. `Radio/signalDbfs` has `ReadOnly == true`. `source.File/path` is `File`.
  - `SchemaParser.FixtureIsUtf8WithoutBom`: the first byte of the file is `{` (0x7B), and a `Radio/deemphasis` option label contains `µ`.
  - `SchemaParser.ToleratesHostileInput`: these inputs each return without throwing, with a non-empty `Problems` list, and `Settings` holds only well-formed entries:
    - `{"owner":"x","settings":[{"type":"matrix","key":"m"}]}` → one `Unknown` with `RawType == "matrix"`
    - `{"settings":5}`
    - 100 000 nested arrays
    - a 5 MiB string
    - `{"owner":"x","settings":[{"key":"a","min":"NaN"}]}`
  - `SettingsCatalog.AppliesSettingChanged`, `SettingsCatalog.AppliesVisibilityFlipsOnlyNamedKeys`.
  - `SettingsCatalog.TelemetryNullMeansUnavailable`: a value then `null` → `TelemetryOf` is `JsonValueKind.Null`.
  - `SettingsCatalog.UnknownOwnerIsIgnored`: returns false and raises no `Changed`.
  - `SettingsSync.SchemaChangedRefetchesOnlyThatOwner`: exactly one `GetSchemaJsonAsync("source.RTL-SDR")` call.
  - `SettingsSync.EventsDroppedResyncsEverything`: `ListOwnersAsync` is called again and `Resynced` is raised.
  - `SettingsSync.ConcurrentResyncsCollapse`: 10 `ModulesChanged` events during a slow `ListOwnersAsync` produce at most 2 `ListOwnersAsync` calls.
  - `SettingsSync.RadioInstancesFromModules`: `["Radio"]`.
  - `SettingsSync.ResyncKeepsAppOwners`: insert owner `app.display` into the catalog, emit `EventsDropped` → after the resync, `app.display` is still present with its settings.
  - `FakeEngine.RejectsBareWords`: `SetValueAsync("core","ui.tier","advanced")` → `TypeMismatch`; `"\"advanced\""` → Ok.
- [ ] **Step 2: Run** `scripts/test-app.ps1 -Filter "FullyQualifiedName~ZeeSDR.Shell.Tests"` → FAIL.
- [ ] **Step 3: Implement.** Values are stored as `JsonElement.Clone()` and compared with `JsonElement.DeepEquals`.
- [ ] **Step 4: Run** → PASS. Add `Native` test `Schema.RealEngineParsesWithoutProblems`: every owner from the fixture engine parses with an empty `Problems` list, and its `zse_list_modules` yields `RadioInstances == {"Radio"}`.
- [ ] **Step 5: Commit:** `feat(shell): descriptor model, tolerant schema parser, settings catalog and sync`

### Task 6: Tier filter, sections, control kinds, value text, display descriptors

**Files:**
- Create: `app/src/ZeeSDR.Shell/Settings/{TierFilter.cs,SectionMapper.cs,ControlKindMapper.cs,AppDisplaySchema.cs,DisplayPrefs.cs,SchemaLint.cs}`, `app/src/ZeeSDR.Shell/Text/ValueText.cs`, `app/tests/ZeeSDR.Shell.Tests/{TierFilterTests.cs,SectionMapperTests.cs,ControlKindMapperTests.cs,ValueTextTests.cs,AppDisplaySchemaTests.cs}`

**Interfaces:**
- Consumes: Task 5 records.
- Produces:
  - `TierFilter.IsShown(SettingDescriptor d, Tier uiTier, bool pinned) => d.Visible && (uiTier == Tier.Advanced || d.Tier == Tier.Simple || pinned)`, and `TierFilter.CanPin(SettingDescriptor d) => d.Tier == Tier.Advanced && !d.ReadOnly`.
  - `SectionIds`: `Radio = "radio"`, `Source = "source"`, `Audio = "audio"`, `Display = "display"`, `Bookmarks = "bookmarks"`, `General = "general"`, `OwnerPrefix = "owner:"`. The default order is Radio, Source, Audio, Display, Bookmarks, General.
  - `SectionContext(string? SelectedSource, IReadOnlySet<string> RadioInstances)`.
  - `SectionMapper.Map(SettingDescriptor d, SectionContext ctx) -> string?`, where `null` means not in the panel. The first matching rule wins:
    1. `core`, `ui.tier` → null.
    2. `core`, `stream.<n>.volume` where `n ∈ RadioInstances` → null.
    3. `core`, group `Spectrum` → display; group `Audio` → audio; anything else → general.
    4. `source.<n>`: `n != SelectedSource` → null; key `overloadFraction` → null; else source.
    5. `sink.*` → audio.
    6. `app.display` → display (all of it, including `theme`; in Simple only `palette` and `autoLevels` show).
    7. owner ∈ RadioInstances: key `mode` → null; key `signalDbfs` or `snrDb` → null; else radio.
    8. Anything else → `"owner:" + owner`.
  - `SectionMapper.TitleOf(string sectionId) -> string`: Radio, Source, Audio, Display, Bookmarks, General; an owner section gets the owner name.
  - `ControlKindMapper.Map(SettingDescriptor d) -> ControlKind`, per P10.
  - `ValueText.Format(SettingDescriptor d, JsonElement v) -> string`:
    - `null` or undefined → `—`.
    - bool → `On` / `Off`.
    - enum → the option label, or the raw value if unknown.
    - frequency → `FrequencyText.Short` (Task 9 adds `FrequencyText`; until then `ValueText` formats Hz itself with the same rules and Task 9 moves it).
    - Percent → `75 %`.
    - Numbers use `decimals = step > 0 ? clamp(ceil(-log10(step)), 0, 3) : 1` and append `" " + unit` when the unit is non-empty. Negative numbers use U+2212.
  - `AppDisplaySchema.Owner = "app.display"` and `AppDisplaySchema.Build(IReadOnlyList<string> paletteNames, IReadOnlyList<string> bandPlanNames, DisplayPrefs current) -> (IReadOnlyList<SettingDescriptor> Settings, IReadOnlyDictionary<string, JsonElement> Values)`. Keys (type, tier, range):
    - `palette` (enum of names, simple), `autoLevels` (bool, simple), `bandPlan` (enum `"None"` + names, **advanced**; pinnable)
    - `minDb` (float −160..0, step 1, dB, advanced, visible when `!autoLevels`), `maxDb` (float −160..20, step 1, dB, advanced, visible when `!autoLevels`)
    - `contrast` (float 0.25..4, step 0.05, advanced), `reduction` (enum `peak`/`average`, advanced), `spectrumHeight` (float 0..0.8, step 0.05, advanced; 0 hides the spectrum; values between 0 and 0.1 snap to 0.1)
    - `glow`, `fill`, `peakHold`, `persistence`, `bloom`, `timeTicks`, `vignette`, `bandStrip`, `bookmarkChips`, `crosshair` (bool, advanced; group `Effects`)
    - `spectrumAveraging` (float 0..0.95, step 0.05, advanced), `peakHoldDecay` (float 0..200, step 1, dB/s, advanced)
    - `maxFps` (enum `0` "Match the display", `30`, `60`, `90`, `120`, `144`, advanced), `theme` (enum `system`/`dark`/`light`, **advanced**; group `Appearance`)

    `DisplayPrefs` (`ZeeSDR.Shell.Settings`, created by this task in `DisplayPrefs.cs`) is a `sealed record` with one init-settable property per key above, STJ-friendly (a parameterless constructor and `public get; init;`). It also has `static DisplayPrefs Default` (palette `"Aurora"`, every value equal to the renderer defaults, `bandPlan` `"General"`, `theme` `"system"`) and `DisplayPrefs Clamped()` (every number clamped to its range, non-finite → default, unknown enum values → default). Task 7's `AppSettings.Display` reuses this type unchanged. `AppDisplaySchema.ToDisplaySettings(DisplayPrefs p, IReadOnlyList<string> paletteNames, bool onBattery, bool lightTheme) -> DisplaySettings` clears BLOOM when `onBattery` and maps a missing palette name to index 0.
  - `SchemaLint.Check(IEnumerable<SettingDescriptor> d) -> IReadOnlyList<string>` (problems): every setting has a non-empty `Help.Short`, and every simple-tier, non-readOnly setting also has `Detail`, `Effect` and `WhenToChange` (§6.1).

- [ ] **Step 1: Write failing tests** (they use the fixture via `SchemaParser`):
  - `TierFilter.SimpleHidesAdvancedUnlessPinned`.
  - `TierFilter.EngineInvisibleIsNeverShown` (even when pinned and Advanced).
  - `TierFilter.ReadOnlyCannotBePinned`.
  - `SectionMapper.RealSchemaInSimpleWithFileSelected`: mapping and tier-filtering the fixture with `SelectedSource = "File"` and Simple gives exactly:
    - Radio `{bandwidth, squelchEnabled, volume}` (`squelchLevel` and `squelchOpen` are engine-invisible while squelch is off)
    - Source `{path}`
    - Audio `{stream.Radio.muted, stream.Radio.sink, device, refresh}`
    - General `{}`
    - Display empty until `app.display` is added; after adding `AppDisplaySchema.Build(...)`, Display is `{palette, autoLevels}`, and General is still `{}`

    No `source.RTL-SDR/*` and no `core/ui.tier`, `Radio/mode`, `core/stream.Radio.volume`, `Radio/signalDbfs` or `Radio/snrDb`.
  - `SectionMapper.UnknownOwnerGetsOwnSection`: owner `Recorder` → `owner:Recorder`, titled `Recorder`.
  - `SectionMapper.SelectedSourceOnly`: switching `SelectedSource` to `RTL-SDR` moves `source.RTL-SDR/gainMode` in and `source.File/path` out.
  - `ControlKindMapper` table test over the fixture:
    - `Radio/volume` → Percent; `Radio/squelchLevel` → Slider; `source.RTL-SDR/gain` → Slider
    - `Radio/bandwidth` → Frequency; `Radio/cwTone` → Number; `core/fft.size` → Choice
    - `source.RTL-SDR/gainMode` → Segmented; `source.RTL-SDR/directSampling` → Segmented (3 short labels); `Radio/deemphasis` → Choice (4 options)
    - `source.File/path` → File; `sink.Radio.Audio/refresh` → Action; `Radio/rdsPS` → Readout; `Radio/stereo` → Toggle
    - a synthetic `color` → Color; a synthetic `Unknown` → Unsupported; an enum with 0 options → Choice
  - `ValueText` cases:
    - `Format(gain, 29.7)` = `"29.7 dB"`; `Format(squelchLevel, -100.0)` = `"\u2212100.0 dB"` (step 0 \u2192 1 decimal); `Format(volume, 0.75)` = `"75 %"`
    - `Format(gainMode, "auto")` = `"Automatic"`; `Format(any, null)` = `"—"`; `Format(fft.rate, 20.0)` = `"20 fps"`
  - `AppDisplaySchema.LintsClean` (`SchemaLint.Check(Build(...).Settings)` is empty).
  - `AppDisplaySchema.MinMaxHiddenWhileAutoLevels`.
  - `AppDisplaySchema.BatteryClearsBloom` (`(features & 0x010) == 0`).
  - `AppDisplaySchema.DefaultsEqualRendererDefaults`: `ToDisplaySettings(DisplayPrefs.Default, …)` equals the shared-contract defaults.
  - `DisplayPrefs.ClampedFixesUntrustedValues`: contrast `1e9` → 4, `minDb` NaN → −110, `maxFps` `7` → 0.
  - `SchemaLint.RealEngineSchemaHasNoProblems` (on the fixture; this mirrors the engine's lint).
- [ ] **Step 2: Run** the Shell filter → FAIL.
- [ ] **Step 3: Implement.** Help texts for the `app.display` simple-tier keys (full four fields) and advanced keys (at least `Short`) are written in plain language. Example for `autoLevels`: Short "Keep the waterfall's brightness right automatically."; Detail "ZeeSDR follows the noise floor and the strongest signals and sets the colour range for you."; Effect "On: the background stays dark and signals stand out without adjusting anything. Off: you set the dB range yourself."; WhenToChange "Leave it on. Turn it off only to compare signal levels over time with a fixed scale."
- [ ] **Step 4: Run** → PASS.
- [ ] **Step 5: Commit:** `feat(shell): tier filter, section and control-kind mapping, value text, app display descriptors`

### Task 7: App storage, pins, bookmarks, log

**Files:**
- Create: `app/src/ZeeSDR.Shell/Storage/{AppPaths.cs,AtomicFile.cs,AppSettings.cs,AppSettingsStore.cs,BookmarkStore.cs,FileLog.cs}`, `app/tests/ZeeSDR.Shell.Tests/{AppSettingsStoreTests.cs,BookmarkStoreTests.cs,AtomicFileTests.cs,FileLogTests.cs}`

**Interfaces:**
- Produces:
  - `AppPaths(string root)` with `Root`, `EngineConfigDir` (`root\engine`), `ShellJson`, `BookmarksJson`, `PalettesDir`, `BandPlansDir` and `LogsDir` (`%LOCALAPPDATA%\ZeeSDR\logs`, or `root\logs` when the root came from `--config-root`). `AppPaths.Default()` uses `%APPDATA%\ZeeSDR`, and `AppPaths.FromCommandLine(string? configRoot)`.
  - `AtomicFile.WriteAllText(string path, string utf8)`: write `path.tmp-<pid>`, flush to disk (`FileStream.Flush(true)`), `File.Move(tmp, path, overwrite: true)`, retried 3 times at 50/100/200 ms on `IOException` or `UnauthorizedAccessException`, temp deleted on failure, then rethrow. `AtomicFile.ReadAllTextBounded(string path, long maxBytes = 4 << 20) -> string?` returns null when the file is missing and throws `InvalidDataException` when it is too large.
  - `AppSettings` (System.Text.Json source-generated):
    - `int Version = 1`
    - `WindowPlacementData? Window` (`X, Y, Width, Height, Maximized`)
    - `double SidePanelWidth = 320`, `bool SidePanelOpen = true`
    - `List<string> SectionOrder`, `Dictionary<string,bool> SectionExpanded`
    - `List<PinnedSetting> Pins` (`PinnedSetting(string Owner, string Key)`)
    - `DisplayPrefs Display` (Task 6's type, unchanged; `DisplayPrefs.Default`). The band plan lives in `Display.BandPlan`.
    - `bool FirstRunCompleted = false`, `List<string> TipsSeen`
    - `[JsonExtensionData] Dictionary<string, JsonElement>? Extra`
  - `AppSettingsStore(AppPaths paths, IUiDispatcher ui, TimeProvider time, Action<string> log)`. `Current` is read and mutated only on the UI thread:
    - `AppSettings Current`, `void Load()` (corrupt → backup + defaults).
    - `void Update(Action<AppSettings> change)`: debounced save, 500 ms after the last change. The timer callback is posted to `ui`. There the store serialises a snapshot of `Current` to a string and writes it on the thread pool with `AtomicFile`.
    - `void Flush()`: synchronous; on shutdown.
    - `event Action<string>? SaveFailed`: raised once per failure streak, with a plain message, on the UI thread.
    - `bool IsPinned(SettingId)` and `void SetPinned(SettingId, bool)`.
    - Every exception from a save is caught.
  - Load-time clamping (P26): `Display = Display.Clamped()`, `SidePanelWidth` clamped to 240–520 (non-finite → 320), and `Window` dropped if any value is non-finite or the size is below 400×300. `WindowPlacement` (Task 12) clamps to a visible display.
  - Corrupt-file handling: on a parse error, `MaxDepth` > 64 or a file over 4 MiB, rename to `shell.json.corrupt-YYYYMMDD-HHMMSS` and use defaults.
    - On a name collision, append `-2`, `-3`, …
    - Keep the newest 3, sorted by stamp then suffix, and delete older ones.
    - A `Version` above 1 is loaded field by field, and `Extra` keeps the unknown keys.
  - `BookmarkStore(AppPaths, Action<string> log)`, with file shape `{"version":1,"lists":[{"name","shown","bookmarks":[{"name","frequency","bandwidth"?,"mode"?}]}]}`:
    - `IReadOnlyList<BookmarkList> Lists`, `IReadOnlyList<Bookmark> Shown` (flattened, at most 4096, list order).
    - `void Add(Bookmark b)` (list `"General"` if absent), `void Remove(Bookmark b)`, `void MergeImported(IEnumerable<BookmarkList> lists)` (same-named lists merge, de-duplicated by name + frequency ±1 Hz).
    - `event Action? Changed`. Saves are atomic. Corrupt-file handling is the same as for `shell.json`.
  - `FileLog(string dir, TimeProvider time)`: `Info/Warn/Error(string)`. Lines are `yyyy-MM-dd HH:mm:ss.fff [LEVEL] text` in UTF-8, written to `zeesdr-YYYYMMDD.log` with the newest 7 files kept. It is thread-safe and never throws (failures go to `Debug.WriteLine`).

- [ ] **Step 1: Write failing tests:**
  - `AppSettingsStore.RoundTripsDefaults`.
  - `AppSettingsStore.CorruptFileIsBackedUpAndDefaultsUsed`: `{bad` → defaults and one `shell.json.corrupt-*` file. Four more corrupt loads, with `FakeTimeProvider` advanced 1 s between them, leave exactly 3 backups.
  - `AppSettingsStore.SameSecondBackupsDoNotCollide`: two corrupt loads without advancing the clock → two distinct backups (the second ends `-2`), no exception.
  - `AppSettingsStore.ClampsUntrustedValues` (`{"display":{"contrast":1e9},"sidePanelWidth":-5}` → contrast 4, width 240).
  - `AppSettingsStore.TimerSaveRunsOnUiThread`: with a `QueueDispatcher`, advancing fake time 600 ms writes nothing until `RunAll()`.
  - `AppSettingsStore.DeepNestingTreatedAsCorrupt` (100 levels).
  - `AppSettingsStore.UnknownKeysSurviveSave` (`{"version":2,"future":{"x":1},"display":{"bandPlan":"Germany"}}` → after save, `future` is kept and `Display.BandPlan == "Germany"`).
  - `AppSettingsStore.SaveIsDebounced` (`FakeTimeProvider`: 10 updates in 100 ms → one file write after 500 ms).
  - `AppSettingsStore.SaveFailureRaisesOnceAndKeepsRunning`: a pre-created `shell.json` held open by the test with `FileShare.None` (a sharing-violation `IOException`) → `SaveFailed` raised once across 3 saves, no exception. After the handle is released, the next save succeeds.
  - `AppSettingsStore.NonAsciiRootRoundTrips` (root `…\Zoë-ζ\`).
  - `AppSettingsStore.PinsPersistAcrossInstances`.
  - `BookmarkStore.MergeDeDuplicates`, `BookmarkStore.ShownCapsAt4096`.
  - `AtomicFile.NoTempLeftOnFailure`.
  - `AtomicFile.ReadRefusesOversize` (5 MiB → `InvalidDataException`).
  - `FileLog.KeepsNewestSeven` (fake clock across 9 days).
  - `FileLog.ConcurrentWritersDoNotThrow`.
- [ ] **Step 2: Run** → FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** → PASS.
- [ ] **Step 5: Commit:** `feat(shell): shell.json/bookmarks stores (atomic, corrupt-safe, debounced), pins, file log`

### Task 8: Setting and panel view-models

**Files:**
- Create: `app/src/ZeeSDR.Shell/ViewModels/{SettingViewModel.cs,OptionViewModel.cs,SettingGroupViewModel.cs,SectionViewModel.cs,SettingsPanelViewModel.cs,SettingBackends.cs}`, `app/tests/ZeeSDR.Shell.Tests/{SettingViewModelTests.cs,SettingsPanelViewModelTests.cs}`

**Interfaces:**
- Consumes: Tasks 5–7.
- Produces:
  - `ISettingBackend` with `void Set(SettingId id, string json, Action<EngineResult> done)` and `Task<EngineResult> InvokeAsync(SettingId id)`. Implementations:
    - `EngineSettingBackend(IEngineClient e)`: `Set` → `SetValueCoalesced`.
    - `AppDisplayBackend(AppSettingsStore store, SettingsCatalog catalog, Action applyToWaterfall)`: writes `DisplayPrefs`, recomputes app-owner values and visibility in the catalog, then calls `applyToWaterfall`.
  - `IFilePicker` with `Task<string?> PickFileAsync(IReadOnlyList<string> extensions)` and `Task<string?> PickFolderAsync()`.
  - `OptionViewModel(string Value, string Label, string Help)`.
  - `SettingViewModel : ObservableObject`, with constructor `SettingViewModel(SettingDescriptor d, JsonElement engineValue, ISettingBackend backend, IFilePicker picker, IUiDispatcher ui, TimeProvider time)`:
    - Read-only properties: `SettingId Id`, `SettingDescriptor Descriptor`, `ControlKind Kind`, `string Label`, `string Unit`, `SettingHelp Help`, `IReadOnlyList<OptionViewModel> Options`, `double Minimum`, `double Maximum`, `double Step` (`StepFrequency`: `step > 0 ? step : (max − min) / 100`).
    - Observable: `bool IsShown`, `bool IsPinned`, `bool CanPin`, `string? Error`, `string ValueText`, `bool IsBusy`, `string EmptyStateText` (Choice with 0 options: `"Nothing found — press Refresh"` when the owner has an action key `refresh`, else `"Nothing available"`).
    - Two-way: `bool BoolValue`, `double NumberValue` (Percent kind: 0..100), `string TextValue`, `OptionViewModel? SelectedOption`, `double FrequencyHz`.
    - Commands: `IAsyncRelayCommand InvokeCommand`, `IRelayCommand TogglePinCommand` (raises `PinToggled`), `IAsyncRelayCommand BrowseCommand`.
    - Methods: `void OnEngineValue(JsonElement v)`, `void OnTelemetry(JsonElement v)`, `void UpdateDescriptor(SettingDescriptor d)`.
    - `event Action<SettingViewModel, bool>? PinToggled`.

    Echo and coalescing rule (P21): every local edit sets `editingUntil = now + 300 ms` and calls `backend.Set` at once. The worker coalesces per key, and there is no time throttle. `OnEngineValue` always stores `EngineValue`. It updates the displayed value only when no set is in flight for this setting and `now ≥ editingUntil`. A `TimeProvider` timer at `editingUntil` posts its body to `ui`, which then snaps the display to `EngineValue`. View-model state is never touched on the timer thread. A `done` with an error sets `Error` (the engine message), reverts the display to `EngineValue` and clears `editingUntil`. The next successful local change clears `Error`.
  - `SettingGroupViewModel(string Title)` with `ObservableCollection<SettingViewModel> Settings` and `bool IsShown`.
  - `SectionViewModel(string Id, string Title, string Glyph)` with `ObservableCollection<SettingGroupViewModel> Groups`, `bool IsShown` and `bool IsExpanded`. Glyphs are Segoe Fluent Icons code points: radio `\uE704`, source `\uE88E`, audio `\uE767`, display `\uE7F4`, bookmarks `\uE8A4`, general `\uE713`, owner sections `\uE74C`.
  - `SettingsPanelViewModel(SettingsCatalog c, SettingsSync s, AppSettingsStore store, IEngineClient e, ISettingBackend engineBackend, ISettingBackend appBackend, IFilePicker picker, IUiDispatcher ui, TimeProvider time)`. It passes `ui` to every `SettingViewModel` it creates.
    - `ObservableCollection<SectionViewModel> Sections` (persisted order; unknown ids appended), `Tier Tier`, `string? SelectedSource`.
    - `SettingViewModel? Find(SettingId id)`.
    - `void Reveal(SettingId id)`: expands the section and raises `RevealRequested(SettingViewModel)`.
    - `void RevealAdvanced(SettingId id)`: raises `AdvancedRevealRequested(SettingViewModel)`, for an advanced setting chosen while in Simple; the view offers "Pin to Simple" / "Show Advanced".
    - `void MoveSection(int from, int to)` (persisted).
    - It rebuilds incrementally on catalog `Changed`. `Values`, `Visibility` and `Telemetry` update existing view-models in place with no collection churn. `OwnerReplaced` and `OwnerRemoved` rebuild only that owner's rows. Tier, pin and selected-source changes recompute `IsShown` everywhere.
    - Groups keep the descriptor order of first appearance. A group named like its section (`Radio` in Radio) is shown without a header (`SettingGroupViewModel.Title == ""`).

- [ ] **Step 1: Write failing tests** (`FakeEngine`, `QueueDispatcher`, `FakeTimeProvider`):
  - `SettingViewModel.ToggleSendsJsonTrue` (`Calls` contains `SetValueCoalesced(Radio, stereo, true)`, where the JSON text is `true`).
  - `SettingViewModel.EchoTimerPostsToUiThread`: after a local edit and an engine echo of a different value, advancing fake time by 400 ms leaves `NumberValue` unchanged until `QueueDispatcher.RunAll()`, then it shows the echo.
  - `SettingViewModel.FailedSetRevertsAndShowsError`: `FailNext("SetValueCoalesced", OutOfRange, "too high")`, set `NumberValue = 60` on `gain` → after `done`, `NumberValue` is back at the engine value and `Error == "too high"`.
  - `SettingViewModel.EchoesDuringDragDoNotMoveTheSlider`: local values 10, 11, 12 at 0/20/40 ms. Echoes of 10 and 11 arrive at 50/60 ms, and `NumberValue` stays 12. The engine's final echo 12 at 70 ms, plus 300 ms of fake time, leaves `NumberValue` at 12. If instead the engine echoes 11.9 (snapped) as the last value, the display shows 11.9 after the 300 ms window.
  - `SettingViewModel.PercentMapsZeroToOne` (`volume` 0.75 → `NumberValue == 75`; set 40 → sends `0.4`).
  - `SettingViewModel.EnumSelectsOptionByValue`.
  - `SettingViewModel.EmptyEnumShowsRefreshHint` (`source.RTL-SDR/device` with 0 options → `EmptyStateText` contains `Refresh`).
  - `SettingViewModel.FileBrowseSetsPathFromPicker` (fake picker returns `C:\Zoë\a.wav` → sends `"C:\\Zoë\\a.wav"` with JSON escaping).
  - `SettingViewModel.ReadoutShowsTelemetry` (`snrDb` 31.0 → `ValueText == "31.0 dB"`; null → `"—"`).
  - `SettingsPanelViewModel.SimpleShowsOnlySimpleSections`.
  - `SettingsPanelViewModel.AdvancedShowsMore`: the shown-row count strictly increases, and `core/fft.size` is shown.
  - `SettingsPanelViewModel.VisibilityFlipTogglesRowInPlace`: emitting `VisibilityChanged` for `source.RTL-SDR` `{gain: true}` keeps the same `SettingViewModel` instance and flips `IsShown`.
  - `SettingsPanelViewModel.PinShowsAdvancedRowInSimple` (pin `Radio/stereo`, then Simple → shown; restart with the same store → still shown).
  - `SettingsPanelViewModel.SourceSwitchSwapsSourceRows`.
  - `SettingsPanelViewModel.EmptySectionHidden` (General in Simple, with `app.display` loaded → `IsShown == false`).
  - `SettingsPanelViewModel.SectionOrderPersisted`.
  - `SettingsPanelViewModel.UnknownOwnerSectionAppears` (`Emit(ModulesChanged)` after adding an owner `Recorder` to the fake → a section titled `Recorder`).
- [ ] **Step 2: Run** → FAIL.
- [ ] **Step 3: Implement.** All view-model mutation happens on the dispatcher thread. Backends' `done` callbacks arrive there (`EngineHost` marshals them through `IUiDispatcher`).
- [ ] **Step 4: Run** → PASS.
- [ ] **Step 5: Commit:** `feat(shell): setting/section/panel view-models with optimistic set, echo suppression, pins`

### Task 9: Main, status and notification view-models, frequency text

**Files:**
- Create: `app/src/ZeeSDR.Shell/Text/FrequencyText.cs`, `app/src/ZeeSDR.Shell/Waterfall/DeferredWaterfall.cs`, `app/tests/ZeeSDR.Shell.Tests/DeferredWaterfallTests.cs`, `app/src/ZeeSDR.Shell/ViewModels/{MainViewModel.cs,VfoTracker.cs,StatusBarViewModel.cs,NotificationCenter.cs,BookmarksViewModel.cs}`, `app/tests/ZeeSDR.Shell.Tests/Fakes/FakeWaterfall.cs` (records every `IWaterfall` call; `PaletteNames` = the 7 built-ins), `app/tests/ZeeSDR.Shell.Tests/{FrequencyTextTests.cs,VfoTrackerTests.cs,MainViewModelTests.cs,StatusBarViewModelTests.cs,NotificationCenterTests.cs,BookmarksViewModelTests.cs}`
- Modify: `app/src/ZeeSDR.Shell/Text/ValueText.cs` (use `FrequencyText.Short`)

**Interfaces:**
- Consumes: Tasks 3–8. `IWaterfall` is faked in tests by `FakeWaterfall`.
- Produces:
  - `FrequencyText.TryParse(string text, out double hz) -> bool` (P20), `FrequencyText.Toolbar(double hz) -> string` (`"100.300 000 MHz"`), `FrequencyText.Short(double hz) -> string`.
  - `VfoTracker`:
    - `bool Apply(string vfoObjectJson)` (an upsert or `{"name","removed":true}`) and `void Replace(string listJson)`.
    - `VfoState? Selected`, with `VfoState(string Name, double OffsetHz, double BandwidthHz, double MinBw, double MaxBw, double SnapInterval, int Reference, bool BandwidthLocked, bool Selected)`.
    - `IReadOnlyDictionary<string, VfoState> All`.
  - `RunState { Stopped, Starting, Running, Stopping }`.
  - `ShellNotification(string Id, NotificationSeverity Severity, string Title, string Message, IReadOnlyList<NotificationAction> Actions)`, `NotificationAction(string Label, Func<Task> Execute)` and `NotificationSeverity { Informational, Success, Warning, Error }`.
  - `NotificationCenter` with `ObservableCollection<ShellNotification> Visible` (at most 3, newest first, one per id), `Show(ShellNotification n)` and `Dismiss(string id)`.
  - `StatusPriority { Tip, Info, Coaching, Warning }`.
  - `DeferredWaterfall : IWaterfall` (`ZeeSDR.Shell/Waterfall/DeferredWaterfall.cs`, per the shared contract and P23). All its members are called on the UI thread.
    - It keeps the latest `DisplaySettings`, the shown bookmarks, the band-plan JSON, and the palette JSONs: persisted ones from `AddPersistedPalette`, plus every successful `ImportPalette` call.
    - While detached, `PaletteNames` returns `Aurora, Ember, Ocean, Viridis, Turbo, Grayscale, Cividis` followed by the stored palette names (the `"name"` field), so the display schema can list them before the renderer exists. `ImportPalette` stores the JSON and returns the index it will have, `SnapshotAsync` returns `EngineStatus.Unavailable` and `ResetView` does nothing.
    - `Attach(real)` calls `real.ImportPalette` for every stored palette in order, then `ApplyDisplay`, `SetBookmarks` and `SetBandPlan` with the latest values. After that every call is forwarded.
    - `Detach()` stops forwarding.
  - `StatusBarViewModel(IUiDispatcher ui, TimeProvider time)`. Its timer callbacks (message expiry, CPU sampling) post their bodies to `ui`:
    - `string SignalText`: `"Signal −42 dB · SNR 31 dB"` from the selected VFO's `signalDbfs`/`snrDb` (`0` decimals for the signal, `0` for SNR). `"Signal —"` when null.
    - `bool OverloadVisible`: `overloadFraction > 0.01` for the selected source.
    - `string SourceText`: `"RTL-SDR · 2.4 MS/s"`, or `"File · 1.024 MS/s · stopped"`.
    - `string CpuText`: process CPU %, sampled every 2 s through `Process.TotalProcessorTime` / `Environment.ProcessorCount`.
    - `string? Message` and `PostMessage(string text, StatusPriority p, TimeSpan? duration)`: a higher or equal priority replaces; it expires after `duration`.
    - Default tip: `"Tip: scroll on the waterfall to zoom"`.
  - `MainViewModel : ObservableObject`, constructor `(IEngineClient engine, SettingsCatalog catalog, SettingsSync sync, SettingsPanelViewModel panel, AppSettingsStore store, BookmarkStore bookmarks, IWaterfall waterfall, BandPlanNames bandPlans, IUiDispatcher ui, TimeProvider time)`. In the app, `waterfall` is the composition's `DeferredWaterfall`. `BandPlanNames` is a `Func<IReadOnlyList<string>>` delegate type (Task 10's `BandPlanCatalog.Names` in the app; a fixed list in tests).
    - Observable: `ObservableCollection<string> Sources`, `string? SelectedSource`, `RunState RunState`, `double TunedHz`, `string TunedText`, `bool CenterLocked`, `SettingViewModel? Mode` (the selected VFO owner's `mode`), `Tier Tier`, `bool IsEngineBusy`, `bool IsSourceSwitching`.
    - Child view-models: `SettingsPanelViewModel Panel`, `StatusBarViewModel Status`, `NotificationCenter Notifications`, `BookmarksViewModel Bookmarks`.
    - `Task<StartupResult> InitializeAsync(StartupOptions o)`, with `StartupOptions(string EngineConfigDir, string ModulesDir, string? Source, string? IqFile)` and `StartupResult(bool Ok, string Title, string Message)`. It runs, in order:
      1. `engine.InitAsync`
      2. `sync.LoadAllAsync`
      3. sources and the selected source
      4. `--source`/`--iq-file` applied. For an IQ file: select `File`, set `source.File/float32` to `false`, then set `source.File/path`, as the demo does, so a stored float32 setting can't misread a 16-bit WAV.
      5. VFOs, centre, telemetry
      6. Insert the `app.display` owner: `catalog.ReplaceOwner("app.display", AppDisplaySchema.Build(waterfall.PaletteNames, bandPlans(), store.Current.Display))`. Then push display, bookmarks and band plan from the store to `waterfall`. The owner is rebuilt the same way whenever `PaletteNames` or the band-plan names change (after an import).

      It does not auto-start.
    - Commands: `IAsyncRelayCommand StartStopCommand` (ignored unless `Stopped`/`Running`), `Task SelectSourceAsync(string name)` (stops first if running, then selects; `IsSourceSwitching` is true meanwhile and disables the source picker and Start), `Task<string?> SubmitFrequencyAsync(string text)` (null on success, else an error message for the box), `Task<EngineResult> TuneAsync(double hz)` (`TuneVfoAsync(selected?.Name, hz)`), `Task SetTierAsync(Tier t)`.
    - `Task ShutdownAsync(TimeSpan timeout)`: store flush, then `engine.ShutdownAsync`.
    - 1d events: `SourceStarted`, `SourceStopped(string reason)`, `OverloadChanged(bool)`, `TelemetryUpdated(SettingId, JsonElement)`.

    Rules:
    - `TunedHz = centre + Selected.OffsetHz` (centre alone without a VFO).
    - `REJECTED` from a tune while `CenterLocked` → the message `"This recording covers <lo>–<hi>"` (from centre ± band/2, where band is the last `effectiveSampleRate`).
    - `DEVICE_LOST` with a bare source owner → `RunState = Stopped`, notification `device-lost` (Warning, title `"<source> disconnected"`, message = payload `message`, actions `"Start again"` → `StartStopCommand`), status message Warning.
    - `DEVICE_LOST` with owner `sink.*` → notification `audio-output` (Informational, `"Can't play sound on this output"`, payload message, action `"Audio settings"` → `Panel.Reveal(new SettingId(owner, "device"))`). `RunState` is unchanged.
    - Start failure → `start-failed` (Error, title `"Couldn't start <source>"`, message = engine message, action `"Try again"`).
    - A successful start dismisses `device-lost` and `start-failed`.
    - `LOG` level error → `Status.PostMessage(text, Warning, 8 s)`.
    - `BusyChanged(true)` → `IsEngineBusy` and `Status.PostMessage("The radio engine is busy…", Warning, null)`.
  - `BookmarksViewModel(BookmarkStore store, MainViewModel? owner)`:
    - `ObservableCollection<Bookmark> Items` (shown lists).
    - `IAsyncRelayCommand<Bookmark> TuneCommand`: tune, then set `mode` and `bandwidth` on the selected VFO owner when the bookmark has them, then push `Shown` to `IWaterfall.SetBookmarks` on change.
    - `IRelayCommand AddCurrentCommand`: the name is `FrequencyText.Short(TunedHz)` plus the mode.
    - `IRelayCommand<Bookmark> RemoveCommand`.

- [ ] **Step 1: Write failing tests:**
  - `FrequencyText.Parses` (data rows):
    - `100.3` → 100 300 000; `100,3` → 100 300 000; `145.5 MHz` → 145 500 000; `7074k` → 7 074 000; `7.074M` → 7 074 000
    - `1.2G` → 1 200 000 000; `100300000` → 100 300 000; `100 300 000` → 100 300 000; `100,300,000` → 100 300 000; `  98.5mhz ` → 98 500 000
    - `12_500 Hz` → 12 500
    - Rejected: `abc`, `-5`, `1e13`, `NaN`, `""`, `1.2.3`
  - `FrequencyText.Toolbar` (the separators are U+0020, asserted exactly; `100300000` → `"100.300 000 MHz"`, `7074000` → `"7.074 000 MHz"`, `1296000000` → `"1296.000 000 MHz"`) and `FrequencyText.Short` (`100300000` → `"100.3 MHz"`, `12500` → `"12.5 kHz"`, `150000` → `"150 kHz"`, `950` → `"950 Hz"`).
  - `VfoTracker.RemovedDropsVfo`, `VfoTracker.SelectedFollowsFlag`.
  - `MainViewModel.InitializeLoadsSourcesAndFrequency` (`TunedText == "100.000 000 MHz"` from the fake's centre 100 MHz plus VFO 0).
  - `MainViewModel.SlowStartKeepsUiResponsiveAndIgnoresRepeats` (`StartDelay = 2 s` fake time):
    - `RunState == Starting`.
    - Executing the command 3 more times issues only 1 `StartAsync` call.
    - `QueueDispatcher.RunAll()` returns at once (nothing blocks the dispatcher).
    - After the delay, `Running`.
  - `MainViewModel.DeviceLostShowsNotificationAndStops`: `Emit(DeviceLost "RTL-SDR" {"message":"unplugged","code":-1})` + `SourceStopped {"reason":"lost"}` → `RunState == Stopped`, `Notifications.Visible[0].Id == "device-lost"`, and `Status.SignalText == "Signal —"` once telemetry nulls arrive.
  - `MainViewModel.SinkDeviceLostIsInformationalOnly` (`Running` stays `Running`, notification `audio-output`).
  - `MainViewModel.StartAfterDeviceLostClearsNotification`.
  - `MainViewModel.LockedCentreTuneOutsideBandExplains`: the fake returns `Rejected` → `SubmitFrequencyAsync("120")` returns text containing `covers`.
  - `MainViewModel.SubmitFrequencyRejectsGarbage` (`"abc"` → `"Type a frequency like 100.3 or 7074k"`, no engine call).
  - `MainViewModel.SourceSwitchStopsFirst` (`Calls` order `StopAsync`, `SelectSourceAsync`).
  - `MainViewModel.TierToggleWritesCoreUiTier` (`SetValueAsync("core", "ui.tier", "\"advanced\"")`, the JSON text).
  - `MainViewModel.IqFileSetsFloat32FalseBeforePath` (`Calls` order `SelectSourceAsync(File)`, `SetValueAsync(source.File, float32, "false")`, `SetValueAsync(source.File, path, …)`).
  - `MainViewModel.InitializeInsertsAppDisplayOwner` (the catalog has `app.display/palette` with 7 options from `FakeWaterfall`).
  - `DeferredWaterfall.ReplaysOnAttach`: before `Attach`, call `ApplyDisplay`, `SetBookmarks`, `SetBandPlan`, `AddPersistedPalette(p1)` and `ImportPalette(p2)`. `Attach(fake)` then records `ImportPalette(p1)`, `ImportPalette(p2)`, `ApplyDisplay`, `SetBookmarks`, `SetBandPlan`, in that order, with the latest values.
  - `DeferredWaterfall.DetachedDefaults` (7 built-in names plus the stored names, and `SnapshotAsync` → `Unavailable`).
  - `StatusBarViewModel.ExpiryPostsToUiThread` (an expired message stays until `QueueDispatcher.RunAll()`).
  - `MainViewModel.ModeFollowsSelectedVfoOwner`.
  - `StatusBarViewModel.MessagePriorityAndExpiry`.
  - `StatusBarViewModel.OverloadOnlyForSelectedSource`.
  - `NotificationCenter.OnePerIdMaxThree`.
  - `BookmarksViewModel.TuneSetsModeAndBandwidth`.
  - `BookmarksViewModel.AddCurrentPersists`.
- [ ] **Step 2: Run** → FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** → PASS.
- [ ] **Step 5: Commit**, push and check CI: `feat(shell): main/status/notification/bookmark view-models, frequency parsing and formatting`

### Task 10: Command palette

**Files:**
- Create: `app/src/ZeeSDR.Shell/Palette/{FuzzyMatcher.cs,PaletteItem.cs,PaletteProvider.cs}`, `app/src/ZeeSDR.Shell/ViewModels/PaletteViewModel.cs`, `app/tests/ZeeSDR.Shell.Tests/{FuzzyMatcherTests.cs,PaletteProviderTests.cs,PaletteViewModelTests.cs}`

**Interfaces:**
- Consumes: Tasks 5–9. Band plans are parsed from `bandplans\*.json` (SDR++ format) by `BandPlanCatalog`, which this task adds in `Palette/PaletteProvider.cs`.
- Produces:
  - `FuzzyMatcher.Score(string query, string text) -> int?` (null = no match). The algorithm:
    - Case-insensitive and diacritic-insensitive (`string.Normalize(FormD)` with marks stripped).
    - The query is split on whitespace, and every token must match as a subsequence of the text.
    - Each token scores the best of its subsequence alignments (greedy left-to-right from each start position):
      - +10 per matched character
      - +15 when it is at a word start (text start, after a space, `.`, `/`, `-`, `_`, or a lower→upper transition)
      - +8 per character continuing a consecutive run
      - −1 per skipped character between matches, capped at −20 per token
    - The total gets +50 when the whole query equals the text, and +25 when the text starts with the query.
  - Item scoring in `PaletteProvider`: `FuzzyMatcher.Score(query, item.Title)` when the title matches (the +50/+25 bonuses apply to the title only). Otherwise `FuzzyMatcher.Score(query, item.SearchText)` without those bonuses. No match on either drops the item.
  - `PaletteItemKind { Frequency, Mode, Setting, Option, Action, Bookmark, Band }`.
  - `PaletteItem(PaletteItemKind Kind, string Title, string Subtitle, string SearchText, int KindRank, Func<Task> Execute, SettingId? Setting = null)`. `KindRank` is the tie order of P13: Frequency 0, Mode 1, Setting 2, Option 3, Action 4, Bookmark 5, Band 6.
  - `BandPlanCatalog(string shippedDir, string importedDir, Action<string> log)`: `IReadOnlyList<string> Names`, `BandPlan? Get(string name)`, `string? RawJson(string name)` (for `IWaterfall.SetBandPlan`). `BandPlan(string Name, IReadOnlyList<Band> Bands)` and `Band(string Name, string Type, double StartHz, double EndHz)`. Untrusted limits apply (Global Constraints), and an invalid file is skipped with a log line.
  - `PaletteProvider(MainViewModel main, SettingsCatalog catalog, SettingsPanelViewModel panel, BandPlanCatalog bands, IReadOnlyList<PaletteAction> actions)`, with `PaletteAction(string Title, string Keywords, Func<Task> Execute)`, and `IReadOnlyList<PaletteItem> Search(string query, int max = 50)`. Items:
    - **Frequency:** `FrequencyText.TryParse(query)` → `"Tune to " + Toolbar(hz)` (KindRank 0, always first when parsed).
    - **Modes:** each option of `main.Mode` → `"Mode: WFM"`, subtitle the option help.
    - **Settings:** every catalog setting with `Visible == true`, `!ReadOnly` and a section, plus app-owner settings.
      - Title is the label. Subtitle is `"<Section> · <Group> · <current value text>"` + `" · Advanced"` when advanced.
      - SearchText is label + group + section + help.short + unit + option labels.
      - Execute → `panel.Reveal(id)`. An advanced setting while in Simple → `panel.RevealAdvanced(id)` (raises `AdvancedRevealRequested(SettingViewModel)`, so the view offers "Pin to Simple" / "Show Advanced").
    - **Options:** each enum option of a simple-tier enum that passes the same filter as Settings (visible, not readOnly, mapped to a section) → `"<Label>: <Option label>"`, executing a set. `Radio/mode` and `core/ui.tier` therefore produce no Option items, because the toolbar owns them.
    - **Bookmarks:** `"Tune to <name>"` with subtitle `Short(freq)`.
    - **Bands:** each band of the active plan → `"<Band name>"` with subtitle `"<type> · <lo>–<hi>"`. SearchText adds synonyms by type: `aviation`/`aircraft` → "airband aircraft aviation planes"; `marine` → "marine boats ships"; `amateur*` → "ham amateur"; `broadcast` → "broadcast radio stations music"; `satellite*` → "satellite weather"; `PMR` → "pmr walkie talkie". Executing tunes to the band centre.

    Ranking is by score descending, then `KindRank`, then title with `StringComparer.OrdinalIgnoreCase`. An empty query returns the actions plus the 8 most recent palette choices (kept in memory).
  - Built-in `PaletteAction`s, registered by `ShellComposition` in Task 12:
    - Start / Stop (`"start stop play run"`)
    - `"Show only the essential settings (Simple)"`, `"Show all settings (Advanced)"`
    - `"Import settings from SDR++…"`
    - `"Save a snapshot of the waterfall"` (writes `Pictures\ZeeSDR\ZeeSDR-YYYYMMDD-HHMMSS.png`)
    - `"Hide the spectrum"` / `"Show the spectrum"`
    - `"Zoom out to the whole band"` (`IWaterfall.ResetView`)
    - `"Add a bookmark here"`
    - `"Open the settings folder"`
    - `"About ZeeSDR"`
  - `PaletteViewModel(PaletteProvider p)` with `string Query`, `ObservableCollection<PaletteItem> Results`, `int SelectedIndex`, `bool IsOpen`, `Open()`, `Close()`, `MoveSelection(int delta)` (wraps) and `Task ExecuteSelectedAsync()` (closes first, then executes, so the palette never covers a revealed control).

- [ ] **Step 1: Write failing tests:**
  - `FuzzyMatcher.SubsequenceRequired` (`"gn"` matches `"Gain"`, `"ng"` doesn't).
  - `FuzzyMatcher.WordStartBeatsMiddle` (`"gm"` scores `"Gain mode"` above `"Logarithm"`).
  - `FuzzyMatcher.DiacriticsIgnored` (`"zoe"` matches `"Zoë"`).
  - `FuzzyMatcher.MultiTokenAllMustMatch`.
  - `PaletteProvider` results against the fixture (Simple, File selected, General band plan from `engine/sdrpp/root/res/bandplans/general.json` copied in as a fixture):
    - `"100.3"` → first item `Frequency` `"Tune to 100.300 000 MHz"`.
    - `"wfm"` → first `Mode: WFM`, and exactly one result titled `Mode: WFM` (there is no duplicate Option item).
    - `"gain"` with File selected → no `Setting` result (the RTL-SDR's settings are in no section while File is selected). With `SelectedSource = "RTL-SDR"`, the first result is the `Setting` `Gain mode` (`gain` itself is engine-invisible while the mode is auto). After a `VisibilityChanged` `{gain: true}` on `source.RTL-SDR`, the first result is `Gain`.
    - `"airband"` → first `Band` `"Air Band Voice"`, ahead of `"Air Band VOR/ILS"` by the case-insensitive title tie-break.
    - `"squelch"` → contains `Squelch` (enable toggle), with subtitle containing `Radio`.
    - `"fft"` → `FFT size`, whose subtitle ends `· Advanced`.
    - `""` → only actions.
    - `"xyzzy"` → empty.
  - `PaletteProvider.HiddenSettingsExcluded` (`Radio/stereo` absent when `mode=NFM`, using `Visible` from a `VisibilityChanged`).
  - `PaletteViewModel.EnterExecutesAndCloses`.
  - `PaletteViewModel.ArrowsWrap`.
  - `PaletteViewModel.AdvancedSettingInSimpleRequestsAdvancedReveal`.
- [ ] **Step 2: Run** → FAIL.
- [ ] **Step 3: Implement.** Search runs synchronously on the UI thread. `PaletteProvider.SearchIsFast` checks the speed over the fixture × 5 (about 500 items): one warm-up search, then the median of 20 `Stopwatch` timings must be under 25 ms when the `CI` environment variable is set, and under 5 ms otherwise.
- [ ] **Step 4: Run** → PASS.
- [ ] **Step 5: Commit:** `feat(shell): command palette (fuzzy search over settings, actions, frequencies, modes, bookmarks, bands)`

### Task 11: SDR++ import

**Files:**
- Create: `app/src/ZeeSDR.Shell/Import/{SdrppImporter.cs,SdrppMaps.cs,ImportPlan.cs,ImportApplier.cs}`, `app/src/ZeeSDR.Shell/ViewModels/ImportViewModel.cs`, `app/tests/ZeeSDR.Shell.Tests/{SdrppImporterTests.cs,ImportApplierTests.cs,ImportViewModelTests.cs}`, `app/tests/ZeeSDR.Shell.Tests/Fixtures/sdrpp-basic/{config.json,radio_config.json,rtl_sdr_config.json,audio_sink_config.json,frequency_manager_config.json,res/bandplans/myplan.json,res/colormaps/mycolors.json}`, `app/tests/ZeeSDR.Shell.Tests/Fixtures/sdrpp-hostile/**`, `app/tests/ZeeSDR.Native.Tests/ImportTargetsTests.cs`

**Interfaces:**
- Consumes: Tasks 3, 5, 7, 10 (`BandPlanCatalog` limits).
- Produces:
  - `ImportOp(SettingId Target, string JsonValue, string From, ImportCategory Category)` with `ImportCategory { Radio, Source, Audio, Display, General }`.
  - `ImportPlan`:
    - `IReadOnlyList<ImportOp> Ops`
    - `IReadOnlyList<BookmarkList> Bookmarks`
    - `IReadOnlyList<(string Name, string Json)> BandPlans`
    - `IReadOnlyList<(string Name, string Json)> Palettes`
    - `DisplayPrefsPatch? Display` (nullable fields: `PaletteName`, `MinDb`, `MaxDb`, `BandPlan`, `BandStrip`)
    - `IReadOnlyList<string> Warnings`
    - `string RadioMode` (the selected demod, applied last), `string? Source`
    - `double? CenterHz` (from `config.json` `frequency`)
    - `bool IsSdrppFolder` (false when `config.json` is missing; such a plan has no ops and one warning)
    - `IReadOnlyList<string> ReadPaths` (every path the importer opened; for tests)
  - `SdrppImporter.Read(string folder, ImportTargets targets) -> ImportPlan`. It is synchronous and does blocking I/O, so callers run it in `Task.Run` (P27). The rules:
    - Any file or directory with `FileAttributes.ReparsePoint` is skipped with the warning `"skipped a link: <name>"`. This applies to the folder's own JSON files, `res`, `res\bandplans`, `res\colormaps` and their entries.
    - It reads at most 256 band-plan files and 64 colormap files, warning when it stops early. `ImportTargets(IReadOnlyList<string> Sources, IReadOnlyDictionary<SettingId, SettingDescriptor> Schema, IReadOnlyList<string> ShippedBandPlans, IReadOnlyList<string> PaletteNames)` lets ops be validated before they are offered: unknown target or wrong type → warning, not op. Every file is read with `AtomicFile.ReadAllTextBounded` and `MaxDepth = 64`. A missing file adds no warning; an unreadable file adds a warning. It never throws for content.
  - `SdrppMaps` (the exact tables):

    | SDR++ file / key | ZeeSDR target | Conversion |
    |---|---|---|
    | `config.json` `frequency` (number) | none (op on the centre: `ImportPlan.CenterHz`, applied with `zse_tune` → `TuneVfoAsync(null, hz)`) | must be finite, 0..1e12 |
    | `config.json` `fftSize` | `core/fft.size` | number → string option (`65536` → `"65536"`), must be an option |
    | `config.json` `fftRate` | `core/fft.rate` | number, clamped to the descriptor range |
    | `config.json` `fftWindow` | `core/fft.window` | `0` → `"rectangular"`, `1` → `"blackman"`, `2` → `"nuttall"` |
    | `config.json` `centerTuning` | `core/tuning.mode` | `true` → `"center"`, `false` → `"normal"` |
    | `config.json` `source` | selected source | only if it is in `Sources` (bare name) |
    | `config.json` `colorMap` | `Display.PaletteName` | the same name if built in (case-insensitive), else the colormap file whose `"name"` matches → `Palettes` |
    | `config.json` `min`, `max` | `Display.MinDb`, `Display.MaxDb` | finite, `min < max`. Auto-levels stay on |
    | `config.json` `bandPlan`, `bandPlanEnabled` | `Display.BandPlan`, `Display.BandStrip` | the name if shipped or imported |
    | `radio_config.json` `Radio.selectedDemodId` | `RadioMode` | `0` NFM, `1` WFM, `2` AM, `3` DSB, `4` USB, `5` CW, `6` LSB, `7` RAW |
    | `radio_config.json` `Radio.<DEMOD>.bandwidth` | `Radio/bandwidth` (under that demod) | number |
    | `…snapInterval` | `Radio/snapInterval` | integer |
    | `…squelchEnabled` | `Radio/squelchEnabled` | bool |
    | `…squelchLevel` | `Radio/squelchLevel` | number |
    | `…deempMode` | `Radio/deemphasis` | `"None"` → `"none"`, `"22us"`, `"50us"`, `"75us"` unchanged |
    | `…highPass`, `…lowPass`, `…stereo`, `…rds`, `…carrierAgc`, `…agcAttack`, `…agcDecay`, `…noiseBlankerEnabled`, `…noiseBlankerLevel` | the same key | same type |
    | `…FMIFNREnabled` | `Radio/ifNoiseReduction` | bool |
    | `…fmifnrPreset` | `Radio/ifNoiseReductionPreset` | `"NOAA APT"` → `noaa_apt`, `"Voice"` → `voice`, `"Narrow Band"` → `narrow_band` |
    | `…tone` (CW) | `Radio/cwTone` | integer |
    | `…squelchMode` / `…squelchType` | `Radio/squelchMode` | values that are options; others warn |
    | `rtl_sdr_config.json` `device` + `devices[device]` | `source.RTL-SDR/device` | only if it is an option of the schema |
    | `devices[d].sampleRate` | `source.RTL-SDR/sampleRate` | number → string option |
    | `devices[d].directSampling` | `source.RTL-SDR/directSampling` | `0` off, `1` I, `2` Q |
    | `devices[d].ppm`, `biasT`, `offsetTuning`, `rtlAgc` | the same key | same type |
    | `devices[d].tunerAgc` | `source.RTL-SDR/gainMode` | `true` → `auto`, `false` → `manual` |
    | `devices[d].gain` (upstream index) / `gainDb` | `source.RTL-SDR/gain` | index into the R820T table (tenths of a dB): 0, 9, 14, 27, 37, 77, 87, 125, 144, 157, 166, 197, 207, 229, 254, 280, 297, 328, 338, 364, 372, 386, 402, 421, 434, 439, 445, 480, 496 → /10. Out of range → warning. `gainDb` is used as is |
    | `audio_sink_config.json` `Radio.device` | `sink.Radio.Audio/device` | only if it is an option |
    | `audio_sink_config.json` `Radio.devices[device]` (sample rate) | `sink.Radio.Audio/sampleRate` | number → string option |
    | `frequency_manager_config.json` `lists.<name>.{showOnWaterfall, bookmarks.<bm>.{frequency,bandwidth,mode}}` | `Bookmarks` | mode index via the demod table above |
    | `<root>/res/bandplans/*.json` not named like a shipped plan | `BandPlans` | the `BandPlanCatalog` validator |
    | `<root>/res/colormaps/<file>` matching `colorMap` | `Palettes` | kept raw; the renderer validates on import |

    Never read: `modules`, `modulesDirectory`, `moduleInstances`, `vfoOffsets`, `streams`, the File source config, any `path`-like key, or `resourcesDirectory` as a location. `res` is always `<folder>\res`.
  - `ImportApplier(IEngineClient e, AppSettingsStore store, BookmarkStore bm, BandPlanCatalog bands, IWaterfall w, AppPaths paths)` with `Task<ImportReport> ApplyAsync(ImportPlan p, ImportSelection sel, IProgress<string>? progress)`. `ImportSelection(bool Radio, bool Source, bool Audio, bool Display, bool Bookmarks, bool BandPlans)` and `ImportReport(int Applied, int Skipped, IReadOnlyList<string> Lines)`. The order:
    1. Source selection. If the engine is running, it is stopped first and not restarted.
    2. Core and source ops.
    3. Per-demod radio ops, grouped by demod: set `Radio/mode` to the demod, then that demod's ops.
    4. `Radio/mode = RadioMode`.
    5. Audio ops.
    6. The centre frequency.
    7. Files written to `PalettesDir`/`BandPlansDir`, through `ImportApplier.SafeFileName(string name) -> string` (P27):
       - Keep only `[A-Za-z0-9 _.-]`, at most 64 characters, then trim dots and spaces.
       - An empty result becomes `_`.
       - A reserved DOS stem (CON, PRN, AUX, NUL, COM1–COM9, LPT1–LPT9, any case, with or without an extension) gets a `_` prefix.
       - `Path.GetFullPath(target)` must start with the target directory, else the file is skipped with a warning.
       - An existing file is never overwritten: a ` (2)`, ` (3)`… suffix is added.

       Each written palette is also passed to `IWaterfall.ImportPalette` (the `DeferredWaterfall` remembers it), and `MainViewModel` rebuilds the `app.display` owner so the new palette and band-plan names appear.
    8. Display patch, bookmarks merge.

    Each op's failure is reported as a line, not raised.
  - `ImportViewModel(SdrppImporter, ImportApplier, IFilePicker, Func<ImportTargets> targets)`:
    - `string FolderPath`, `IAsyncRelayCommand BrowseCommand`.
    - `IAsyncRelayCommand PreviewCommand`: runs `SdrppImporter.Read` in `Task.Run`, with `bool IsBusy` true meanwhile. It maps `Plan.IsSdrppFolder == false` to `FolderError`.
    - `ImportPlan? Plan`, plus per-category `bool Include*` and `string *Summary` (`"12 radio settings"`, `"34 bookmarks in 2 lists"`, …).
    - `IAsyncRelayCommand ApplyCommand`, `ImportReport? Report`.
    - `string? FolderError`: `"This folder doesn't look like SDR++ — it has no config.json"`.

- [ ] **Step 1: Write the fixtures and failing tests.**
  - **`sdrpp-basic`** is a realistic SDR++ 1.2 Windows folder:
    - `config.json`: `frequency` 98 500 000, `fftSize` 131072, `fftRate` 30, `fftWindow` 1, `centerTuning` false, `source` `"RTL-SDR"`, `colorMap` `"MyColors"`, `min` −100, `max` −20, `bandPlan` `"MyPlan"`, `bandPlanEnabled` true. It also has `modules`, `modulesDirectory` and `resourcesDirectory: "\\\\evil\\share"`.
    - `radio_config.json`: `Radio` with `selectedDemodId` 0 (NFM), and `NFM`/`WFM` blocks with bandwidth 12 500/200 000, squelch on/−60 and `deempMode` `"None"`.
    - `rtl_sdr_config.json`: `device` `"Generic RTL2832U OEM [00000001]"` with `gain` index 20 (→ 37.2 dB), `tunerAgc` false, `ppm` 3, `directSampling` 0.
    - `frequency_manager_config.json`: 2 lists, 5 bookmarks.
    - The `res/` files.
    - A File-source config `file_source_config.json` with `{"path":"C:\\secret.wav"}`.
  - **`sdrpp-hostile`** has:
    - `config.json` of 50 MB (generated at test time, not committed: the fixture folder holds only a `README`, and the test writes the files into a temp copy)
    - `radio_config.json` nested 10 000 deep
    - `rtl_sdr_config.json` with every value of the wrong type
    - `frequency_manager_config.json` with 10 000 bookmarks and `NaN`/`1e300` frequencies
    - `res/bandplans/x.json` with `start > end`
  - Tests:
    - `SdrppImporter.BasicFolderMapsEveryRow`:
      - ops contain `core/fft.size = "131072"`, `core/fft.rate = 30`, `core/fft.window = "blackman"`, `core/tuning.mode = "normal"`
      - `Radio/bandwidth = 12500` under NFM, `Radio/deemphasis = "none"` under NFM
      - `source.RTL-SDR/gainMode = "manual"`, `source.RTL-SDR/gain = 37.2`, `source.RTL-SDR/ppm = 3`, `source.RTL-SDR/directSampling = "off"`
      - `RadioMode == "NFM"`, `CenterHz == 98_500_000`, 5 bookmarks in 2 lists, 1 band plan, 1 palette
      - `Display.MinDb == -100`
      - The device op is absent, with a warning, because the SDR++ device name is not a ZeeSDR `device` option (the real engine lists its own device keys; the fixture lists none).
    - `SdrppImporter.NeverCarriesFileSettingsOrModules`: no op targets a descriptor of type `File`, no op or warning mentions `secret.wav`, no file under `\\evil` is opened (assert via an `IFileSystem`-free check: the importer exposes `ReadPaths` for tests, and every entry starts with the fixture folder), and there is no op for `modules`.
    - `SdrppImporter.HostileFolderYieldsWarningsOnly`: no exception. Warnings mention each bad file, `Bookmarks` holds at most 4096 finite entries, and no band with `start > end` is kept.
    - `SdrppImporter.MissingConfigJsonIsNotSdrpp`: `Read` on an empty dir → `IsSdrppFolder == false`, and `ImportViewModel.PreviewCommand` on it sets `FolderError` to the text above.
    - `SdrppImporter.SkipsReparsePoints`: a directory junction `res` (created with `cmd /c mklink /J`, which needs no admin) pointing outside the fixture → no path under the junction target in `ReadPaths`, plus a `skipped a link` warning.
    - `ImportApplier.SafeFileNameRejectsDeviceNames`: `NUL` → `_NUL`, `com1.json` → `_com1.json`, `..` → `_`, `"a/../b"` → `a..b` (stays inside the directory), `"  x. "` → `x`.
    - `ImportViewModel.PreviewRunsOffUiThread`: an importer stub records the thread it ran on, which is not the test thread, and `IsBusy` was true while it ran.
    - `SdrppImporter.NonAsciiFolderParses` (`…\SDR++ Zoë\` copy of basic).
    - `ImportApplier.AppliesInOrderAndReports`: the FakeEngine `Calls` order is `SelectSourceAsync(RTL-SDR)`, core ops, `SetValueAsync("Radio", "mode", "\"NFM\"")`, NFM ops, mode `"\"WFM\""`, WFM ops, mode `"\"NFM\""`, …. Every JSON value is JSON text; the FakeEngine refuses bare words.
    - `ImportApplier.FailureOfOneOpContinues` (one `OutOfRange` → `Report.Skipped == 1`, the rest applied).
    - `ImportApplier.NeverOverwritesPaletteFiles`.
    - `ImportViewModel.SummariesCountItems`.
    - Native `ImportTargets.MapTargetsExistInRealSchema`: every `SettingId` in `SdrppMaps` exists in the live engine's schema with the expected `SettingType`.
- [ ] **Step 2: Run** → FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** → PASS (Shell and Native filters).
- [ ] **Step 5: Commit:** `feat(shell): SDR++ import (config, radio, RTL-SDR, audio, bookmarks, band plans, colormaps) with preview and safe apply`

### Task 12: Window, toolbar, startup and shutdown, self-test harness

**Files:**
- Create: `app/src/ZeeSDR.App/{Program.cs,CommandLine.cs,AutomationIds.cs}`, `app/src/ZeeSDR.App/Themes/Brand.xaml`, `app/src/ZeeSDR.App/Views/{StartupErrorPage.xaml,StartupErrorPage.xaml.cs,StatusBar.xaml,StatusBar.xaml.cs}`, `app/src/ZeeSDR.App/Services/{WinUiDispatcher.cs,WindowPlacement.cs,PowerWatcher.cs}`, `app/src/ZeeSDR.App/Composition/ShellComposition.cs`, `app/src/ZeeSDR.App/SelfTest/SelfTestRunner.cs`, `app/tests/ZeeSDR.App.Tests/{UiSession.cs,SelfTestTests.cs,UiShellTests.cs,CommandLineTests.cs}`
- Modify: `app/src/ZeeSDR.App/{App.xaml,App.xaml.cs,MainWindow.xaml,MainWindow.xaml.cs,ZeeSDR.App.csproj}` (add `DISABLE_XAML_GENERATED_MAIN`), `app/tests/ZeeSDR.App.Tests/ZeeSDR.App.Tests.csproj` (FlaUI), `app/tests/ZeeSDR.App.Tests/AppOutputTests.cs` (the launch test adds `--mute`)

**Interfaces:**
- Consumes: everything in `ZeeSDR.Shell` and `ZeeSDR.Native`.
- Produces:
  - `CommandLine.Parse(string[] args) -> CommandLine`:
    - `ConfigRoot`, `Adapter` (`"default"`, `"warp"` or an index; default `"default"`), `Source`, `IqFile`, `SelfTestSeconds` (0..600; anything else is an error), `SelfTestOut`, `SimulateEngineFailure` (bool; test-only), `Mute` (`--mute`, test-only: sets `core/stream.Radio.sink` to `"None"` right after init, so tests never play sound; it is not persisted beyond what the engine saves, so tests use throwaway config roots). Task 15 adds `SelfTestImport` (`--self-test-import <folder>`) and Task 16 adds `Screenshot` (`--screenshot <file>`).
    - `IReadOnlyList<string> Errors`. Unknown arguments are errors, shown on the startup error page.
    - `app/tests/ZeeSDR.App.Tests/CommandLineTests.cs` (link-compiles `CommandLine.cs`, which is pure): `CommandLine.ParsesKnownFlags`, `CommandLine.UnknownFlagIsError`, `CommandLine.SelfTestSecondsOutOfRangeIsError`.
  - `Program.Main`: `WinRT.ComWrappersSupport.InitializeComWrappers()`, the single-instance key per P17 and redirection, then `Application.Start`.
  - `AutomationIds` (`const string`):
    - `MainWindow = "ZeeSDR.Main"`
    - toolbar: `StartButton`, `SourcePicker`, `FrequencyBox`, `ModePicker`, `PresetSlot`, `TierToggle`, `PaletteButton`, `SidePanelToggle`
    - `SidePanel`, `WaterfallView`, `StatusBar`, `StatusSignal`, `StatusMessage`
    - `NotificationArea`, `StartupError`, `PaletteBox`, `PaletteResults`
    - `ImportDialog`, `ImportFolderBox`, `ImportPreviewButton`, `ImportApplyButton`
    - setting rows: `"Setting:" + owner + "/" + key`
  - `ShellComposition.Create(CommandLine cl, Window window, DispatcherQueue dq) -> ShellComposition`, which owns every service and view-model. It builds them in this order:
    1. `AppPaths`, `FileLog`, `AppSettingsStore` (loaded), `BookmarkStore` and `BandPlanCatalog(<exe>\bandplans, BandPlansDir)`.
    2. `EngineHost`, and a `DeferredWaterfall` that receives every `PalettesDir\*.json` (at most 32 files, each read with `AtomicFile.ReadAllTextBounded`, sorted by name) through `AddPersistedPalette` (P24).
    3. The catalog, sync and backends, `SettingsPanelViewModel`, and `MainViewModel` with the `DeferredWaterfall` as its `IWaterfall` and `BandPlanCatalog.Names` as its band-plan source (P23).

    It also exposes `DeferredWaterfall Waterfall`, `EngineHost Engine`, `int Adapter`, `RendererHost? Renderer { get; set; }` (set by Task 13) and `Task<StartupResult> Startup` (the `StartAsync` task, which `WaterfallView` awaits).

    `Task<StartupResult> StartAsync()` checks the ABI versions:
    - a `DllNotFoundException` becomes `StartupResult(false, "ZeeSDR couldn't find its radio engine", "<exception message>. Reinstall ZeeSDR.")`
    - a mismatch becomes `StartupResult(false, "ZeeSDR's files don't match", "Engine ABI <v> (expected 2) / renderer ABI <v> (expected 1). Reinstall ZeeSDR.")`

    It then calls `MainViewModel.InitializeAsync`, and applies `--mute`.

    `Task ShutdownAsync()` never blocks the UI thread (the engine join runs on `EngineHost`'s shutdown thread). It runs in this order:
    1. Stop renderer requests and `Waterfall.Detach()`.
    2. `await MainViewModel.ShutdownAsync(20 s)`: store flush, worker `zse_stop` + `zse_shutdown`, `zse_set_event_callback(null)`.
    3. Only if step 2 returned Ok: `Renderer?.Dispose()` on the UI thread. This removes its taps, then calls `zsr_destroy`.
    4. `FileLog` closing line `"shutdown complete"`.

    On `EngineStatus.Timeout` the composition logs `"engine did not stop within 20 s"`, flushes the log, skips the renderer `Dispose` (the dispatcher thread may still be calling taps) and calls `ProcessExit.Terminate(4)`, or `Terminate(3)` under `--self-test`.
  - `MainWindow` layout (§5.3):
    - **Row 0, custom title bar** (`ExtendsContentIntoTitleBar = true`, `SetTitleBar` on a drag region):
      - `≡` side-panel toggle, the brand glyph (`assets/brand/zeesdr-glyph-small.svg` as `SvgImageSource`, copied to output `Assets\`) and "ZeeSDR"
      - Start/Stop button: `▶ Start` / `■ Stop` (`\uE768`/`\uE71A`); a `ProgressRing` plus "Starting…" while `Starting`
      - Source `ComboBox`
      - the frequency box (Task 14's `FrequencyBox`; a `TextBox` placeholder bound to `TunedText` until then) in Cascadia Mono 20 px
      - Mode `ComboBox` bound to `Mode.Options`/`SelectedOption`
      - `PresetSlot`
      - Tier toggle: `RadioButtons`-styled segmented "Simple | Advanced"
      - Palette button `\uE721` with tooltip "Search (Ctrl+K)"
    - **Row 1, the body:** a `Grid` with the side-panel column (width bound to `SidePanelWidth`, 240–520 DIP, collapses to 0) and its resize thumb (a 6 DIP `Rectangle` with `ProtectedCursor` SizeWestEast, persisted on release), then the waterfall area: a Night `Border` + a `WaterfallView` placeholder (Task 13) + a `NotificationArea` `ItemsControl` of `InfoBar`s, top-aligned, max width 640.
    - **Row 2, the status bar** (28 DIP): `SignalText` · overload chip (Magenta `#F472B6` background, text "Overload") · `SourceText` · `CpuText` · `Message`, right-aligned.
    - **Keyboard accelerators:** Ctrl+K palette, Ctrl+L focus frequency, F5 Start/Stop, Ctrl+B side panel, Ctrl+Shift+S snapshot.
    - **Window placement** is restored from `AppSettings.Window` (already sanity-clamped by the store, P26), clamped to a visible `DisplayArea` (index `FindAll()` with `Count`/`[i]`, spike pitfall 4), and saved on close. Minimum size 800×500 DIP.
    - **Closing:** `AppWindow.Closing` cancels the first close, awaits `ShutdownAsync`, then closes (exits) for real.
  - `Brand.xaml`:
    - `Color`/`SolidColorBrush` resources `ZsNight`, `ZsDeep`, `ZsCyan`, `ZsViolet`, `ZsMagenta`, `ZsWarmWhite`
    - `ZsMonoFont` (`Cascadia Mono, Consolas`)
    - `SystemAccentColor` and its `Light1`–`Light3`/`Dark1`–`Dark3` variants overridden per theme (P22) in `ThemeDictionaries`
  - The window's `Title` (and `AppWindow.Title`) stays "ZeeSDR" while the title bar is custom, so taskbar, Alt+Tab and UIA see it.
  - `StartupErrorPage`: a centred icon, title, message (selectable) and buttons "Open log folder" (`Process.Start("explorer.exe", logsDir)`) and "Quit".
  - `PowerWatcher`: `PowerManager.PowerSourceKind` plus its change event → `bool OnBattery`, `event Action? Changed`.
  - `SelfTestRunner(ShellComposition c, CommandLine cl)`: runs after `StartAsync` when `SelfTestSeconds > 0` and writes lines `PASS <step>` / `FAIL <step>: <reason>` and a final `self-test: PASS|FAIL` to `SelfTestOut`. Exit codes: 0 on PASS, 1 on FAIL, 2 on its own deadline, 3 when the engine did not stop (`ProcessExit.Terminate(3)`). Steps in this task:
    - `startup` (StartupResult Ok)
    - `sources` (File and RTL-SDR present)
    - `start` (`StartStopCommand` → `Running` within 10 s)
    - `tune` (`TuneAsync(centre + 200 000)` → `TunedText` changes within 5 s)
    - `tier` (Advanced → the shown-row count increases; back to Simple)
    - `shutdown` (`ShutdownAsync` Ok within 20 s)

    Later tasks append steps. Every step has its own timeout, and the runner's deadline is `SelfTestSeconds`.
  - `UiSession` (tests): `Start(string extraArgs) -> UiSession`, which launches `TestPaths.AppExe` with `--config-root <temp> --adapter warp --mute --iq-file <temp wav> ` + `extraArgs`, attaches FlaUI `UIA3Automation` and waits up to 60 s for `AutomationIds.MainWindow`. It offers `Find(string automationId, TimeSpan)` and `Dispose()`, which closes the window, waits 30 s and kills on timeout. The kill also runs from a `finally` in every test. `UiSession.RequireDesktop()` calls `Assert.Inconclusive("no interactive desktop")` only when `OpenInputDesktop` fails (P18).

- [ ] **Step 1: Write failing tests** (App.Tests; each `[Timeout(180000)]`):
  - `SelfTest.PassesWithFileSource`: run `ZeeSDR.exe --config-root <temp> --adapter warp --mute --iq-file <wav> --self-test 90 --self-test-out <file>` with `Process.WaitForExit(120 s)`, killing on timeout and in `finally`. Exit code 0, and the file's last line is `self-test: PASS`.
  - `SelfTest.EngineFailureShowsErrorPage`: `--simulate-engine-failure --self-test 30 …` → exit 0, and the out file has `PASS startup-error-page`. The runner checks that `StartupErrorPage` is the window content.
  - `SelfTest.BadArgumentsShowErrorPage` (`--frobnicate`).
  - `UiShell.ToolbarControlsExist`: `StartButton`, `SourcePicker`, `FrequencyBox`, `ModePicker`, `TierToggle`, `PaletteButton`, `StatusBar` are found, and `FrequencyBox` text matches `^\d+\.\d{3} \d{3} MHz$` (U+0020 separators, P20).
  - `UiShell.StartButtonStartsAndStops` (Invoke `StartButton` → its name contains `Stop` within 15 s; Invoke again → `Start`).
  - `UiShell.SecondInstanceActivatesFirst`: a second `Process.Start` with the same `--config-root` exits within 15 s, and the first process is still running.
  - `UiShell.WindowPlacementRestored` (resize to 1000×700, close, relaunch → size within 2 px).
- [ ] **Step 2: Run** `scripts/test-app.ps1 -Filter "FullyQualifiedName~ZeeSDR.App.Tests"` → FAIL.
- [ ] **Step 3: Implement.** `WinUiDispatcher` wraps `DispatcherQueue.TryEnqueue`. `HasThreadAccess` maps to `DispatcherQueue.HasThreadAccess`. The adapter from the command line maps `warp` → `ZsrConst.AdapterWarp`, `default` → `AdapterDefault` and an integer → that index (Task 13 uses it).
- [ ] **Step 4: Run** → PASS. Run `AppOutput.*` again → PASS.
- [ ] **Step 5: Commit:** `feat(app): main window, title-bar toolbar, status bar, startup error page, orderly shutdown, single instance, self-test harness`

### Task 13: Waterfall hosting and input

**Files:**
- Create: `app/src/ZeeSDR.App/Controls/{WaterfallView.xaml,WaterfallView.xaml.cs,WaterfallPanel.cs}`, `app/src/ZeeSDR.Native/Render/PointerMapping.cs` (pure, with its two enums), `app/tests/ZeeSDR.App.Tests/UiWaterfallTests.cs`, `app/tests/ZeeSDR.Native.Tests/PointerMappingTests.cs`
- Modify: `app/src/ZeeSDR.App/MainWindow.xaml`, `app/src/ZeeSDR.App/AutomationIds.cs` (adds `Stats`), `app/src/ZeeSDR.App/Composition/ShellComposition.cs`, `app/src/ZeeSDR.App/SelfTest/SelfTestRunner.cs`

**Interfaces:**
- Consumes: Task 4 `RendererHost.CreateForPanel`, Task 12 composition.
- Produces:
  - `WaterfallPanel : SwapChainPanel`, with `void SetCursor(int zsrCursor)`, which sets `ProtectedCursor = InputSystemCursor.Create(shape)` with ARROW → Arrow, CROSS → Cross, SIZE_WE → SizeWestEast, SIZE_NS → SizeNorthSouth, HAND → Hand, GRAB → SizeAll.
  - `WaterfallView : UserControl` (`IsTabStop = true`, `AutomationProperties.Name` "Waterfall", `AutomationId` `WaterfallView`), which hosts a `WaterfallPanel`.
    - **On `Loaded`** (P23), in this order:
      1. `await composition.Startup`; if it failed, do nothing (the error page is shown).
      2. Compute physical px = `round(ActualSize × CompositionScaleX/Y)`, call `RendererHost.CreateForPanel(engine, ui, ((IWinRTObject)panel).NativeObject.ThisPtr, w, h, CompositionScaleX, adapter)` on the UI thread, and store it in `composition.Renderer`.
      3. `await renderer.SyncFromEngineAsync()` (engine initialised by now).
      4. `composition.Waterfall.Attach(renderer)`, which replays persisted and imported palettes, then display, bookmarks and band plan.

      A second `Loaded` (re-templating) reuses the existing renderer.
    - **`SizeChanged` / `CompositionScaleChanged`** → `Resize` (physical px).
    - **`Visibility`, `XamlRoot.IsHostVisible` and window minimise** → `SetVisible`.
    - **`Unloaded`** → nothing; disposal is owned by `ShellComposition.ShutdownAsync`.
    - **Pointer events** (`Pressed`, `Moved`, `Released`, `Exited` → LEAVE, `WheelChanged`, `CaptureLost` and `Canceled` → CANCEL) are mapped by `PointerMapping`. On a left press it calls `CapturePointer`, and on `LostFocus` during a press it sends CANCEL (header contract).
    - **`KeyDown`/`KeyUp`** → `Key`; arrows, `+`/`-`, `Add`/`Subtract` are marked handled.
    - **`ManipulationMode = Scale | TranslateX`** for touch, with `ManipulationDelta` → `Manipulation(delta.Scale, delta.Translation.X × scale, position × scale)`.
    - `CursorRequested` → `panel.SetCursor`. `SplitRequested` → `AppSettings.Display.SpectrumHeight` (through `AppDisplayBackend`, so the Display panel shows it).
    - **`DeviceLost`** → `TryRecover()` at once, then after 1, 2 and 4 s (a `DispatcherQueueTimer`). After 4 failures, show the `render-device` notification ("The waterfall stopped because the graphics driver restarted.", action "Retry").
    - **Display re-applied** when `ActualThemeChanged` fires (theme), when `PowerWatcher.Changed` fires (bloom) and when `app.display` changes.
  - `AutomationIds.Stats = "ZeeSDR.Stats"`: a collapsed-size (1×1 DIP, transparent) `TextBlock` in `WaterfallView` whose `AutomationProperties.Name` is `frames=<FramesRendered> ingested=<FftFramesIngested>`, refreshed every second, for the UI tests.
  - `ZeeSDR.Native.Render.PointerMapping` (public, pure; tested in Native.Tests). The App only translates a WinUI `PointerPoint`/`PointerRoutedEventArgs` into these arguments: `PointerMapping.ToNative(PointerKind kind, PointerDeviceKind device, uint id, double xDip, double yDip, double scale, int button, bool shift, bool ctrl, bool alt, int wheelDelta, bool horizontal, ulong timestampUs) -> ZsrPointerEvent`, with:
    - `x = (float)(xDip × scale)`
    - a WHEEL kind becomes `HWHEEL` when `horizontal`
    - `ZSR_MOD_SHIFT = 1`, `CTRL = 2`, `ALT = 4`
    - `struct_size = 48`

    `PointerKind`/`PointerDeviceKind` are plain public enums in the same Native file (`Touchpad` → `ZSR_DEV_TOUCHPAD`).
  - `SelfTestRunner` steps added:
    - `waterfall-frames` (`Stats().FftFramesIngested > 0 && FramesRendered > 0` within 10 s)
    - `waterfall-resize` (window `ResizeClient` to 900×600 → `Stats().HistoryWidth > 0`, no exception, frames keep rising)
    - `waterfall-minimise` (`Minimize` then `Restore` → frames resume within 3 s)
    - `waterfall-snapshot` (`SnapshotAsync` to `<config-root>\snap ζ.png` → a PNG signature)

- [ ] **Step 1: Write failing tests:**
  - `PointerMapping.ScalesToPhysicalPixels` (x 100 DIP at 1.5 → 150).
  - `PointerMapping.HorizontalWheel` (kind 6).
  - `PointerMapping.ModifiersBits` (shift+alt → 5).
  - `PointerMapping.StructSize48`.
  - `UiWaterfall.DoubleClickTunes`: FlaUI double-clicks at 70 % of the `WaterfallView` width, vertical centre → `FrequencyBox` text changes within 5 s, to a value above the initial one.
  - `UiWaterfall.WheelZoomKeepsRunning`: 3 wheel notches over the waterfall → no crash, the app still responds (`StartButton` found) and the self-test-style stats query (the hidden `ZeeSDR.Stats` automation element whose `Name` holds `frames=<n>`, updated every second by `WaterfallView`) increases.
  - `SelfTest.PassesWithFileSource` now includes the 4 new steps, plus a `waterfall-attached` step (`composition.Waterfall.IsAttached` within 10 s of startup).
- [ ] **Step 2: Run** → FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the App tests and the Native tests → PASS.
- [ ] **Step 5: Commit**, push and check CI: `feat(app): SwapChainPanel waterfall host (DPI, resize, visibility, pointer/touch/keys, cursor, device-loss recovery)`

### Task 14: SettingsRenderer and side panel

**Files:**
- Create: `app/src/ZeeSDR.App/Controls/{SettingRow.xaml,SettingRow.xaml.cs,FrequencyBox.xaml,FrequencyBox.xaml.cs,SettingTemplates.xaml,SettingTemplateSelector.cs}`, `app/src/ZeeSDR.App/Views/{SidePanel.xaml,SidePanel.xaml.cs}`, `app/src/ZeeSDR.App/Services/{FilePickerService.cs,ShellServices.cs}`, `app/tests/ZeeSDR.App.Tests/UiSettingsTests.cs`
- Modify: `app/src/ZeeSDR.App/MainWindow.xaml` (side panel, real `FrequencyBox` in the toolbar), `app/src/ZeeSDR.App/SelfTest/SelfTestRunner.cs`

**Interfaces:**
- Consumes: Task 8 view-models, Task 9 `FrequencyText`, Task 12 window.
- Produces:
  - `SettingTemplateSelector : DataTemplateSelector`, which maps `SettingViewModel.Kind` to one `DataTemplate` per `ControlKind` in `SettingTemplates.xaml`. `Unsupported` maps to an empty template.

    | Kind | Control | Details |
    |---|---|---|
    | Toggle | `ToggleSwitch` | `IsOn` ↔ `BoolValue`, empty On/Off content (label in the row) |
    | Number | `NumberBox` | `SpinButtonPlacementMode="Compact"`, `SmallChange = Step`, `ValidationMode="Disabled"` and no `Minimum`/`Maximum`: the engine validates, and a refusal shows inline (P16). The range is the placeholder text (`"1–1000000000"`). Commit on Enter and lost focus |
    | Slider | `Slider` + value `TextBlock` (`ValueText`, Cascadia Mono) | `StepFrequency`, `Minimum`/`Maximum` |
    | Percent | `Slider` 0..100, step 1, + `ValueText` | |
    | Choice | `ComboBox` | `Options` with `DisplayMemberPath="Label"`. When empty, a `TextBlock` with `EmptyStateText` replaces it |
    | Segmented | `RadioButtons` | `MaxColumns = Options.Count`, `ItemsSource = Options` |
    | Frequency | `FrequencyBox` | |
    | Text | `TextBox` | commit on Enter and lost focus |
    | File | read-only `TextBox` (path, middle-trimmed) + "Browse…" `Button` (`BrowseCommand`) | |
    | Action | `Button` | `Content = Label`, `InvokeCommand`, `ProgressRing` while `IsBusy` |
    | Color | `Button` with a 16×16 swatch | `Flyout` with a `ColorPicker` (`IsAlphaEnabled` when the value has 8 hex digits); commits on flyout close |
    | Readout | `TextBlock` | `ValueText`, Cascadia Mono, secondary foreground |
  - `SettingRow : UserControl`:
    - `Label` (`Body` text) + `HelpSlot` `ContentPresenter` + a pin `ToggleButton` (`\uE718`, visible when `CanPin` and Advanced, or `IsPinned`) + the control.
    - A red `Error` `TextBlock` (`SystemFillColorCriticalBrush`) below, collapsed when null.
    - `Visibility` bound to `IsShown`. `AutomationProperties.AutomationId = "Setting:" + Id`, `Name = Label` and `HelpText = Help.Short`.
    - F1 → `ShellServices.HelpPresenter?.Show(vm, this)`.
    - Layout: the label above the control for Slider, Percent, Choice, Text, File and Frequency; label left and control right for Toggle, Number, Segmented, Action, Color and Readout.
  - `FrequencyBox : UserControl` (used in the toolbar and by Frequency rows):
    - `double Value` (DP), `double Minimum`, `double Maximum`, `bool IsToolbar`.
    - `event TypedEventHandler<FrequencyBox, double> Committed`.
    - Display: `FrequencyText.Toolbar` when `IsToolbar`, else `Short`.
    - Editing: Enter commits through `FrequencyText.TryParse`; Escape reverts.
    - Up/Down arrows step by the digit under the caret in toolbar mode (SDR++ habit), otherwise by `Step`. The mouse wheel over a digit does the same (expert speed, anti-goal §2).
    - Invalid input shows a red border and the parse message (`"Type a frequency like 100.3 or 7074k"`), with no engine call.
    - In the toolbar, `Committed` → `MainViewModel.SubmitFrequencyAsync`, and a non-null return shows that text in a `TeachingTip`-free inline error below the box for 4 s.
  - `SidePanel : UserControl`:
    - A `ScrollViewer` holding a `ListView` (`CanReorderItems`, `AllowDrop`, `ReorderMode` enabled) of `SectionViewModel`, each an `Expander` (header: glyph + title, `IsExpanded` two-way, persisted).
    - Groups inside each section, each a `TextBlock` subheader (`BodyStrongTextBlockStyle`) when the title is non-empty, then an `ItemsRepeater` of `SettingRow`.
    - Reorder → `SettingsPanelViewModel.MoveSection`.
    - `RevealRequested` → expand, `StartBringIntoView`, focus the control and flash the row background with `ZsCyan` at 20 % opacity for 600 ms.
    - The Bookmarks section is a placeholder `TextBlock` until Task 15.
  - `app/src/ZeeSDR.App/Services/ShellServices.cs`: `public interface IHelpPresenter { void Show(SettingViewModel setting, FrameworkElement anchor); }` and `public static class ShellServices { public static IHelpPresenter? HelpPresenter { get; set; } }`. It is `null` in 1c; 1d sets it.
  - `FilePickerService : IFilePicker`: `FileOpenPicker`/`FolderPicker` with `WinRT.Interop.InitializeWithWindow.Initialize(picker, hwnd)` (unpackaged). An empty extension list → `"*"`.
    - These pickers fail when the process runs elevated. A `COMException` from them is caught: the call returns `null` and the status bar shows "The file picker isn't available when ZeeSDR runs as administrator — type the path instead" (Warning, 8 s).
    - Every path field (File rows, the import folder box) also accepts typed text.
    - The handoff lists this under known limitations. Windows App SDK's `Microsoft.Windows.Storage.Pickers` can replace it later.
  - `SelfTestRunner` step `settings-render`: in Advanced, every shown `SettingViewModel` has a realised `SettingRow` with the matching template (checked through `SettingTemplateSelector.LastSelections`, a debug-visible counter per kind), and the count of rows with `Kind == Unsupported` is 0 for the real schema.

- [ ] **Step 1: Write failing tests:**
  - `UiSettings.SimpleShowsAboutTenControls`: count the elements whose `AutomationId` starts with `Setting:` and are on screen (`IsOffscreen == false` after scrolling through, or by `Visibility`). With File selected in Simple the count is exactly 10:
    - Radio: `bandwidth`, `squelchEnabled`, `volume`
    - Source: `path`
    - Audio: `stream.Radio.muted`, `stream.Radio.sink`, `device`, `refresh`
    - Display: `palette`, `autoLevels`

    It must also lie within 4–14. `Setting:core/fft.size` and `Setting:app.display/bandPlan` are not found.
  - `UiSettings.AdvancedShowsMore` (toggle `TierToggle` → the count strictly increases, and `Setting:core/fft.size` is found).
  - `UiSettings.VisibleWhenFlipsRow`: in Advanced, set `Setting:Radio/squelchEnabled` on (Toggle pattern) → `Setting:Radio/squelchLevel` appears within 3 s; off → it disappears.
  - `UiSettings.PinSurvivesRestart`: in Advanced, press the pin on `Setting:Radio/stereo`, switch to Simple → still visible; restart with the same config root → still visible in Simple.
  - `UiSettings.InvalidFrequencyShowsMessage` (type `abc` + Enter in `FrequencyBox` → an element whose Name contains `Type a frequency` appears).
  - `UiSettings.SetValueErrorShowsInline`: in Advanced, type `0` in `Setting:Radio/snapInterval` (range 1..1e9) and press Enter → the row's error text (the engine's message) appears within 3 s, and the box shows the previous value again.
  - `SelfTest.PassesWithFileSource` includes `settings-render`.
- [ ] **Step 2: Run** → FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the App tests → PASS.
- [ ] **Step 5: Commit:** `feat(app): SettingsRenderer templates per control kind, SettingRow (pin, error, help slot), FrequencyBox, side panel`

### Task 15: Palette overlay, bookmarks section, import dialog

**Files:**
- Create: `app/src/ZeeSDR.App/Views/{CommandPalette.xaml,CommandPalette.xaml.cs,BookmarksSection.xaml,BookmarksSection.xaml.cs,ImportDialog.xaml,ImportDialog.xaml.cs,AboutDialog.xaml,AboutDialog.xaml.cs}`, `app/tests/ZeeSDR.App.Tests/{UiPaletteTests.cs,UiImportTests.cs,UiBookmarksTests.cs}`
- Modify: `app/src/ZeeSDR.App/MainWindow.xaml`, `app/src/ZeeSDR.App/Views/SidePanel.xaml`, `app/src/ZeeSDR.App/Composition/ShellComposition.cs` (palette actions), `app/src/ZeeSDR.App/SelfTest/SelfTestRunner.cs`, `app/src/ZeeSDR.App/CommandLine.cs` (adds `SelfTestImport`, `--self-test-import <folder>`), `app/tests/ZeeSDR.App.Tests/CommandLineTests.cs` (`CommandLine.ParsesSelfTestImport`)

**Interfaces:**
- Consumes: Tasks 9–11 view-models, Task 14 side panel.
- Produces:
  - `CommandPalette : UserControl`, overlaid in the window's root `Grid` (row span all, `Canvas.ZIndex` 10):
    - A smoke layer (Night at 40 %) that closes on click.
    - A 560 DIP card, 80 DIP from the top, with a `TextBox` (`AutomationId` `PaletteBox`, placeholder "Search settings, frequencies, bands…") and a `ListView` (`PaletteResults`, max 10 visible). Each row shows a kind glyph, `Title` and `Subtitle`.
    - Up/Down → `MoveSelection`, Enter → `ExecuteSelectedAsync`, Esc → `Close`. `IsOpen` drives `Visibility` with a 120 ms fade and scale-in from 0.98. Focus returns to the previously focused element on close.
    - `AdvancedRevealRequested` → an `InfoBar` at the top of the side panel: "<Label> is an advanced setting." with buttons "Pin to Simple" (pin + reveal) and "Show Advanced" (tier Advanced + reveal).
  - `BookmarksSection : UserControl`, in the Bookmarks section: a `ListView` of `Items` (name, `Short(freq)`, mode) where a click → `TuneCommand`, a context menu "Remove", and a button "Add this frequency" (`AddCurrentCommand`). When empty: "No bookmarks yet. Add one here, or import them from SDR++."
  - `ImportDialog : ContentDialog`, opened by the palette action and by an "Import from SDR++…" link at the bottom of the side panel (always visible, below the sections). General is hidden in Simple, so the link can't live there:
    - Page 1: the folder `TextBox` (`ImportFolderBox`), "Browse…", and "Preview" (`ImportPreviewButton`).
    - Page 2: a checkbox per category with its summary, and the warnings `Expander` (count in the header).
    - Primary button "Import" (`ImportApplyButton`). Then the report, and the `import-result` notification ("Imported 23 settings and 34 bookmarks from SDR++", Success; Warning if `Skipped > 0`, with "Show details" reopening the report).
  - `AboutDialog : ContentDialog` (palette action "About ZeeSDR"): the wordmark (`assets/brand/zeesdr-wordmark-dark.svg` or `-light.svg` by theme), the version (`AssemblyInformationalVersion`), "Free software under the GNU GPL v3", "Built on SDR++ by Alexandre Rouma and contributors." (§10, exact), and the engine/renderer ABI versions.
  - `SelfTestRunner` steps:
    - `palette`: record `TunedText`, then open, query `"100.1"` and execute. Within 5 s `TunedText` must start with `100.100` and differ from the recorded value. The earlier `tune` step leaves 100.200, so a no-op palette fails.
    - `palette-search` (query `"squelch"` → at least 1 result)
    - `import` (when `--self-test-import <folder>` is given: preview + apply the whole plan → `Report.Applied > 0`, and `Report.Lines` mentions no `File` setting)
    - `bookmark` (add the current frequency, the item count + 1, remove it again)
    - `palette-persist` (only with `--self-test-import`): after the import, the imported palette `MyColors` is in `Waterfall.PaletteNames` and a `.json` file for it exists in `PalettesDir`. A second self-test run with the same config root and no import (in `SelfTest.ImportedPaletteSurvivesRestart`) finds `MyColors` selected in `app.display/palette`.

- [ ] **Step 1: Write failing tests:**
  - `UiPalette.CtrlKOpensAndTunes`: send Ctrl+K → `PaletteBox` focused; type `100.2`, Enter → `FrequencyBox` text starts with `100.200 000` within 5 s.
  - `UiPalette.EscapeCloses`.
  - `UiPalette.AdvancedSettingOffersPin`: in Simple, type `fft size`, Enter → an InfoBar with a button named `Pin to Simple`. Click it → `Setting:core/fft.size` visible in Simple.
  - `UiImport.FromFixtureFolder`: open the import dialog from the palette (`import`). Copy `TestPaths.RepoRoot\app\tests\ZeeSDR.Shell.Tests\Fixtures\sdrpp-basic` into a temp dir and type that path in `ImportFolderBox`, then Preview, Import → a notification containing `Imported` appears within 20 s. The Bookmarks section then lists 5 items, and after switching to Advanced `Setting:core/fft.window` shows `blackman`'s label (`Blackman`).
  - `UiImport.NotSdrppFolderShowsMessage` (an empty temp dir → the text `doesn't look like SDR++`).
  - `UiBookmarks.ClickTunes`.
  - `UiPalette.AboutShowsCredit`: palette `about`, Enter → a dialog containing the text `Built on SDR++ by Alexandre Rouma and contributors.`
  - `UiPalette.CtrlKOpensAndTunes` starts from 100.000 (a fresh session), so its `100.2` check is not trivially satisfied.
  - `SelfTest.PassesWithFileSource` with `--self-test-import <fixture copy>` includes `palette`, `palette-search`, `import`, `bookmark` and `palette-persist`.
  - `SelfTest.ImportedPaletteSurvivesRestart` (described under `palette-persist`).
- [ ] **Step 2: Run** → FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** all three test projects → PASS.
- [ ] **Step 5: Commit**, push and check CI: `feat(app): Ctrl+K command palette overlay, bookmarks section, SDR++ import dialog`

### Task 16: Docs, handoff, final verification

**Files:**
- Create: `docs/superpowers/phase1c-handoff.md`, `docs/superpowers/phase1c/*.png`
- Modify: `app/src/ZeeSDR.App/CommandLine.cs` and `app/src/ZeeSDR.App/SelfTest/SelfTestRunner.cs` (`--screenshot`), `app/tests/ZeeSDR.App.Tests/CommandLineTests.cs`, `README.md` (status line; a "Shell" build section with `scripts/build-app.ps1`, `scripts/test-app.ps1`, `ZeeSDR.exe` options and the location of `%APPDATA%\ZeeSDR`), `docs/superpowers/plans/ROADMAP.md` (row 1c → Done with a link to the handoff and this plan)

- [ ] **Step 1: Full verification, Debug and Release:**
  - `cmake --build build/all-x64-<cfg>`
  - `ctest --test-dir build/all-x64-<cfg> --output-on-failure` (unchanged results: only the 1b expected skips)
  - `scripts/build-app.ps1 -Configuration <cfg>`
  - `scripts/test-app.ps1 -Configuration <cfg>`: every test PASS. The only allowed non-pass is `Inconclusive` "no interactive desktop" on CI.
  - Record the totals.
- [ ] **Step 2: Screenshots.** Add a debug flag `--screenshot <file>` to `CommandLine` and `SelfTestRunner`: at the end of the self-test steps, before shutdown, capture the window with `PrintWindow(hwnd, PW_RENDERFULLCONTENT)` (this works in a locked session, spike pitfall 6) as a PNG.
  - Produce `docs/superpowers/phase1c/main-simple.png` and `main-advanced.png` at the current display scale, in dark and in light (`app.display/theme` set in the throwaway config root).
  - Inspect them with the Read tool: the brand colours are present, nothing is clipped, and the status bar is readable.
  - Checking other scales (100 %/150 %) needs a human: it is owner [HW] item 10.
  - Add `CommandLine.ParsesScreenshot`.
- [ ] **Step 2b:** If the MSTest canary in Task 1 showed that non-cooperative timeouts don't fire, say so in the handoff.
- [ ] **Step 3:** Write the handoff in the 1b handoff's structure:
  - What shipped.
  - Expected skips.
  - Known limitations: no floating panels, no `.resw` help, no recorder, no presets, help not yet rendered, file pickers unavailable when elevated (type the path instead), and slider sends have no time throttle (the worker coalesces per key, P21).
  - **Notes for later phases:** core DC block / IQ correction / invert IQ / decimation settings are not yet exposed by the engine. That is an engine task, needed for §6.4/§8, ideally before 1e. There is also no exe icon until the 1e ICO exports.
  - **Notes for 1d:** the hook list above, where each hook lives, the `AutomationId`s, `StatusBarViewModel.PostMessage`, the `MainViewModel` events, `AppSettings.FirstRunCompleted`/`TipsSeen`, and `NotificationCenter` actions.
  - **Notes for 1e:** the publish folder layout, the measured payload size (MB), the Windows App SDK files that must ship, MSVC runtime still required, no MSIX, `--config-root` for the portable zip.
  - Planner's calls P1–P27 with any ruling changes, the pre-flight rulings R1–R40 (one line each, as in the 1b handoff), the owner [HW] batch, and the deferred minors.
- [ ] **Step 4: Commit:** `docs: Phase 1c handoff, README shell build section, roadmap`
- [ ] **Step 5:** Push and confirm CI is green on the draft PR. Do not merge (the owner decides).

## Phase 1c exit criteria

- `ZeeSDR.exe` starts unpackaged from its build folder with no admin rights, starts the File source and the RTL-SDR, hosts the waterfall, and shuts down cleanly (`shutdown complete` in the log).
- Every engine setting in the real schema renders with a control of its mapped kind. There are no `Unsupported` rows. Simple shows only simple-tier (or pinned) settings of relevant owners.
- Simple/Advanced, pinning, section order and expansion, window placement, display preferences and bookmarks all persist across restarts.
- Ctrl+K finds settings, frequencies, modes, bookmarks and bands, and executes them.
- An SDR++ folder imports with a preview and a report, and never carries `File` settings or module paths.
- All ctest and `dotnet test` suites pass locally (Debug and Release) and on CI. The engine and renderer are unchanged.

## Owner [HW] batch (needs you, the RTL-SDR and an unlocked desktop)

From the worktree after `. scripts/devshell.ps1`, `cmake --build build/all-x64-release` and `scripts/build-app.ps1 -Configuration Release`. Run `app\src\ZeeSDR.App\bin\x64\Release\net10.0-windows10.0.26100.0\win-x64\ZeeSDR.exe`. `<FM Hz>` is a strong local FM station.

1. **First listen:** with the RTL-SDR plugged in (WinUSB already installed), start ZeeSDR, pick RTL-SDR, press Start, type `<FM Hz>` in the frequency box, and check that you hear the station. Note how long it took and anything that confused you.
2. **Simple view:** count the controls in the side panel. Note any you don't understand; that list feeds 1d's help texts.
3. **Gain:** set Gain mode to Manual and drag Gain from end to end. The slider must not jump back, the waterfall must respond within about half a second, and the UI must not stutter.
4. **Unplug:** unplug the dongle while it plays. A "RTL-SDR disconnected" message appears, the button returns to Start, and the signal readout shows "—". Plug it back in and press "Start again": it plays again.
5. **Audio output:** the sound plays (this checks the MTA worker / RtAudio COM ruling). Switch the audio output in the Audio section, and pick "none" and back.
6. **Advanced:** switch to Advanced and change FFT size to 262144 and back to 65536 while streaming. There must be no freeze or crash.
7. **Pin:** pin an advanced setting (for example Stereo), go back to Simple, restart the app, and check it is still there.
8. **Palette:** press Ctrl+K and try `gain`, `airband`, `98.5` and `wfm`. Each top result should do what you expect.
9. **SDR++ import:** if you have an SDR++ folder, import it. Check the preview counts, then that your bookmarks, FFT settings and RTL-SDR gain arrived. Your File source path must not have been imported.
10. **DPI:** change the display scale 150 % → 100 % → 125 % → 150 % while running. Text stays sharp, the waterfall has no stretch or flash, and the side panel has no clipping.
11. **Theme:** switch Windows between dark and light. The app follows, and the waterfall stays dark.
12. **Close and reopen:** close while running (it exits within a few seconds) and reopen. The window size and position, tier, pins and frequency are restored.
13. **Second launch:** start ZeeSDR again while it runs. The first window comes to the front, and no second window appears.
14. **Narrator (quick):** turn on Narrator (Ctrl+Win+Enter) and Tab through the toolbar. Each control is announced with a sensible name.
15. **Size:** note the size of the `win-x64` output folder in MB (for 1e).
16. **Still pending:** the 1b [HW] batch ([phase1b-handoff.md](../phase1b-handoff.md)), the 1a batch and the Phase 0 checklist.
