<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# Phase 1c handoff (WinUI 3 shell and settings UI)

Completed 2026-11-19 on branch `phase1c` (draft PR #3). Plan: [2026-11-17-phase1c-shell.md](plans/2026-11-17-phase1c-shell.md).

Tests after Task 16 (this machine, WARP for the GPU and app tests):
- **Native (CTest, superbuild):** Debug 619 passed + 3 expected skips of 622; Release 620 passed + 2 expected skips of 622. These are the 1b expected skips only. The engine and renderer are unchanged.
- **App (`scripts/test-app.ps1`):** Debug Native 64/64, Shell 316 passed + 1 expected skip of 317, App 43/43; Release the same (Native 64/64, Shell 316 + 1 skip of 317, App 43/43), 0 build warnings.
- **After the fix for the Task 16 open issues:** Debug and Release each Native 64/64, Shell 331 passed + 1 expected skip of 332, App 44/44, 0 build warnings.
- **After the final-review fix wave:** Debug and Release each Native 64/64, Shell 342 passed + 1 expected skip of 343,
  App 44/44, 0 build warnings. No native code changed, so CTest was not rerun.

CI runs on draft PR #3 (`gh run list --branch phase1c`).

Screenshots, taken by `--self-test` with `--screenshot` at 150 % scale on this machine, 1898 x 1234 px:
[Simple, dark](phase1c/main-simple.png), [Advanced, dark](phase1c/main-advanced.png),
[Simple, light](phase1c/main-simple-light.png), [Advanced, light](phase1c/main-advanced-light.png).

> **Fixed after Task 16:** opening Advanced no longer sets the FFT rate to 1 fps (see
> [Open issues found in Task 16](#open-issues-found-in-task-16)). The screenshots were retaken after the fix, so the
> waterfall has a full history. They predate the final fix wave, which removed the empty 16 DIP gap the empty
> `PresetSlot` left between the mode picker and Simple|Advanced; nothing else in a full-width window changed.

## What shipped
- **`app/ZeeSDR.sln`** (P2). It holds three projects:
  - `ZeeSDR.Shell` (`net10.0`): logic and view-models, with no WinUI.
  - `ZeeSDR.Native` (`net10.0`): the `zse_*`/`zsr_*` interop.
  - `ZeeSDR.App`: the WinUI 3 exe, `ZeeSDR.exe`.

  The tests are `ZeeSDR.Shell.Tests`, `ZeeSDR.Native.Tests` and `ZeeSDR.App.Tests`, plus the linked `tests/Shared` helpers
  (`Bounded`, `IqWavWriter`, `TestPaths`). The scripts are `scripts/build-app.ps1` and `scripts/test-app.ps1`. CI builds
  and tests the app after the native superbuild (`engine.yml`, job timeout 120 min).
- **Packaging (P1):** unpackaged, with a self-contained Windows App SDK from the **component** package
  `Microsoft.WindowsAppSDK.WinUI` 1.8.260803003. There is no bootstrapper and no MSIX. `AppOutput.NoAiPayload` checks
  that no AI/ML payload ships.
- **Interop (P4):**
  - `LibraryImport` for every export, with UTF-8 strings and `nint` `*_last_error`.
  - JSON buffers grow in a loop.
  - Callbacks are `[UnmanagedCallersOnly]` with `GCHandle` user data.
  - The struct mirrors are pinned by size and offset tests.
- **Engine host (P5, P6):**
  - `EngineWorker` is one MTA thread that runs every `zse_*` call. The latest `VIEW` and the latest `SetValue` per
    setting are coalesced, and a job over 15 s raises Busy.
  - `EventPump` keeps at most one dispatcher post outstanding and drains up to 512 events per turn. Telemetry is
    coalesced per key.
  - Taps run under a lock and can be removed (R1).
  - `ShutdownAsync` runs off the UI thread. A stuck engine leads to `TerminateProcess` (exit code 4, or 3 under the
    self-test).
- **Renderer host:** `RendererHost` and `DeferredWaterfall` (P23):
  - The display, bookmarks, band plan and imported palettes are replayed on attach.
  - DPI and resize go to `zsr_resize`. The waterfall pauses while minimised or hidden.
  - Pointer, touch and keys are handled, with renderer cursor requests.
  - After a device loss, `zsr_recover` is retried at 1, 2 and 4 s, and then the `render-device` notification shows.
  - Snapshots run off the UI thread.
- **Settings model (P7–P11):**
  - `SchemaParser`, `SettingsCatalog` and `SettingsSync`. `SCHEMA_CHANGED` refetches the owner. `MODULES_CHANGED` and
    `EVENTS_DROPPED` resync everything, and `app.*` owners are kept.
  - `TierFilter` and `SectionMapper` (Radio, Source, Audio, Display, Bookmarks, General, then one section per unknown
    owner).
  - `ControlKindMapper`, `ValueText`, and the app-owned `app.display` descriptors (palette, levels, spectrum, effects,
    band plan, theme).
- **Storage (P15):**
  - `shell.json` is versioned. Unknown keys are kept, writes are atomic and debounced, and a corrupt file is renamed
    `.corrupt-<stamp>` (3 kept). Values are clamped on load (P26).
  - `bookmarks.json` holds lists and bookmarks.
  - Pins live in `shell.json` and survive the owner being absent.
  - Logs go to `%LOCALAPPDATA%\ZeeSDR\logs\zeesdr-YYYYMMDD.log` (7 kept, each stops at 16 MiB with one closing line).
  - A save that fails (full disk, locked or read-only file) shows a `settings-save-failed` or `bookmarks-save-failed`
    notification once per failure streak.
- **View-models:**
  - `SettingViewModel` handles the P21 echo window and coalesced sends.
  - `SettingsPanelViewModel` handles sections, order, expansion, pins and reveal.
  - `MainViewModel` handles sources, start/stop, tune, mode, VFOs, tier, display and import refresh.
  - `StatusBarViewModel` shows signal, SNR, source, rate, CPU and timed messages.
  - `NotificationCenter` shows at most 3 keyed InfoBars.
  - `BookmarksViewModel` and `FrequencyText` (P20).
- **Command palette (P13):** `PaletteProvider` searches frequencies, modes, settings and options, actions, bookmarks and
  bands (with synonyms), using an in-house fuzzy scorer (R17). The Ctrl+K overlay reveals an advanced setting in Simple
  with "Pin to Simple" / "Show Advanced".
- **SDR++ import (P14, P27):** `SdrppImporter` builds a preview plan, and `ImportApplier` applies it through the engine.
  - Radio settings are applied per demodulator.
  - Band plans and palettes are copied with sanitised names.
  - Files that are links are skipped, and reads are capped.
  - Nothing of type `file`, and no `modules*`/`resourcesDirectory` value, is ever imported.
  - The dialog has a preview, per-category checkboxes, a report, and an `import-result` notification.
- **Window (Tasks 12–15):**
  - A title-bar toolbar: menu, wordmark, Start/Stop, source picker, the frequency box (live preview, digit stepping,
    inline errors), mode, `PresetSlot`, Simple/Advanced, palette button. Below about 1220 DIP it gets more compact in
    steps (`MainWindow.FitToolbar`): the wordmark goes, then Simple|Advanced and then search move into a "More" (⋯)
    menu with narrower pickers, then Start shows only its icon. An 800 DIP window (the minimum) uses the last step, and
    nothing reaches the caption buttons.
  - The side panel: reorderable, collapsible sections; a `SettingRow` per setting with every control kind; pins;
    inline errors; and the "Import from SDR++…" link.
  - The waterfall host, the status bar, notifications, the startup error page and the About dialog.
  - Single instance per config root (P17). The orderly shutdown hides the window first (there is no "Saving…" text),
    so a slow settings flush never looks like a hung window.
- **Self-test (P18):** `ZeeSDR.exe --self-test <s> --self-test-out <file>` runs these steps: startup,
  waterfall-attached, sources, settings-untouched, start, tune, mode-picker, palette, palette-search, tier,
  waterfall-frames, waterfall-resize, waterfall-minimise, waterfall-snapshot, settings-render, settings-controls,
  settings-reorder, frequency-box, bookmark, toolbar-narrow, [import, palette-persist], [screenshot], shutdown. FlaUI UIA tests click the real controls by `AutomationId`.
- **Task 16:** the debug flag `--screenshot <file>` (see below), these docs, a README "Shell" section, and the roadmap.

### `--screenshot` (debug)
`ZeeSDR.exe --self-test 300 --screenshot <file> …` captures the window after the last self-test step, before shutdown.
It uses `PrintWindow(PW_CLIENTONLY | PW_RENDERFULLCONTENT)` off the UI thread, which also works in a locked session,
and encodes the image with WIC (`SelfTest/WindowCapture.cs`).

Before capturing, the step puts back what the earlier steps changed: the starting client size, section order and open
sections. It then waits 8 s for fresh waterfall history and captures in Simple. If the file name contains `{tier}`, it
captures Simple and then Advanced, replacing `{tier}` with `simple` or `advanced`.

The screenshots above came from a throwaway `--config-root` whose `shell.json` set `display.theme` (every display key
written out; see the open issues) and from a generated 20 s recording (`build/shots/demo_100000000Hz.wav`, not
committed). Test: `CommandLineTests.ParsesScreenshot`.

## Expected skips
- **CTest:** only the 1b skips: `RtlSdrSource.LiveReceives`, and in Debug only, `AutoLevels.StridedSamplingOver16384`
  and `History.BinCountChangeResetsHistoryDebugLayer`. On CI only, and only if DWM composition is off: the three HWND
  tests listed in the 1b handoff.
- **Shell tests:** `SdrppImporterTests.SkipsFileLinkEntries` is `Inconclusive` without the symlink privilege (no
  Developer Mode and not elevated). It runs on CI.
- **App tests:** the only allowed non-pass is `Inconclusive` "no interactive desktop" on CI (P18). The self-test still
  gates.

Any other skip is a failure to investigate.

## Known limitations
- **No floating panels:** the side panel can't be detached into windows (spec §5.3; Phase 5). Sections collapse and
  reorder instead.
- **No `.resw` help:** help text is the engine's English strings through `SettingHelp` (§6.1; Phase 5 localisation).
- **Help isn't rendered yet:** `HelpSlot` and `IHelpPresenter` are hooks only (1d).
- **No recorder** (Phase 3) and **no presets** (1d): the toolbar keeps an empty `PresetSlot`.
- **File pickers are unavailable when ZeeSDR runs elevated** (R36): the status bar says to type the path instead, and
  every path field accepts typed text.
- **Slider sends have no time throttle** (R31): the worker keeps only the latest pending value per key (P21 coalescing).
- **Same-name palette re-import:** a changed palette that keeps its name is not replaced in a running renderer, because
  the renderer has no replace operation (Task 11).
- **Imports:** for duplicate band plans and palettes, the newest by modification time wins. An SDR++ RTL-SDR device
  name never matches a ZeeSDR device option, so the device choice is not imported (by design).
- **A click on the title-bar row doesn't close the Ctrl+K palette** (Task 15 M2, for 1d); Esc and a click elsewhere do.
  The window drags by the empty `DragRegion` column right of the toolbar (`SetTitleBar(DragRegion)`).

## Open issues found in Task 16
1. **Fixed: opening Advanced set `core/fft.rate` to 1 fps** (was Critical for the owner trial).
   - **Cause (confirmed with a diagnostic log):** when the "Spectrum update rate" row (float 1–200) was realised, the
     new, not yet loaded slider coerced its initial 0 up to its minimum while its bindings arrived and raised
     `ValueChanged` (1, with the view-model at 20). `OnSliderChanged` only ignored a clamp of the *view-model's* value,
     so it sent 1, and the engine saved it. The same handlers ran for every control as it was created, but only this
     slider's value differed from the view-model's.
   - **Fix, for the whole class:** a row's control sends nothing until it has loaded and its row has written the
     setting's value into it (`SettingRow.AcceptsInput`: the control is "armed" by `Resync` after `Loaded`; a new
     template or a recycled row gets a new token, so its controls start unarmed). `SettingViewModel.UpdateDescriptor`
     treats a control's write during its range/options notifications as display only. The toolbar mode picker is bound
     one way, with a handler that sends only a loaded list's choice of one of the current setting's own options.
   - **Tests:** the self-test step `settings-untouched` (every control's send since startup is recorded; with Advanced
     on and every section open, none may have been sent and `fft.rate` is unchanged), App test
     `SelfTestTests.StartInAdvancedSendsNothingUntouched` (a fresh root with `uiTier: "advanced"` keeps `fftRate: 20`),
     and Shell tests `ControlWritesDuringDescriptorUpdateAreNotSent` and `ObservedBackendReportsThenForwards`.
2. **Fixed in the final fix wave: a partial `display` object in `shell.json` zeroed the missing display keys.** A
   hand-written `{"display":{"theme":"dark"}}` was treated as lossy (it produced a `.corrupt-*` copy) and loaded
   `spectrumHeight 0`, `autoLevels false`, `contrast 0.25`, `glow false`, and so on. The cause: the JSON source
   generator sets every `init` property in its object initialiser. `DisplayPrefs` now has plain setters (still treated as
   immutable), so a key a later version adds loads with its default. Tests: `PartialDisplayKeepsDefaultsAndIsNotLossy`,
   `PartialDisplayKeepsDefaultsInFieldByFieldLoad`.
3. **Visual nits seen in the screenshots** (Minor):
   - Fixed: "Squelch" appeared twice (group title and toggle label). A group named like its first setting shows no
     header (`SettingGroupViewModel.Header`; `Title` still names the group).
   - Fixed: Snap interval showed raw Hz (`100000`). A number measured in Hz reads as a frequency: `ValueText` uses
     `FrequencyText.Short`, and its number box shows and takes `100 kHz` (`HzNumberFormatter`; a bare number is Hz,
     `FrequencyText.TryParseHz`).
   - Fixed: the recording path box both middle-trimmed and clipped. It now middle-trims to the box's measured width
     (`PathText.Fit`, again on resize), and the full path is its tooltip.
   - Open, renderer-drawn (for 1d): the VFO chip is truncated (`WFM · 100.000 MHz ·…`), the VFO centre line runs
     through the `100.0` axis label, and in the light theme the frequency axis strip stays dark.

## Notes for later phases
- **Engine settings not yet exposed:** core DC block, IQ correction, invert IQ and decimation. This is an engine task,
  needed for §6.4/§8, ideally before 1e (R38). The engine exposes only `fft.*`, `tuning.mode`, `ui.tier` and `stream.*`.
- **No exe icon** until the 1e ICO exports. The title-bar glyph is the only brand mark in 1c.
- **Band-plan hover hints** (1b P16 `"hint"`) have no data source until Phase 3.
- **The exit-crash class (CI and local):** XAML work in a dispatcher callback after `Window.Close` fails with
  E_UNEXPECTED. WinUI tears the XAML down about 35 ms after `Close()` while the dispatcher still runs, so the stowed
  exception ends the process with 0xC000027B.
  - `41a3711c` fixed the instance in `FrequencyBox` (pending-edit timer) and added the self-test trigger
    (`QueueUiWorkForClose`).
  - The guard is a convention only: async-void and `SynchronizationContext` continuations are not covered. Any new
    timer or `DispatcherQueue` callback that touches XAML must check that the window is still open.
- **`SettingsCatalog.Changed` fires even for unchanged values** (Task 5 NOTE). View-models guard with
  `JsonElement.DeepEquals` or suppress commands while applying.
- **`FakeEngine.TuneVfoAsync` treats `hz` as an offset**, while the engine takes an absolute frequency (Task 9 NOTE).
  Keep this in mind when writing view-model tests.

## Notes for 1d
Where the hooks live:
- **Help:**
  - `SettingDescriptor.Help` (`Short`, `Detail`, `Effect`, `WhenToChange`) and `SettingOption.Help` reach
    `SettingViewModel.Help` / `OptionViewModel.Help` unchanged.
  - `Controls/SettingRow.xaml` has an empty `ContentPresenter x:Name="HelpSlot"` right of the label.
  - F1 on a row calls `ShellServices.HelpPresenter?.Show(SettingViewModel, FrameworkElement anchor)`. The interface is
    `IHelpPresenter` in `Services/ShellServices.cs`, null in 1c.
  - `AutomationProperties.HelpText` is `Help.Short` on every row and control (accessibility, not a tooltip).
- **Coaching:**
  - `StatusBarViewModel.PostMessage(string text, StatusPriority p, TimeSpan? duration)`.
  - `MainViewModel` raises the C# events `SourceStarted`, `SourceStopped(string reason)`, `OverloadChanged(bool)` and
    `TelemetryUpdated(SettingId, JsonElement)`.
- **Presets:** `ContentPresenter x:Name="PresetSlot"` (AutomationId `PresetSlot`) sits in the toolbar between the mode
  picker and the tier toggle.
- **First run:** `AppSettings.FirstRunCompleted` (default `false`, untouched in 1c) and `AppSettings.TipsSeen` (empty
  list) are persisted in `shell.json`.
- **Notifications:** `NotificationCenter.Show(ShellNotification)` takes actions (`NotificationAction`), so the driver
  wizard can be offered from `start-failed`. The keyed ids in use are:
  - `device-lost`, `start-failed`, `audio-output`, `settings-save-failed` and `bookmarks-save-failed` (`MainViewModel`);
  - `render-device` (`WaterfallView`);
  - `import-result` (`MainWindow`).

  P16's `engine-error` id is not used: engine LOG errors go to the status bar for 8 s.
- **`AutomationId`s** (`app/src/ZeeSDR.App/AutomationIds.cs`) for TeachingTip targets:
  - Main window `ZeeSDR.Main`.
  - Toolbar: `StartButton`, `SourcePicker`, `FrequencyBox` (hint popup `FrequencyHint`), `ModePicker`, `PresetSlot`,
    `TierToggle`, `PaletteButton`, `SidePanelToggle`, and in a narrow window `ToolbarOverflow` (the "More" button) with
    `OverflowSimple`, `OverflowAdvanced` and `OverflowSearch`. A TeachingTip on `TierToggle` or `PaletteButton` must
    target the "More" button when those are collapsed.
  - Side panel and rows: `SidePanel`, `WaterfallView`, and each row as `Setting:<owner>/<key>` (for example the gain
    row is `Setting:source.RTL-SDR/gain`), with its `SettingControl`, `SettingPin` and `SettingError`.
  - Status bar: `StatusBar`, `StatusSignal`, `StatusMessage`, `NotificationArea`, `ZeeSDR.Stats`.
  - Dialogs and pages: `StartupError`, `AboutDialog`, palette `PaletteBox`/`PaletteResults`, import `ImportDialog`,
    `ImportFolderBox`, `ImportPreviewButton`, `ImportApplyButton`, `ImportCloseButton`, `ImportLink`.
  - Also `AdvancedRevealBar`, `BookmarkList` and `BookmarkAdd`.
- **Owner list for help texts:** [HW] item 2 below.
- **Toolbar width:** the preset picker must join `MainWindow.FitToolbar`'s steps (and `ToolbarParts`), with its own
  8 DIP right margin, and the self-test step `toolbar-narrow` must still pass at 800 DIP. Task 15 M2 (a title-bar click
  doesn't close the palette) belongs to the same layout work.
- **Test timeouts:** the plan's "Shell tests at most 10 000 ms" was superseded by the Task 13 ruling (`Bounded.Io`
  25 s, test timeouts of at least 45 s for real I/O). Write that into the 1d plan's global constraints.

## Notes for 1e
- **Output layout** (`app\src\ZeeSDR.App\bin\x64\Release\net10.0-windows10.0.26100.0\win-x64\`):
  `ZeeSDR.exe` with `ZeeSDR.dll`, `ZeeSDR.Shell.dll`, `ZeeSDR.Native.dll`, `*.deps.json`/`*.runtimeconfig.json` and
  `ZeeSDR.pri`; the native `zeesdr_core.dll` and `zeesdr_render.dll` next to them; `modules\` (11 files, 3.7 MB, the
  engine modules and their DLLs); `bandplans\` (22 SDR++ band plans); the XAML folders `Views\`, `Controls\`,
  `Themes\`, `Assets\`, `Microsoft.UI.Xaml\`; and about 90 Windows App SDK language folders (2 small `.mui` files each).
  The `.pdb` files can be left out of the installer.
- **Measured size:** Release, 2026-11-19: 324 files, 100.8 MB (framework-dependent .NET). About +70 MB once .NET is self-contained.
- **Windows App SDK files that must ship:** everything the build copies: about 40 DLLs (39.5 MB) including `Microsoft.UI.Xaml.dll`, `Microsoft.UI.Xaml.Controls.dll`, `Microsoft.WindowsAppRuntime.dll`, `Microsoft.Windows.SDK.NET.dll` (25 MB, the CsWinRT projection), `CoreMessagingXP.dll` and `DWriteCore.dll`, plus `Microsoft.UI.pri`, `Microsoft.UI.Xaml.Controls.pri`, `Microsoft.WindowsAppRuntime.pri`, `RestartAgent.exe` and the language folders. Ship the folder as built rather than picking files.
- **.NET:** the app is framework-dependent on the .NET 10 runtime today (`coreclr.dll` loads from
  `C:\Program Files\dotnet`). Ruling (Task 1): 1e publishes .NET self-contained too, about +70 MB, so beginners need no
  runtime prerequisite.
- **MSVC runtime:** still required. No `msvcp140`/`vcruntime140` DLLs are in the output, and the native DLLs link the shared MSVC runtime, so the installer must install the VC++ 2015–2022 x64 redistributable (or 1e app-locally copies it).
- **No MSIX:** the installer is a plain file copy (Inno Setup, per-user, unsigned).
- **Portable zip:** `ZeeSDR.exe --config-root <dir>` keeps every shell file in `<dir>`, the engine config in
  `<dir>\engine` and the logs in `<dir>\logs`. The single-instance key is per config root.

## Owner [HW] batch (needs you, the RTL-SDR and an unlocked desktop)
From the worktree after `. scripts/devshell.ps1`, `cmake --build build/all-x64-release` and
`scripts/build-app.ps1 -Configuration Release`. Run
`app\src\ZeeSDR.App\bin\x64\Release\net10.0-windows10.0.26100.0\win-x64\ZeeSDR.exe`. `<FM Hz>` is a strong local FM
station.

1. **First listen:** with the RTL-SDR plugged in (WinUSB already installed), start ZeeSDR, pick RTL-SDR, press Start,
   type `<FM Hz>` in the frequency box, and check that you hear the station. Note how long it took and anything that
   confused you.
2. **Simple view:** count the controls in the side panel. Note any you don't understand; that list feeds 1d's help texts.
3. **Gain:** set Gain mode to Manual and drag Gain from end to end. The slider must not jump back, the waterfall must
   respond within about half a second, and the UI must not stutter.
4. **Unplug:** unplug the dongle while it plays. A "RTL-SDR disconnected" message appears, the button returns to Start,
   and the signal readout shows "—". Plug it back in and press "Start again": it plays again.
5. **Audio output:** the sound plays (this checks the MTA worker / RtAudio COM ruling). Switch the audio output in the
   Audio section, and pick "none" and back.
6. **Advanced:** switch to Advanced and change FFT size to 262144 and back to 65536 while streaming. There must be no
   freeze or crash, and the waterfall keeps its speed.
7. **Pin:** pin an advanced setting (for example Stereo), go back to Simple, restart the app, and check it is still
   there.
8. **Palette:** press Ctrl+K and try `gain`, `airband`, `98.5` and `wfm`. Each top result should do what you expect.
9. **SDR++ import:** if you have an SDR++ folder, import it. Check the preview counts, then that your bookmarks, FFT
   settings and RTL-SDR gain arrived. Your File source path must not have been imported.
10. **DPI:** change the display scale 150 % → 100 % → 125 % → 150 % while running. Text stays sharp, the waterfall has
    no stretch or flash, and the side panel has no clipping.
11. **Theme:** switch Windows between dark and light. The app follows, and the waterfall stays dark.
12. **Close and reopen:** close while running (it exits within a few seconds) and reopen. The window size and position,
    tier, pins and frequency are restored.
13. **Second launch:** start ZeeSDR again while it runs. The first window comes to the front, and no second window
    appears.
14. **Narrator (quick):** turn on Narrator (Ctrl+Win+Enter) and Tab through the toolbar. Each control is announced with
    a sensible name.
15. **Size:** note the size of the `win-x64` output folder in MB (for 1e).
16. **Still pending:** the 1b [HW] batch ([phase1b-handoff.md](phase1b-handoff.md)), the 1a batch and the Phase 0
    checklist.

Added from the build ledger:

17. **Touch:** on a touch screen, a one-finger drag on the waterfall pans and a VFO body drag moves it; a two-finger
    pinch zooms (Task 13). `ManipulationMode` is set on the first finger's press. If WinUI drops pointer capture when a
    manipulation starts, the one-finger VFO drag dies. The fallback is to set the mode only when a second finger lands.
18. **Render device loss:** while ZeeSDR runs, restart the graphics driver (Win+Ctrl+Shift+B). The waterfall comes back
    within a few seconds, or a "Retry" notification appears (Task 13).
19. **Wheel over a digit:** in the toolbar frequency box, the mouse wheel over a digit steps that digit (and Up/Down
    steps the digit at the caret). Check it on a real mouse and a precision touchpad (Task 14).
20. **Picker dialogs:** "Browse…" on the recording file and on the import folder opens the Windows pickers, which work
    when ZeeSDR is not elevated (Task 14/15).
21. **Narrator in the palette:** with Narrator on, open Ctrl+K and use Up/Down. Each result is announced as "title,
    subtitle" (Task 15).
22. **Section drag:** drag a side-panel section header to a new place; the order survives a restart. Also try the
    header menu's "Move up"/"Move down" (Task 14).

Added by the final review:

23. **Narrow window:** drag the window to its narrowest (800 DIP), and if you have a laptop at 125 %, try it there
    too. No toolbar control may sit under the minimise/maximise/close buttons, the window must still drag by the empty
    title-bar strip, and Simple/Advanced and Search must work from the "⋯" (More) menu. Widen it again: the toolbar
    comes back in full. Then set Settings → Accessibility → Text size to about 150 % and repeat at 800 DIP: note
    anything clipped or under the caption buttons (the compact steps end at Start-as-icon; see the deferred list).
24. **Battery:** on a laptop, turn on bloom in the Display settings (Advanced), then unplug the charger. Bloom turns
    off while on battery and comes back on mains power (P22).
25. **Audio device unplugged:** while playing through headphones or a USB audio device, unplug it. A "Can't play sound
    on this output" notification appears, and nothing says the radio was disconnected (the RTL-SDR keeps running).
26. **No crash on close:** after several of the items above, close ZeeSDR. No "ZeeSDR stopped working" dialog may
    appear, and Event Viewer → Windows Logs → Application must have no ZeeSDR error with code 0xc000027b.
27. **Slow source switch:** while the RTL-SDR is busy (just plugged in, or streaming), switch the source to RTL-SDR or
    from File to RTL-SDR. The window stays responsive, the status bar says "Switching to RTL-SDR…", and clicks on
    Start meanwhile are not lost or doubled.
28. **Two monitors (only if you have them):** with monitors at different scales, move the window to the second one,
    close, and reopen. It comes back on that monitor at the same size, fully visible (Task 12 M1).

## Planner's calls P1–P27 (decisions in the plan; cost if wrong in brackets)
- **P1 Packaging:** unpackaged + self-contained Windows App SDK through the component package; no bootstrapper. Task 1
  confirmed the first option works (99.5 MB Release then). [Fallbacks: add `Microsoft.WindowsAppSDK.Runtime`, then the
  metapackage plus an AI-payload strip.]
- **P2 Projects:** Shell / Native / App plus three test projects and linked shared helpers. [A view-model that needs a
  WinUI type must go through an interface.]
- **P3 MVVM:** CommunityToolkit.Mvvm, no DI container, one composition root, `x:Bind`, UI-thread-affine view-models.
- **P4 Interop:** `LibraryImport`, the JSON grow loop, `UnmanagedCallersOnly` callbacks, `EngineHost` as a plain class,
  `RendererHost` with no finalizer or `SafeHandle`. [Leaks if `Dispose` is forgotten.]
- **P5 One MTA worker** with VIEW/SetValue coalescing, 15 s Busy and a 20 s stop. On timeout: log, skip renderer
  Dispose, `TerminateProcess(4)` (self-test 3). [No clean config save when the engine is stuck.]
- **P6 Event pump:** taps on the dispatcher thread under a lock, removable; one outstanding post; 512 per turn;
  telemetry coalescing.
- **P7 Settings model:** engine-evaluated `visible`, shell tier filter, refetch and resync rules.
- **P8** The engine's `core/ui.tier` is the source of truth for Simple/Advanced, set optimistically.
- **P9 Sections:** fixed order plus one per unknown owner; the toolbar owns mode, tier and source; floating panels are
  deferred to Phase 5.
- **P10 Control mapping:** readOnly → Readout, bool → Toggle, enum → Segmented (1–3 short options) or ComboBox,
  frequency → FrequencyBox, int → NumberBox, float → Percent/Slider/NumberBox, string, file, action, color.
- **P11 Display settings** are the app-owned `app.display` descriptors; Simple shows palette and auto-levels only (R13).
- **P12 Pins** in `shell.json`, advanced non-readOnly settings only.
- **P13 Command palette** sources and order, with an in-house fuzzy scorer.
- **P14 SDR++ import** from a user-picked folder, applied through the engine, radio settings per demodulator. [About 8
  mode switches at import time.]
- **P15 Storage:** engine config in `engine\`; versioned, atomic, debounced `shell.json`; `.corrupt-<stamp>` (3 kept);
  save failures reported once.
- **P16 Error UX:** keyed InfoBars (at most 3), inline setting errors, LOG routing, startup error page, renderer recovery
  1/2/4 s.
- **P17 Single instance** per config root (`AppInstance.FindOrRegisterForKey`).
- **P18 Testing:** MSTest 4.5.3, a shared engine per Native test process, the in-process self-test plus FlaUI;
  "no interactive desktop" is the only allowed skip.
- **P19 CI:** `engine.yml` extended (setup-dotnet pinned, NuGet cache, Release build and test, 120 min).
- **P20 Frequency text:** parse rules (bare number below 10 000 = MHz) and grouped MHz display (U+0020, R28).
- **P21 Sliders:** coalesced sends, a 300 ms echo window, then snap to the engine. The 50 ms throttle was dropped (R31).
- **P22 Theme:** follow Windows with an advanced override; accent `#22D3EE` dark / `#0E7490` light; Mica; the waterfall
  stays Night.
- **P23 `DeferredWaterfall`** replays palettes, display, bookmarks and band plan on attach.
- **P24 Imported palettes persist** (at most 32 files of 4 MiB, replayed on attach).
- **P25 Timers post to the UI thread.**
- **P26 Untrusted local state is clamped** on load.
- **P27 Import file safety:** sanitised names, reserved DOS stems prefixed, reparse points skipped, read caps, `Read`
  in `Task.Run`.

No planner's call was overturned during execution. Rulings that refined them are listed below.

## Pre-flight rulings R1–R40 (all accepted and folded into the plan before Task 1; cost if wrong)
Blocking:
- **R1** `AddTap` returns an `IDisposable`; taps run under a lock; `RendererHost.Dispose` removes taps before
  `zsr_destroy` (`DisposedRendererGetsNoTaps`). Cost: about 30 lines.
- **R2** `DeferredWaterfall` proxy owned by the composition; `WaterfallView.Loaded` creates the renderer after startup.
  Cost: one small class.
- **R3** `DisplayPrefs` is created in Task 6 and reused by Task 7. Cost: a file move.

Important:
- **R4** `ZsrStructs`/`ZsrConst` public, `PointerMapping` pure in Native and tested there.
- **R5** `schema-v2.json` fixture generated byte-exact (`cmd /c … >`), plus `FixtureIsUtf8WithoutBom`.
- **R6** `ShutdownAsync` never blocks the caller (`ShutdownDoesNotBlockCaller`; bound later raised to 1 s).
- **R7** A stuck engine leads to `TerminateProcess(4)` (self-test exit 3), not `Environment.Exit(0)`.
- **R8** Timer callbacks post to the UI thread (P25).
- **R9** Test timeouts are maxima (App launch 180 000, file checks 30 000).
- **R10** `EngineWorker.JobRanForTest` makes `ViewRequestsCoalesce` deterministic.
- **R11** The palette self-test step must actually tune (`100.1` → `100.100…`).
- **R12** `--self-test-import` added to `CommandLine` (Task 15).
- **R13** `theme` and `bandPlan` are advanced; Simple Display shows palette + auto-levels.
- **R14** `MainViewModel` inserts `app.display`; `SettingsSync` never touches `app.*` (`ResyncKeepsAppOwners`).
- **R15** Imported palettes are reloaded at startup and replayed on attach (P24).
- **R16** MSTest `[Timeout]` verified with a canary in Task 1: a non-cooperative 60 s block under `[Timeout(2000)]` was
  reported at 2 s, so non-cooperative timeouts do fire. `CooperativeCancellation = true` is used anyway, with
  `TestContext.CancellationToken` in every `Bounded` wait. No MSTest analyzer fired.

Minor:
- **R17** palette tie-break: Title +50 equal / +25 prefix, then SearchText tokens, then `OrdinalIgnoreCase`.
  **R18** `QueueDispatcher` created in Task 3. **R19** tests assert JSON text; `FakeEngine` rejects bare words.
  **R20** corrupt-backup names get `-2`, `-3`… on collision. **R21** the save-failure test locks with
  `FileShare.None`; `AtomicFile` retries `IOException`/`UnauthorizedAccessException`. **R22** the `[]` device-options
  fixture is labelled synthetic. **R23** palette timing: median of 20, 25 ms on CI, 5 ms locally. **R24**
  `--blame-hang-dump-type mini`, children killed in `finally`, test step `timeout-minutes: 45`. **R25** test TFMs as in
  the global constraints. **R26** `zse_set_event_callback` and `zse_abi_version` are exempt from the worker rule.
  **R27** palette Options use the Settings filter. **R28** the frequency group separator is U+0020. **R29**
  `ImportPlan.CenterHz`; `IsSdrppFolder == false` maps to `FolderError`. **R30** missing Files-list entries added.
  **R31** the 50 ms slider throttle was dropped (known limitation). **R32** `--iq-file` sets `float32=false` first.
  **R33** the sanitiser blocks reserved DOS stems and checks `GetFullPath` containment. **R34** reparse points are
  skipped; reads capped at 256 band plans / 64 colormaps. **R35** `Read` runs in `Task.Run`. **R36** an elevated picker
  failure gives a "type the path instead" message (known limitation). **R37** screenshots through
  `--screenshot` at the current scale; other scales are [HW] item 10. **R38** the uncovered spec items are recorded
  under "Notes for later phases". **R39** tests never play sound (`--mute`, the Native fixture sets the sink to None).
  **R40** `shell.json` values are clamped on load (P26).

## Rulings made on your behalf during execution (cost if wrong)
From the build ledger (local, not committed):
- Accept R1–R40 as proposed and fold them into the plan before Task 1. Cost: one plan revision.
- **Owner decisions (2026-11-17):** check CI every few tasks and at the end of each phase, not after every task; pause
  after Phase 1e for the owner's trial.
- Task 1: FlaUI pulls `System.Drawing.Common` 5.0.2 (critical advisory). Pin a patched version in
  `Directory.Packages.props`, test projects only (added to the allowed packages). Task 12 suppressed the advisory
  instead; ruled back to the pin (`System.Drawing.Common` 9.0.23). Cost: one test-only package.
- Task 1: 1e publishes .NET self-contained too (no runtime prerequisite for beginners). Cost: about +70 MB.
- Task 2 (accepted deviation): `AllowUnsafeBlocks` also on Native.Tests (`byte*` lambdas).
- Task 3: the owner test records owners right after `zse_init`, before the sink goes to None (`sink.Radio.Audio`
  exists only with the Audio sink). Cost: none.
- Task 3 review: `ShutdownDoesNotBlockCaller` bound 50 ms → 1 s (it includes JIT and thread start). Cost: none.
- Task 7: pin enforcement (`TierFilter.CanPin`) belongs to the caller (Task 8).
- CI flake fix (`3b6b2db5`): WARP frame-count waits were too tight, an edge probe was 1 px, and the CI disk stalls;
  waits now use real conditions with 45 s test timeouts.
- Task 10: the SearchText fallback is a word-start contiguous token match (a plain subsequence over help text gave junk
  results). Cost: fewer help-text hits.
- Task 12 CI fix (`01ece7b7`): Stop is enabled whenever the button reads Stop (`SOURCE_STARTED` can arrive before
  `zse_start` returns).
- Task 13 CI: Shell tests that wait on real I/O or background work use a shared `Bounded.Io` = 25 s, with test timeouts
  of at least 45 s. Cost: slower failure on a real hang. Applied as a mechanical sweep (`ef80af61`) checked by the
  controller without a review seat.
- Task 15 (M6): an import is allowed while the waterfall is detached; the attach-time `PaletteRefused` path renames a
  refused palette to `.json.bad` and says so (the dialog warns).
- Task 15 (accepted deviation): the Bookmarks section lists every bookmark list (`BookmarksViewModel.All`), including
  hidden ones.
- Exit-crash fix `41a3711c` (see "Notes for later phases").
- Task 16 init-send fix (`30da6f05`): no separate review seat; the final whole-branch review read it in full instead.
  Cost: one more fix wave if wrong.
- Final fix wave: the narrow-window toolbar uses measured compact steps and a "More" menu rather than a fixed
  breakpoint, so it holds at any DPI and source name. Cost: the preset picker must join the steps (Notes for 1d).
- Final fix wave: when an SDR++ import can't read the current radio mode, it skips the per-demodulator settings
  rather than risk leaving the radio in one of them. Cost: those settings are not imported in that rare case (the
  report lists each).
- Locked-save CI fix `9fce702a`: test-only (the product fails fast, about 370 ms); accepted without a review seat,
  mutation-checked.
- GPG agent cache raised to 8 h (owner-approved).

## CI lessons learned
- **The hosted runner stalls.** Disk stalls of several seconds and whole-runner freezes of about 20 s were seen (an
  fsynced `shell.json` save took 16 s; console output lagged 22 s behind the engine's log). Tests therefore wait on
  real conditions (frames ingested, files written, write attempts) with `Bounded.Io` (25 s) budgets, never on fixed
  sleeps or tight frame counts, and every timeout message carries diagnostics (rig age, attempts, settle times).
- **WARP is slow and variable:** wait for the renderer's ingest counter, not a number of frames.
- **Running the Shell suite alongside the Native and App suites** adds contention. If the stalls keep biting, run it in
  its own step.
- **The runner has no audio devices:** `SOURCE_STARTED` can arrive before `zse_start` returns, and the audio sink
  reports `DEVICE_LOST`. `--mute` and the None sink keep tests silent.
- **The exit-crash class** (0xC000027B after `Window.Close`) shows only in the process exit code. Tests that close the
  app assert exit 0.
- **The runner's screen is 1024×768**, so its window is about 1009 DIP and the toolbar is compact (Simple|Advanced in
  the "More" menu). Every fresh `UiSession` is narrowed to 1024 DIP (`UiSession.TestWidthDip`) so local runs match CI,
  and the UI tests reach the tier and search through `UiToolbar` (toolbar or "More" menu). A test that needs a
  toolbar control must not assume the full-width layout.
- **`SkipsFileLinkEntries`** is Inconclusive locally without the symlink privilege and runs on CI.
- **Pushing cancels the run in progress** (`cancel-in-progress`), so push at batch points.

## Deferred minors and parked items, by area
Items marked "final wave" go to the whole-branch review after Task 16.
- **Interop (Task 2, final wave):** `ZsrApi` doc nits (the "alphabetical" claim, `zsr_resize` is not "Quick");
  `NativeJson` should grow to `max(want, 2*len)`, with a test for `needed = ulong.MaxValue`.
- **Engine worker (Task 3, final wave):** an overflow counts a waiting engine `EVENTS_DROPPED` as 1 (log only); add a
  comment on the `IsIdleForTest` lock order.
- **Renderer host (Task 4, final wave):** the `Dispose` doc comment is stale about the deferred destroy.
- **Settings sync (Task 5, final wave):**
  - A failed telemetry fetch keeps stale readouts.
  - Carry-over is not limited to readOnly.
  - Missing tests: the `SameDescriptor` guard, and replace-forcing tests for visibility, range and new key.
  - Use a `JsonDocument.Parse("null")` constant.
- **View-models (Task 8):**
  - A stale echo may flash on a late `done` (option: count an echo only if it equals the last sent value).
  - A NaN mid-drag shows a brief stale value.
  - The ordering helpers are O(n²).
  - The persistence tests use an in-memory store (M5).
- **Main view-model (Task 9):** the tier echo flag is set by any core change (M3, a P21 weakness).
- **Palette (Task 10):** an exhausted shipped-folder budget skips the imported folder; the folder cap applies before
  the sort, so it picks an arbitrary 512 files.
- **Import (Task 11):** "skipped a link" is also said for vanished or locked files.
- **Window (Task 12):**
  - Mixed-DPI placement (M1): now [HW] item 28.
  - A redirect landing just after "exited" can be lost (a window of milliseconds).
  - No crash log if the `MainWindow` constructor throws (no Window yet).
  - A queued Stop compares state, not generation, so it could stop a restarted radio.
  - A CI-fix test asserts counts without draining the queue.
- **Waterfall input (Task 13):** `ManipulationMode` is set on a one-finger press ([HW] item 17).
- **Side panel and paths (Task 14):**
  - `..` is not normalised.
  - `COM¹²³`/`LPT¹²³` are not blocked.
  - Mapped drives pass (3 s bound).
  - The section flyout also opens on a right-click in the content.
  - `IsLoaded` inside `Unloaded` is unverified.
- **Palette overlay and bookmarks (Task 15):**
  - Removals share one notification id, so only the latest is undoable.
  - A formatting slip in `UiBookmarksTests`.
  - M2: a click on the title-bar row doesn't close the palette (1d, with the toolbar layout).
- **Exit-crash fix:** the guard is convention-only (async-void and `SynchronizationContext` continuations are
  unguarded), and the self-test trigger covers only `FrequencyBox`. Seat 2 found no live 0xC000027B path (M7); a
  `UiLifetime.Guard(Action)` helper plus a repo rule is the suggested hardening. [HW] item 26 watches for it. (The test
  now asserts the pending-edits log line.)
- **Task 16:** open issue 3 above (renderer-drawn nits, 1d).
- **Left by the final fix wave** (each judged OK to defer; the reason is in brackets):
  - Seat 1 m4: no test renders the RTL-SDR rows (the self-test and UI tests use the File source). [The mapping is
    covered by `MapsTheRealSchema`; rendering them needs the source selected in a test, and [HW] items 2–3 check them.]
  - Seat 1 m5: no app-level restart test for section expansion, bookmarks or a tier changed in the UI. [The store
    round-trip tests cover each; another 180 s App test per item is the cost.]
  - Seat 1 m7: `FakeEngine.TuneVfoAsync` takes an offset (see "Notes for later phases"). [Aligning it changes what many
    view-model tests expect; do it when 1d adds tuning view-models.]
  - Seat 2 M9: a second launch that arrives during shutdown restarts with the first launch's arguments. [Carrying
    them needs the redirected `AppActivationArguments` command line parsed and checked on real launches; the window is
    the 1–2 s of a shutdown, and the user can launch again.]
  - Seat 2 M10: an engine shutdown that fails with a status other than Timeout exits normally. [Whether any
    `zse_shutdown` failure leaves engine threads alive is an engine (1a) question; terminating on every failure would
    also change the startup-failure exit path. Revisit with the 1a owner before 1e.]
  - Seat 2 M11, part: repeated log lines are not rate-limited. [The 16 MiB daily cap bounds the disk and stops file
    I/O once reached.]
  - Re-review N3: the compact steps end at step 4 (Start as an icon). With a large Windows text size, a long source
    name or the 1d preset picker, an 800 DIP window can still overrun. [A further step means moving the source or mode
    picker into the "More" menu as a submenu of options, which is 1d layout work together with the preset picker;
    [HW] item 23 now checks a 150 % text size.]
  - Re-review N2 (residual): a Hz number box ignores a value whose text equals the box's own display of the current
    value (a read-back); typing the exact displayed text (`1.001 MHz` over 1 000 500 Hz) is therefore not sent, while
    any other text for the same number (`1001000`) is. [Indistinguishable from a read-back; no Int Hz default is off
    the 3-decimal grid.]
  - Seat 1 m8: the untracked `RESUME-HERE.md` in the worktree root is the controller's restart note; the controller
    deletes it at merge.
  - Seat 1 m9: CI on the head commit must be green before the PR is marked ready (the controller checks it).
  - Seat 2 declined items for the product owner: the test-only flags (`--test-*-delay`, `--simulate-engine-failure`,
    `--screenshot`) ship in Release builds (they affect only the local user's own process).

## Task list
Tasks 1–16 are complete, and so are the final whole-branch review and its fix wave (see below).

## Final review
Two read-only seats reviewed the whole branch (`8001ec44..053b0a0e`). Both said **Ready after fixes**, with no Critical
finding. One fix wave followed (`91056e64..95b1ea6b`, then this docs commit).

**Seat 1 (alignment and completeness): 3 Important, 9 Minor.** It confirmed the composition root, every Task 9–15
wiring note, all 168 planned test names, a `[Timeout]` on every test, the untouched engine and renderer, the product
rules and every 1d hook. Its Important findings, all fixed:
- **I1:** the toolbar needed about 1200 DIP and slid under the caption buttons in a narrower window (a 1366×768 laptop
  at 125 % opened clipped). Fixed with measured compact steps and a "More" menu (`7c93c18f`); self-test step
  `toolbar-narrow` at 800 DIP; [HW] item 23.
- **I2:** display keys missing from `shell.json` loaded as zero or false and left a spurious `.corrupt` copy. Fixed
  (`91056e64`), Shell tests `PartialDisplayKeeps…`.
- **I3:** this handoff had a stale [HW] item 6, a false "Saving…" claim, a mislabelled drag-region line and missing
  [HW] checks. Fixed in this document; [HW] items 23–28 added.

Its minors: m1 (no source-switch progress) fixed with a status message (`e54de589`, `SlowSourceSwitchShowsProgress`);
m2 (nine Native tests without cooperative timeouts) fixed (`95b1ea6b`); m3 (the 10 000 ms Shell timeout rule) and m6
(the Task 16 ruling) recorded above; m4, m5, m7, m8 and m9 deferred (see "Left by the final fix wave").

**Seat 2 (bugs, concurrency, robustness, security): 2 Important, 13 Minor.** It found no use-after-free in the
renderer host, correct worker cancellation and FIFO shutdown ordering, interop matching both headers, and bounded,
contained handling of untrusted input. Its Important findings, both fixed:
- **I1:** save failures never reached the user; a full or locked config folder lost a whole session silently. Fixed
  (`b4c6dbfc`): `settings-save-failed`/`bookmarks-save-failed` notifications, marshalled to the UI thread, once per
  failure streak; Shell test `SaveFailuresReachTheUserOncePerEpisode`.
- **I2:** an SDR++ import without a usable `selectedDemodId` left the radio in RAW or LSB. Fixed (`b8c28d6c`): the
  import ends in SDR++'s mode or the user's own; Shell tests `MissingSelectedDemodRestoresTheUsersMode`,
  `RefusedSelectedModeRestoresTheUsersMode`, `UnreadableModeSkipsDemodulatorSettings`.

Its minors fixed in the wave: M1 Hz number box read-back (`6cf4140a`), M2 colour picker (`6cf4140a`), M3 close during
an import (`6cf4140a`), M4 import preview timeout (`e54de589`, `PreviewThatNeverAnswersGivesUp`), M5 unique temp names
(`97543b9b`, `ConcurrentWritersDoNotShareATempFile`), M6 a bookmarks file without `lists` (`97543b9b`,
`FileWithoutListsIsBackedUpBeforeTheFirstSave`), M8 the exit-crash test assertion (`95b1ea6b`), M11 the daily log cap
(`97543b9b`, `DailyFileStopsAtItsLimit`) and M12 the ordering comment (`97543b9b`). M1–M3 have no automated test: no
setting uses a colour today, and the other two need focus changes or a close during a live import, which the self-test
can't drive reliably. M7, M9, M10 and the M11 rate limit are deferred (see "Left by the final fix wave"); M13 was a
confirmation that the earlier deferred minors stay minor.

Seat 1 judged every earlier deferred minor OK to defer except Task 16 open issue 2 (fixed above).

A scoped re-review of the wave found every finding addressed and one new Important, **N1**: the CI runner's
1024×768 screen gives the compact toolbar, so the UI tests that looked up `TierToggle` (about 20) would fail there.
Fixed in the N1 round: fresh UI sessions run at 1024 DIP like CI, and the tests use the tier and search through the
toolbar or the "More" menu (`UiToolbar`); readiness keys off the Start button. Its minors: N2 (the Hz box now compares
the text, so a typed different text for the rounded number is sent; the exact displayed text stays a read-back), N3
(no step after Start-as-icon: deferred, [HW] 23 checks a large text size) and N4 (the overflow ids are now in
`AutomationIds.cs`).
