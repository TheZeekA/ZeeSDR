<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# ZeeSDR Phase 1d: Beginner Experience Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Make ZeeSDR explain itself and get a beginner listening. Every setting gets a hover tooltip and an ⓘ/F1 help flyout. Six first-use TeachingTips introduce the core ideas, and the status bar coaches from engine events. A "What are you listening to?" preset picker sits on the toolbar. A first-run wizard detects the RTL-SDR, offers a WinUSB driver install, and starts a preset. Two more sources of reception arrive: `rtl_tcp`, and the core IQ settings (DC block, invert IQ, decimation). Spec §6.2, §6.5, §6.6, plus the deferred 1c items that belong here.

**Architecture:** The same three C# projects as 1c, plus four native pieces.
- `ZeeSDR.Shell` (no WinUI) gains four namespaces, all unit-tested with fakes:
  - `Help`: help pack, resolver, value meanings and tooltip text.
  - `Devices`: RTL-SDR USB classification and the driver view-model.
  - `Presets`: catalog, applier and picker view-model.
  - `Onboarding`: coach, tip scheduler and wizard view-model.
- `ZeeSDR.Native` gains the read-only SetupAPI device probe and the elevated driver-helper launcher.
- `ZeeSDR.App` renders the help button, flyout and tooltips, the preset picker, the TeachingTips, the wizard overlay and the driver dialog. It also gets a title bar that drags by every empty pixel.
- **Engine (C++):**
  - The core IQ front-end settings.
  - `rtl_tcp_source` ported to descriptors, with a bounded network layer.
  - A config repair that adds newly bundled modules.
- **Renderer (C++):** two overlay nits.
- **New native tool:** `zeesdr-driver-helper.exe`, which installs Windows' own WinUSB driver on one RTL-SDR interface, and only when the user has confirmed a UAC prompt.

**Tech Stack:** Unchanged from 1c: .NET SDK 10.0.404, Windows App SDK 1.8 (`Microsoft.WindowsAppSDK.WinUI` 1.8.260803003), CommunityToolkit.Mvvm 8.4.2, System.Text.Json (source-generated), MSTest 4.5.3, FlaUI.UIA3 4.0.0. The native side builds with C++20, CMake and vcpkg, and adds no new dependencies (Winsock, SetupAPI, CfgMgr32 and NewDev are Windows SDK libraries). ABIs: `zeesdr_core.dll` stays ABI **2** and `zeesdr_render.dll` stays ABI **1**.

**Spec:** `docs/superpowers/specs/2026-11-15-zeesdr-design.md`. Binding sections:
- §6.2 (help), §6.5 (presets) and §6.6 (wizard)
- §6.1 (descriptors and help fields) and §6.4 (Simple/Advanced lists)
- §8 (rtl_tcp; core DC block, IQ correction, invert IQ, decimation), §1 (product rules), §3 (constraints), §12 (testing), §13 (driver-elevation risk)

Inputs:
- `docs/superpowers/phase1c-handoff.md`, especially "Notes for 1d", "Known limitations" and "Deferred minors"
- the 1c plan `docs/superpowers/plans/2026-11-17-phase1c-shell.md` (conventions, P1–P27)
- `engine/zeesdr/abi/zeesdr_engine.h`
- `engine/sdrpp/source_modules/rtl_tcp_source/src/*` (upstream, unported)
- `engine/sdrpp/source_modules/rtl_sdr_source/src/{main.cpp,device_list.h,overload_meter.h}` (the porting pattern)

**Pre-flight rulings applied:** R1–R40 and D1–D3 (all accepted; scan `.superpowers/sdd/2026-11-19-phase1d-beginner-ux/preflight.md`). Each fix is written into the affected task's own text and the Global Constraints. Contested rulings: none.

## Global Constraints

- Every new source file starts with an SPDX line:
  - `// SPDX-License-Identifier: GPL-3.0-or-later` (C#, C++)
  - `<!-- SPDX-License-Identifier: GPL-3.0-or-later -->` (XAML, csproj, manifest, Markdown)
  - `# SPDX-License-Identifier: GPL-3.0-or-later` (CMake, PowerShell, YAML)

  JSON files (presets, the help pack, fixtures) can't carry comments.
- **Platform, projects, packages:** as 1c.
  - Windows 10 1809+, x64.
  - TFMs: Shell/Native `net10.0`, App `net10.0-windows10.0.26100.0`, test TFMs as 1c.
  - Package versions live only in `app/Directory.Packages.props`. **No new NuGet package and no new vcpkg port.**
- **ABIs are unchanged:** `zse_abi_version() == 2` and `zsr_abi_version() == 1`, and the app's startup check stays as it is.
  - Engine changes are limited to Tasks 1–3: core settings, the `rtl_tcp_source` module and bundled-module config repair. Renderer changes are limited to Task 4.
  - Every existing CTest stays green. Golden images change only where Task 4 says, and the commit lists them.
- **Threading (1c rules, unchanged):**
  - Every `zse_*` call runs on the `EngineWorker`. `zsr_create`, `zsr_destroy` and `zsr_recover` run on the UI thread.
  - View-models are UI-thread-affine. Timers post to the UI thread (1c P25).
  - SetupAPI enumeration and the driver-helper launch run on the thread pool (`Task.Run`), never on the UI thread or the engine worker.
- **No XAML work after `Window.Close`** (the 0xC000027B exit-crash class). Every `DispatcherQueueTimer`, `TryEnqueue` callback, `Task` continuation, `TeachingTip`/`Flyout` event and wizard poll that touches XAML returns at once when `UiLifetime.IsClosed`. New pending UI work joins the self-test trigger `QueueUiWorkForClose` (Task 15), and every test that closes the app asserts exit code 0.
- **Controls never send a value the user didn't pick:**
  - Loading the preset picker, the wizard, a help flyout, a TeachingTip or a coaching message sends nothing to the engine or `shell.json`. The picker's programmatic "Custom" re-selection sends nothing either.
  - A preset is applied only by a user's choice in the picker, the palette or the wizard's Finish.
  - Coaching never changes a setting: its actions only reveal a row or open the picker.
  - The 1c `settings-untouched` self-test step must still pass, and Task 14 extends it to the preset picker.
- **Elevation:** ZeeSDR itself never runs elevated and never asks to.
  - The only elevated code is `zeesdr-driver-helper.exe`. It is started only through `ShellExecuteEx` with the `runas` verb, so Windows shows its UAC prompt. That happens only right after the user clicks **Install driver** on a page that explains what will happen (Task 7 copy).
  - Nothing elevates at startup, from a timer, from a notification without a click, or as a retry.
  - The helper refuses to install unless all of these hold (R1):
    - it is elevated
    - the device is present
    - the device is an RTL-SDR **interface-0 instance**: a hardware id `USB\VID_vvvv&PID_pppp&MI_00` with a known VID:PID
  - It **never** binds the composite parent: the bare `USB\VID&PID` node, service `usbccgp`, compatible id `USB\COMPOSITE`. It reads the hardware ids, compatible ids and service itself after elevation and never trusts the caller for them.
  - It installs only the Microsoft-signed inbox `winusb.inf`, chosen by INF path and the `USB\MS_COMP_WINUSB` hardware id, never by a display string (R3). When an install fails it restores the device's original class GUID if it moved the device to `USBDevice` (R4); that is the only thing it restores, so a failure after the driver install itself started is not claimed to have changed nothing.
  - Only one helper runs at a time: the `Global\ZeeSDR.DriverHelper` mutex, exit code 8 (R15).
  - Static imports load from System32 only (`/DEPENDENTLOADFLAG:0x800`, with `cfgmgr32.dll` and `newdev.dll` delay-loaded; R10).
  - No test runs the helper without `--dry-run`. This is a code-review check in Tasks 7 and 16.
  - The 1e installer must install the helper per-machine (Program Files). A dev build or the portable zip carries the inherent unsigned-UAC risk (R10).
- **Network (`rtl_tcp`):** the host and port are untrusted input, validated by `zeesdr::parseRtlTcpEndpoint` (Task 2). Every network wait is bounded:
  - name lookup 5 s
  - connect 5 s
  - server greeting 3 s
  - data stall 10 s

  So `zse_start` returns within about 13 s, under the worker's 15 s Busy threshold. Every failure has a plain-language message (Task 2 copy).

  Sends are bounded (`SO_SNDTIMEO` 3 s). A `host` read from the config file goes through the same parser at load (R34). The socket is closed only by its owner after the worker has joined (R11). The read size is tied to `STREAM_BUFFER_SIZE` (R12).
- **RTL-TCP is never the default source:** it never reports itself available (R2), and a fresh config with no RTL-SDR still selects `File`.
- **Security (§6.5):**
  - A preset can set only the fields of the preset schema (Task 8). Unknown fields refuse the whole preset, so a preset can never carry `File` settings, source settings, `modules`, `modulesDirectory` or `resourcesDirectory`.
  - Preset files are untrusted: at most 64 KiB each, at most 64 files per folder, `MaxDepth` 16, finite numbers only, and reparse points are skipped.
  - The help pack is bundled (embedded resource), not read from disk.
- **Product rules (§1):**
  - Help copy is plain language.
  - Setting help comes from descriptors, and shell copy from the help pack (P2).
  - Nothing hidden by the tier or `visible` gets a tip or a coaching pointer. A tip whose target is hidden falls back (P4).
  - The Simple setting count of the 1c test `UiSettings.SimpleShowsAboutTenControls` (File selected) stays exactly 10 (R37).
    - Every new **core**, `app.*` and display setting in 1d is advanced-tier.
    - The RTL-TCP source's `host`, `port`, `gainMode`, `gain` and `overloadFraction` are Simple, but they show only while RTL-TCP is the selected source.
- **Tests:**
  - Every test method has `[Timeout(ms, CooperativeCancellation = true)]` and passes `TestContext.CancellationToken` to every `Bounded` wait.
  - Tests that wait on real I/O or background work use `Bounded.Io` (25 s) with test timeouts of **at least 45 000**. This is the Task 13 ruling of 1c, and it supersedes the old 10 000 ms Shell cap. Other limits: pure Shell tests at most 10 000, Native tests at most 60 000, App tests at most 180 000.
  - Waits use real conditions, never fixed sleeps. Every timeout message carries diagnostics.
  - **Time bounds survive runner stalls (R14).**
    - A test that proves a budget (a timeout path) asserts a lower bound (elapsed ≥ budget − 0.5 s) and an upper bound (≤ budget + 10 s).
    - A test that proves something is "fast" allows ≤ 5 s.
    - Self-test step waits use 25 s (`Bounded.Io`).
    - After Task 13, record the CI self-test duration in the progress log. If headroom against the `--self-test` deadline drops below 50 %, raise the deadline and give `SelfTest.PassesWithFileSource` `[Timeout(300000, …)]` (the one recorded exception to the 180 000 App cap).
  - Every test that reads an `internal` member across projects needs `InternalsVisibleTo` in that project's csproj, listed in the task's Files (R18).
  - Native and App test assemblies stay `[assembly: DoNotParallelize]`. Tests never play sound (`--mute`, the None sink).
- **UI tests run at the CI runner's screen** (1024×768: `UiSession.TestWidthDip` 1024, compact toolbar).
  - Each one calls `UiSession.RequireDesktop()` first. "No interactive desktop" is the only allowed `Inconclusive`.
  - They reach the tier, search and the preset picker through `UiToolbar` (toolbar or "More" menu), never assuming the full-width layout.
  - From Task 15 on, `UiSession.Start` passes `--skip-onboarding` unless a test asks for onboarding.
- **The self-test harness** (`--self-test`) gates CI. It implies `--skip-onboarding`, and its onboarding steps open the wizard and tips explicitly. New steps are listed per task, each with its own timeout.
  - The steps that change state are ordered after every step that assumes the 1c defaults: `preset-apply`, `wizard`, `tips`, `tip-fallback`, `coach`, `rtl-tcp` and `rtl-tcp-refused`.
  - Each such step restores what it changed (mode, band plan, side panel, source, `FirstRunCompleted`), and that restore is part of the step (R39).
- **Tests never need** hardware, a GPU (WARP), elevation or UAC. The network is optional (R35):
  - `rtl_tcp` tests use `127.0.0.1` listeners and the RFC 5737 address `192.0.2.1` (unroutable).
  - They also use the RFC 2606 name `nonexistent.invalid`. That test accepts both `BadName` and `NameTimeout`, so it passes with or without a DNS server.
  - No test calls `ShellExecute` with `runas` or installs a driver. The installer's process launch is injected (Task 7), and the real helper runs only with `--dry-run`.
  - Hardware checks are **[HW]** items for the owner.
- **Build:** run from `. scripts/devshell.ps1` (PowerShell 5.1, no `&&`).
  - Native: `cmake --build build/all-x64-<cfg>` and `ctest --test-dir build/all-x64-<cfg> --output-on-failure [-R <regex>]`.
  - App: `scripts/build-app.ps1 -Configuration <cfg>` and `scripts/test-app.ps1 -Configuration <cfg> [-Filter <expr>]`.
  - C#: `TreatWarningsAsErrors`, nullable, `latest-recommended`, and source-generated JSON only.
- A test named in this plan without listed assertions still needs at least one assertion that fails if the named behaviour is removed.
- One developer with Claude: tasks are strictly sequential. Push at batch points (after Tasks 3, 7, 12 and 16) and check CI.

## Review Focus

1. **A hostile, slow or wrong `rtl_tcp` server.** Cases: a name that never resolves, an unroutable IP, a port with nothing listening, a server that accepts and stays silent, an HTTP server on the port, a server that closes mid-stream or sends an odd byte count. Typed input too: `host:99999`, `a b`, `http://x/`. Expected: Start fails within about 13 s with a sentence that says what to check; the UI never freezes; a mid-stream loss looks like an unplugged dongle ("disconnected", Start again); I/Q never drifts out of alignment. Tests: Task 2 `RtlTcpEndpoint.ParsesAndRejects`, `RtlTcpProto.OddByteCountKeepsPairs`, `BoundedTcp.UnroutableTimesOutWithinBudget`; Task 3 `RtlTcpSource.SilentServerFailsWithinBudget`, `RtlTcpSource.NotRtlTcpServerSaysSo`, `RtlTcpSource.ServerCloseReportsLost`.
2. **The driver install going any way but "Yes, success".** Cases: UAC declined, the helper missing from a dev build, a locked-down PC (helper exits not-elevated or fails), the dongle unplugged between probe and install, a second click while the first install is still running. Expected: "Nothing changed" plus the Zadig steps; never a second UAC prompt without a new click; the button disabled while running. Tests: Task 7 `DriverSetup.DeclinedOffersGuidanceAndNoRetry`, `DriverSetup.InstallIsNotReentrant`, `DriverSetup.DeviceGoneSaysPlugBackIn`, `ElevatedDriverInstaller.MapsEveryExitCode`.
3. **A preset chosen while the source can't follow it.** Cases: the File source has a fixed centre, the radio is starting, a source switch is pending, the band is outside the RTL-SDR's range. Expected: mode, bandwidth, step and de-emphasis still apply, the result says plainly that the frequency could not be tuned, and nothing half-applies silently. Tests: Task 9 `PresetApplier.FixedCentreSourceAppliesModeAndSaysSo`, `PresetApplier.WaitsForPendingSourceSwitch`, `PresetApplier.ModeFailureStopsAndReports`.
4. **Onboarding stacking up.** Cases: wizard, TeachingTip, coaching notification, palette and import dialog at once; a tip whose target is collapsed (narrow window, closed side panel); closing the window while a tip timer or the wizard poll is pending. Expected: one overlay at a time, tips wait, the fallback target is used, no crash on close. Tests: Task 11 `TipScheduler.WaitsWhileBlocked`, `TipScheduler.NeverTwoAtOnce`; Task 15 `UiOnboarding.TipFallsBackWhenTargetHidden`, self-test `close-with-pending-tip`.
5. **Coaching spam and flapping.** Cases: overload toggling every second for minutes, squelch opening and closing, a station that fades. Expected: each rule speaks at most once per 5 minutes and never over a Warning (device lost), "Don't show this again" sticks across restarts, and coaching never changes a setting. Tests: Task 10 `Coach.FlappingOverloadIsRateLimited`, `Coach.MutedRuleStaysQuietAcrossRestarts`, `Coach.NeverChangesSettings`.

## Planner's calls (decisions made without asking; cost if wrong in brackets)

- **P1 Onboarding order and gating.**
  - On a config root whose `FirstRunCompleted` is false, the wizard opens once the window and the engine are ready.
  - TeachingTips start only after the wizard closes, or after startup when it doesn't show. Coaching runs whenever a source runs.
  - `--skip-onboarding` (test-only) suppresses the wizard and the tips but not coaching, and `--self-test` implies it.
  - The palette offers "Run the setup again" and "Show the tips again".

  [A 1c user's root gets the wizard once; Skip ends it.]
- **P2 Where help text lives** (the spec asks for `.resw` keyed by setting id, §6.1):
  - **Setting help comes from the descriptors.** Engine modules write `help` in `describeSettings()` (English, enforced by the engine's `Lint.*` tests and the shell's `SchemaLint`). App-owned settings write it in `AppDisplaySchema`/`AppHelpSchema`, and remote SmGui settings later get the generic text of §5.1a. The shell never invents help for a setting.
  - **Shell copy** (toolbar help, tips, coaching, wizard, driver page, value meanings, preset UI) lives in one **help pack**: `app/src/ZeeSDR.Shell/Help/help.en-US.json`, an embedded resource read by `HelpPack` (Task 6), with every key named in `HelpKeys` and pinned by a test. Preset labels and descriptions live in the preset files (§6.5).
  - The pack also has a per-setting `settings` override map (`"<owner>/<key>"` → any of the four fields). It is empty in 1d. It is the hook through which Phase 5 localisation replaces descriptor English without touching modules: `HelpResolver` lets a non-empty override field win.
  - Why not `.resw` now: `.resw` needs MRT Core and the WinUI app, but the view-models that compose this text live in the WinUI-free, headless-tested Shell. Phase 5 can generate `.resw` from the pack (one file per culture) mechanically. Recorded as a spec issue.

  [Phase 5 converts JSON to `.resw`: a script.]
- **P3 Help UI (§6.2):**
  - **Tooltip.** It sits on the whole setting row and on each toolbar control, and uses Windows' hover time (`SPI_GETMOUSEHOVERTIME`, 400 ms by default; WinUI has no delay property). The text is `TooltipText.Build`: label, `help.short`, then "Now: <value> — <meaning>" when `ValueMeaning` has one. It is rebuilt on `ToolTip.Opened`, so the value is current.
  - **ⓘ button.** An ⓘ button sits in `HelpSlot` on every row whose resolved `Short` is non-empty.
  - **Flyout.** ⓘ, F1 on a row and F1 on a toolbar control open `HelpCard` in a flyout. It shows the title, "What it does" (detail), "What changing it does" (effect), "When to change it" (whenToChange), the enum options with their help, and "Related" links (descriptor `related` keys) that reveal those rows. Empty parts are left out.
  - **Animated illustration.** 1d ships one: `Radio/bandwidth`, a passband narrowing over a mini waterfall. It is a 3 s XAML storyboard, static when `UISettings.AnimationsEnabled` is false. Other illustrations are Phase 5 polish (spec issue).
- **P4 TeachingTips (§6.2):** six tips, each shown at most once (marked seen when shown, persisted in `AppSettings.TipsSeen`), one at a time, at least 20 s apart, never while the wizard, a dialog or the palette is open. "Show the tips again" (`app.help/resetTips`) clears `TipsSeen` and `CoachingMuted`.

  | Id | Target | Shown after |
  |---|---|---|
  | `tune` | waterfall | the first `SourceStarted` + 5 s, or at once when the wizard finishes (§6.6 step 3) |
  | `vfo` | waterfall | `tune` was seen and the tuned frequency changed |
  | `zoom` | waterfall | the second tune, or 60 s of running |
  | `mode` | mode picker | a tune that moves more than 2 MHz |
  | `bandwidth` | `row:Radio/bandwidth` | the first change of `Radio/mode` |
  | `gain` | the selected source's `gainMode` row | the first overload, or 90 s of running a source that has `gainMode` |

  A target that is hidden or not realised (side panel closed, row collapsed, narrow toolbar) falls back to `SidePanelToggle`, with the tip text prefixed "In the settings panel: ". A tip on `TierToggle` or `PaletteButton` falls back to `ToolbarOverflow` (1c note; none of the six uses them).

  [Trigger heuristics: tuning them is copy, not structure.]
- **P5 Coaching (§6.2)**, which runs only while the selected source runs:
  - **Overload:** `OverloadChanged(true)` posts "Signal is clipping — try lowering Gain" (spec copy). When the source's `gainMode` is `auto` it posts "Signal is clipping — set Gain mode to Manual and lower Gain" instead. The status bar shows it at `StatusPriority.Coaching` for 10 s.
  - **Squelch:** `squelchEnabled` true on the radio, and its `squelchOpen` telemetry false continuously for 20 s, posts "Squelch is muting everything — lower it" (spec copy).
  - **Nothing received:** in the first 30 s after `SourceStarted`, the selected VFO's `snrDb` never reaches 6 dB, or no `snrDb` arrives. It applies to every source except `File`. The keyed notification `coach-nothing-received` (Informational) shows the help pack's device and antenna checklist, with the actions "Choose a preset" and "Don't show this again".
  - Each rule fires at most once per 5 minutes. A rule muted with "Don't show this again" goes into `AppSettings.CoachingMuted`. The advanced setting `app.help/coaching` (default on) turns coaching off.

  [The 6 dB/30 s threshold can misfire on a quiet airband channel; the checklist is informational.]
- **P6 Presets (§6.5):**
  - **Files:** one JSON file per preset in repo `presets/`, copied to `<exe>\presets\`. The user's own go in `%APPDATA%\ZeeSDR\presets\`. If an id appears in both, the shipped preset wins and the user file is logged.
  - **Schema** `zeesdr-preset/1` (Task 8). It has fixed fields only: frequency ranges, a tune frequency, mode, bandwidth, step (`Radio/snapInterval`), de-emphasis, a note, `infoOnly`, and `order`.
  - **Regional values.** `rangesHz`, `tuneHz`, `stepHz` and `deemphasis` may be `{"default": v, "regions": {"US": v2}}`. The region is `RegionInfo.CurrentRegion.TwoLetterISORegionName`. FM de-emphasis is 75 µs in the Americas and Korea, and the walkie-talkie band and pager channels differ by country.
  - **Apply order:**
    1. mode, then a wait (bounded at 2 s) until the catalog's `Radio/mode` equals the new mode, so visibility has caught up (R17)
    2. bandwidth, if visible for that mode
    3. step
    4. de-emphasis, if visible
    5. tune, but **only when the current frequency is outside the preset's ranges**, so a station you're on survives
    6. band plan: when the display's band plan is the default `General`, it becomes the region's plan (`RegionBandPlan.Pick`, which uses the real shipped plan names, R8). `None` or another chosen plan is never overridden.
  - `LastPreset` is saved after `Applied` **and** after `AppliedNotTuned` (R9).
  - **ADS-B** is `infoOnly`: choosing it shows its text and changes nothing.
  - **"Custom"** is the picker's last item. It is shown as current whenever the radio no longer matches the last applied preset (a different mode, or a frequency outside its ranges). Choosing it changes nothing. In the wizard it is "Just explore".
  - **Shipped presets (11):** FM broadcast · Airband (AM) · Marine VHF · Ham 2 m / 70 cm · HF ham SSB · Shortwave broadcast · PMR446 / FRS walkie-talkies · Weather satellites (137 MHz) · Pagers · ADS-B (info only) · Custom (built in, no file). Values are in Task 8.

  [Regional frequencies are best-effort; [HW] item 6 asks the owner to flag wrong ones.]
- **P7 First-run wizard (§6.6):** a full-window overlay (`FirstRunWizard`, not a `ContentDialog`, because the driver page and its result must live inside it). Its steps:
  1. **Welcome:** one sentence and Skip.
  2. **Your radio:** the probe result. Ready / Needs a driver (the driver page inline, Task 7) / Not found (it looks again every 2 s while this step shows), plus the link "My RTL-SDR is on another computer (rtl_tcp)".
  3. **What are you listening to?:** the presets plus "Just explore".
  4. **Ready:** a summary and **Start listening**.

  Nothing is applied before Finish. Finish selects RTL-SDR (or RTL-TCP, then reveals its host row and doesn't start), applies the preset, starts, sets `FirstRunCompleted`, and asks for the `tune` tip at the waterfall ("Click a bright line to tune to it.", spec copy). Skip, at any step, only sets `FirstRunCompleted`.
- **P8 Driver install (§6.6, §13): an explicit, explained, user-confirmed UAC step, with guidance as the fallback.** Not guidance-only, because §6.6 promises a one-click install and the Zadig step is what trips beginners. Not silent, because a driver change is a machine-wide change the owner must consent to, and Windows requires elevation for it anyway. How it works:
  - ZeeSDR detects the dongle without elevation (P9).
  - It shows a page that says what will happen in plain words:
    - which device
    - that WinUSB is Microsoft's own driver
    - that Windows will ask for permission and name an unknown publisher, because ZeeSDR is unsigned (§3)
    - that TV-tuner software won't use the stick afterwards, and how to undo it
  - Only **Install driver** launches `zeesdr-driver-helper.exe` with `runas`.

  The helper uses SetupAPI to install the **inbox, Microsoft-signed `%SystemRoot%\INF\winusb.inf` WinUSB driver** on that one present RTL-SDR interface-0 instance (`&MI_00`; never the composite parent, R1). It is the same action as Device Manager → Update driver → Let me pick → Universal Serial Bus devices → WinUsb Device. The driver node is chosen by INF path and the `USB\MS_COMP_WINUSB` hardware id, never by a localized description (R3).

  It does **not** use libwdi, as the spec suggested (ruling D1). libwdi signs a generated driver package with a self-made certificate that it adds to the machine's Trusted Root store, and it needs WDK co-installers in the build. The inbox driver needs neither.

  Whatever fails, the page offers the guided Zadig steps (§13). These cases are:
  - Declined: UAC answered No (error 1223).
  - Helper missing.
  - Not elevated.
  - No inbox driver node: the helper exits 6.
  - Failed.
  - Timed out: after 120 s. The button then stays disabled while the helper process is still alive (R15).
  - Another install running: the helper exits 8.

  Only Declined, HelperMissing, NotElevated, Refused, NotAnRtlSdr and DeviceGone may say "Nothing changed". Failed and NoInboxDriver say "Windows couldn't finish; your device may need the steps below" (R4).

  The helper is an `asInvoker`, windowless exe that checks elevation itself, so `--dry-run` runs unelevated in tests. It re-validates the device itself: present, known VID:PID, `&MI_00`, not `usbccgp`, no `USB\COMPOSITE` compatible id. It loads only System32 DLLs: `/DEPENDENTLOADFLAG:0x800`, `SetDefaultDllDirectories`, and `cfgmgr32.dll`/`newdev.dll` delay-loaded (R10).

  [If `DiInstallDevice` with a manually selected class driver can't bind WinUSB on some PCs (exit 6), the one-click path degrades to the Zadig steps there. 1e can then swap the helper's internals for libwdi without changing the app (same exit codes). [HW] item 2 checks it on the owner's PC.]
- **P9 Driver detection:**
  - `UsbProbe` (Native) enumerates present devices with `SetupDiGetClassDevsW(nullptr, L"USB", …, DIGCF_PRESENT | DIGCF_ALLCLASSES)`. For each device it reads the instance id, `SPDRP_HARDWAREID`, `SPDRP_COMPATIBLEIDS`, `SPDRP_SERVICE`, `SPDRP_FRIENDLYNAME`/`SPDRP_DEVICEDESC` and `CM_Get_DevNode_Status` (problem code).
  - `DriverClassifier` (Shell, pure) keeps **only interface-0 instances**: hardware id `USB\VID_vvvv&PID_pppp&MI_00` with the VID:PID in the RTL-SDR table, a service that isn't `usbccgp`, and no `USB\COMPOSITE` compatible id. The bare `USB\VID&PID` composite parent is always dropped (R1). RTL2832U sticks always enumerate as composite, so no RTL-SDR is lost by this.
  - The helper applies the same rule. Both are pinned by one shared case table (`tools/zeesdr-driver-helper/tests/id_cases.txt`), read by the gtest and by the C# test.
  - The VID:PID table is copied verbatim from librtlsdr's `known_devices[]` in the pinned rtlsdr-blog port into `tools/zeesdr-driver-helper/src/rtl_ids.h`, and C# `RtlUsbIds` mirrors it (a test compares them).
  - Each kept device is classified by its service: `WinUSB` → ready; empty or problem code 28/1 → no driver; anything else → another driver (for example `RTL2832UBDA`).
- **P10 `rtl_tcp` (§8):**
  - The upstream module is ported in place, keeping upstream's file layout, with ZeeSDR's pure helpers in new headers.
  - Owner `source.RTL-TCP`. Its settings are in Task 3.
  - **Gain** is in dB (0–49.6, step 0.1), like the RTL-SDR source, and is mapped to the server's gain index (command 13) with the tuner's gain table from the 12-byte `RTL0` greeting. An unknown tuner uses the R820T table.
  - The greeting is required: anything else is "not an rtl_tcp server".
  - An odd byte count carries its last byte to the next read.
  - A closed connection or a 10 s stall is `reportSourceLost`.
  - RTL-SDR's `OverloadMeter` is reused for `OVERLOAD` and `overloadFraction`.
  - RTL-TCP is never the engine's default source pick: it never calls `reportSourceAvailability("RTL-TCP", true)` (R2). `defaultSource()` (`engine.cpp`) returns the first source that reported available, so a network source reporting true would win on every PC without a dongle. A fresh config with no RTL-SDR selects `File`, and 1c `EngineHost.OwnersIncludeCoreRadioAndSources` (`selected == "File"`) stays valid unchanged except for the added owner.
  - The default sample rate is 1.024 MS/s (2 MB/s, kind to Wi-Fi).
  - The read size is `min(sampleRate / 100, 2 * (STREAM_BUFFER_SIZE - 1))` bytes, allocated once at start (R12).
  - The greeting's `gainCount` is used for logging and clamping only, never as an index.
- **P11 Core IQ settings land in 1d, not 1e:**
  - Keys: `core/iq.dcBlock` (SDR++'s "IQ correction", which is DC blocking), `core/iq.invert`, and `core/iq.decimation` (1–64, powers of two).
  - All three are advanced, in group `Source`, persisted under SDR++'s config keys `iqCorrection`, `invertIQ` and `decimation`. The engine already loads these keys.
  - Why 1d: 1d already changes the engine and regenerates the schema fixture, and 1e should be packaging only.
  - Upconverter frequency offsets (SDR++ "Offset mode") go to Phase 2 with the other sources (spec issue).
  - Spec mapping (D3): SDR++'s "IQ correction" *is* its DC blocker (`setDCBlocking(iqCorrection)`), so §6.4/§8's separate "DC block" and "IQ correction" become one setting. SDR++ core has no IQ-imbalance correction.
  - The live decimation change is `iqFrontEnd.setDecimation(n)` only. It already calls `core::setInputSampleRate`, which emits one `SAMPLE_RATE_CHANGED` (R13).
- **P12 Title bar (1c deferred minors):**
  - `SetTitleBar(TitleBar)` makes the whole title-bar row the caption.
  - `InputNonClientPointerSource.GetForWindowId(AppWindow.Id).SetRegionRects(NonClientRegionKind.Passthrough, …)` passes clicks through over every visible toolbar control, so the window drags by every empty pixel, including the gaps and the brand.
  - While the Ctrl+K palette is open, the passthrough region is the whole row, so a title-bar click reaches the palette's smoke layer and closes it (1c Task 15 M2).
  - A new most-compact toolbar step 5 moves the preset picker into the "More" menu, as a submenu "What are you listening to?" (1c re-review N3).
- **P13 Renderer nits (1c Task 16 open issue 3):**
  - The VFO chip's cap goes from 160 to 240 DIP, so "WFM · 100.000 MHz · 150 kHz" is never cut. It stays bounded.
  - The VFO reference (centre) and edge lines are not drawn inside the frequency-axis strip, so they no longer cross the axis numbers. They are drawn in `render/shaders/composite_ps.hlsl` (steps 2–3, `gFreqAxis` is already bound), not in `renderer.cpp`. The frosted fill stays (R16).
  - The axis strip stays Night in the light theme **by design** (1b P21: the whole waterfall area is Night in both themes). No change.
- **P14 Test seams:** `IUsbProbe`, `IDriverInstaller` (with an injected `ElevatedLaunch` delegate), `TimeProvider` everywhere, the region as a constructor string, and the helper's `--dry-run`. `FakeEngine.TuneVfoAsync` becomes **absolute** like the engine (1c deferred m7), with the affected tests updated in Task 9.
- **P15 `shell.json` additions** (all clamped by `Sanitize`):
  - `Coaching` (bool, default true)
  - `CoachingMuted` (distinct rule ids, at most 16)
  - `LastPreset` (`[a-z0-9-]{1,64}` or null)

  `FirstRunCompleted` and `TipsSeen` exist already.
- **P16 Bundled modules:** `ensureBundledModules(json&)` is declared in `config_repair.h`, with its body in `engine.cpp` beside `repairConfigImpl` (R27), and runs in the engine's config repair. Every bundled module file missing from `modules` is appended. A bundled module with no instance gets its default instance, unless that name is taken. A user's disabled instance stays disabled. This way a 1c config gains RTL-TCP.

## Pre-flight rulings R1–R40, D1–D3

These come from `.superpowers/sdd/2026-11-19-phase1d-beginner-ux/preflight.md`. All were accepted and are folded into the task text and the Global Constraints above, so implementers never need the scan. Contested rulings: none.

Blocking:
- **R1** The helper and the classifier match only an RTL-SDR **interface-0 instance** (`&MI_00`, not `usbccgp`, no `USB\COMPOSITE`). The bare `USB\VID&PID` composite parent is never accepted, and `DriverInstanceId.IsSafe`/`isSafeInstanceId` require `&MI_00`. The helper reads ids and service itself after elevation. One shared case table (`id_cases.txt`). Tests `HelperIds.RejectsCompositeParent`, `DriverClassifier.CompositeParentAndInterface1Ignored` (T5, T7).
- **R2** RTL-TCP never reports itself available, so it is never the default. Deterministic test `Sources.FreshConfigWithoutDongleSelectsFile` in the lifecycle tests. `EngineHost.OwnersIncludeCoreRadioAndSources` keeps `selected == "File"` (T3).

Important:
- **R3** The helper picks the WinUSB node by `InfFileName` + `USB\MS_COMP_WINUSB`, never by a localized description (T5).
- **R4** The class GUID is written only after a node is found and is restored on failure. Only six outcomes may say "Nothing changed" (T5, T6, T7).
- **R5** Config-value engine tests are pure (`zeesdr_tests`: `loadIqConfig`, `ensureBundledModules`). Live module tests use the default module_env config (T1, T3).
- **R6** Every non-readOnly RTL-TCP setting has full help. A fixture check in T3 catches the gap there, not in T6.
- **R7** `Onboarding/TipIds.cs` (the whole Onboarding contract block) is created in T6.
- **R8** The region → band-plan map uses the real plan names (`UK`, `China (Mainland)`, `Republic of Korea`), with BR dropped. Test `RegionBandPlan.EveryMappedNameExists` (T9).
- **R9** The UI test checks Custom after a mode change, not a tune-away. `LastPreset` is saved on `Applied` and `AppliedNotTuned` (T9, T14).
- **R10** The helper uses `/DEPENDENTLOADFLAG:0x800` with `cfgmgr32`/`newdev` delay-loaded and `/MT`. A PE-import CTest checks it. 1e installs the helper per-machine (T5, Hooks for 1e, T17).
- **R11** `BoundedTcp` waits on events with a separate `cancel()`. Only the owner calls `closesocket`. The lookup state lives until its completion. `SO_SNDTIMEO` is 3 s. Test `BoundedTcp.CloseDuringConnect` (T2, T3).
- **R12** The rtl_tcp read size is `min(rate/100, 2*(STREAM_BUFFER_SIZE-1))`, allocated once, with a `static_assert`. `gainCount` is never used as an index (T2, T3).
- **R13** The live decimation change is `setDecimation(n)` only, and the test checks exactly one `SAMPLE_RATE_CHANGED` per change (T1).
- **R14** Budget tests assert lower and upper bounds (≤ budget + 10 s), "fast" means ≤ 5 s, and self-test waits are 25 s. The self-test headroom is checked after T13, with a recorded 300 000 ms exception if needed (Global Constraints, T2, T3, T13–T16).
- **R15** Helper exit code 8 means another install is running (`Global\ZeeSDR.DriverHelper`). The installer keeps the process handle (`IsHelperRunning`), and the button stays disabled while the helper lives (T5, T7).
- **R16** The renderer fix is in `composite_ps.hlsl` (edge and reference lines skip `gFreqAxis`, the fill stays). The test compares selected and unselected frames (T4).
- **R17** `PresetApplier` waits (2 s max) for the mode to land before reading visibility. `FakeEngine` emits asynchronous visibility flips. Test `PresetApplier.AppliesDeemphasisAfterModeSwitch` (T9).

Minor:
- **R18** (M1) `InternalsVisibleTo ZeeSDR.App` in `ZeeSDR.Shell.csproj` (T10) and `ZeeSDR.Native.csproj` (T7).
- **R19** (M2) `AppHelpBackend` takes a `HelpPack` (T11).
- **R20** (M3) There is no `ToolbarHelpIds.Mode`; the mode picker uses the `Radio/mode` descriptor (T6, T13).
- **R21** (M4) `driver.explain` contains "Windows will ask" and `driver.zadigSteps` contains "Zadig", both pinned in T6.
- **R22** (M5) The preset picker's tooltip and F1 are added in T14.
- **R23** (M6) HelpCard links only reachable related keys (`RevealAdvanced`, and `ModePicker` for `mode`). The test uses `snapInterval` in Advanced (T13).
- **R24** (M6b) The onboarding UI tests pre-seed `firstRunCompleted`, `TipsSeen` and `CoachingMuted` (T15).
- **R25** (M7) A pure `SetupApi.ParseMultiSz` test; the probe test logs its count (T7).
- **R26** (M8) T13 tests use `[Timeout(180000, CooperativeCancellation = true)]`.
- **R27** (M9) File-list hygiene:
  - `AppPaths.cs`, `InteropLayoutTests.cs` and `UiShellTests.cs` are listed.
  - The `ensureBundledModules` body lives in `engine.cpp`.
  - The P4 target is `row:Radio/bandwidth`.
  - The router sits inside `Observed(...)`, and `PresetApplier` gets the unwrapped display backend.
  - Title-bar gaps stay a drag area under the wizard or a dialog.
- **R28** (M10) `helper_logic.cpp` is compiled into each target (no shared `/MT` library), and arguments are parsed with `CommandLineToArgvW` (T5).
- **R29** (M11) The wizard starts its next probe 2 s after the previous completes. Test `Wizard.SlowProbesNeverOverlap` (T12).
- **R30** (M12) Preset bounds: `bandwidthHz` 50–250 000, `stepHz` 1–1e9, and `tuneHz` inside its ranges per region (T8).
- **R31** (M13) `Coach` and `TipScheduler` read `Coaching`, `CoachingMuted` and `TipsSeen` live from the store (T10, T11).
- **R32** (M14) The direct-launch App tests see the wizard from T16 on; that is kept, and each must assert exit 0 (T16).
- **R33** (M15) One `DialogGate` for every `ContentDialog`, which also feeds `IsBlocked` (T15, T16).
- **R34** (M16) A config-file `host` is parsed at load (fallback `localhost`), `host` stores no port, and a failed command send after the greeting has its own message (T3).
- **R35** (M17) The network constraint is reworded to "network optional"; the `.invalid` test accepts both outcomes.
- **R36** (M18) `--screenshot-scene` is product code: its own commit and review in T17.
- **R37** (M19) The Simple-count constraint is reworded: RTL-TCP has Simple settings, but they show only when RTL-TCP is selected.
- **R38** (M20) `DecimationChangesEffectiveRate` writes and selects its own 1.024 MS/s WAV, then restores the path (T1).
- **R39** (M21) State-changing self-test steps are ordered late and restore what they changed (Global Constraints, T14–T16).
- **R40** (M22) The `DriverInstallOutcome → DriverState + help key` table (T7).

Spec deviations:
- **D1** WinUSB via the inbox `winusb.inf`, with a user-confirmed UAC helper and a Zadig fallback, instead of libwdi (§6.6). Accepted, conditional on R1, R3, R4, R10 and R15, all folded in. Exit codes 0–8 are frozen now.
- **D2** A JSON help pack instead of `.resw` (§6.1). Accepted, on the condition that keys are stable ids (`HelpKeys`) and never English text.
- **D3** Core IQ settings land in 1d instead of 1e. Accepted. SDR++'s "IQ correction" is its DC blocker, so it is one setting; there is no IQ-imbalance correction; offset tuning goes to Phase 2. The band-plan-overlay narrowing (§6.5) is recorded as a spec issue.

## Spec issues found (for the owner)

- §6.6 "bundled libwdi, elevated helper": the inbox WinUSB driver is installed through a SetupAPI helper instead (P8). It needs no self-signed root certificate and no WDK in the build. Same one click, same UAC prompt.
- §6.1 "help strings live in resource files (.resw)": descriptors plus a JSON help pack (P2). Phase 5 converts to `.resw`.
- §6.2 "a tiny animated illustration where it helps": only `Radio/bandwidth` in 1d; others in Phase 5.
- §6.2 tooltip "≈400 ms": the Windows hover time, 400 ms by default.
- §6.5 "NOAA/Meteor weather satellites": NOAA's APT satellites stopped transmitting in 2025. The preset is "Weather satellites (137 MHz)" and says so; decoding is Phase 4.
- §8 "offset tuning" (upconverter offsets): Phase 2 (P11).
- §6.4 Simple's "record" is still Phase 3 (recorder).
- §6.4/§8 "DC block" and "IQ correction": one setting, because in SDR++ they are the same DC blocker (D3).
- §6.5 "each preset … loads a band-plan overlay": 1d only switches the default `General` plan to the region's plan (P6). A user's own choice, including `None`, is kept.

## Hooks for 1e

- `zeesdr-driver-helper.exe` is built to `build/all-x64-<cfg>/bin/` and copied next to `ZeeSDR.exe` by `NativeBinaries.targets`. Its exit codes 0–8 and its arguments are fixed (Task 5), so its internals can change.
- The installer must install it **per-machine** (Program Files), never in a user-writable folder (R10). The portable zip carries the inherent risk of an unsigned elevated exe in a user-writable folder; the handoff documents it.
- `presets\*.json` are copied to the output folder, and the installer ships the folder.
- `modules\rtl_tcp_source.dll` is copied with the other modules.

---

## Shared contracts (`ZeeSDR.Shell`, new in 1d)

Tasks implement these exactly; bodies are the implementer's.

```csharp
namespace ZeeSDR.Shell.Help;
public sealed record TipText(string Title, string Text);
public sealed record ValueHint(double Below, string Text);   // applies when value < Below; JSON null Below = +∞ (last entry)
public sealed class HelpPack
{
    public const string SchemaId = "zeesdr-help/1";
    public static HelpPack Embedded { get; }                  // help.en-US.json, parsed once
    public static HelpPack Parse(string json);                // HelpPackException on any schema error
    public SettingHelp Toolbar(string id);                    // ToolbarHelpIds.*
    public TipText Tip(string id);                            // TipIds.*
    public string Text(string key);                           // HelpKeys.*; KeyNotFoundException for an unknown key
    public IReadOnlyList<string> Lines(string key);           // numbered steps (HelpKeys.*Steps)
    public IReadOnlyList<ValueHint> ValueHints(SettingId id); // exact "owner/key", else "source.*/key" for a source owner; [] if none
    public SettingHelp? Override(SettingId id);               // the pack's "settings" map; none in 1d
}
public static class HelpResolver { public static SettingHelp Resolve(SettingDescriptor d, HelpPack pack); }
public static class ValueMeaning { public static string? Describe(SettingDescriptor d, JsonElement value, HelpPack pack); }
public static class TooltipText { public static string Build(SettingDescriptor d, JsonElement value, HelpPack pack); }

namespace ZeeSDR.Shell.Devices;
public sealed record UsbDeviceRecord(string InstanceId, IReadOnlyList<string> HardwareIds, IReadOnlyList<string> CompatibleIds,
    string? Service, int ProblemCode, string? FriendlyName);
public enum DongleDriver { WinUsb, OtherDriver, NoDriver }
public sealed record RtlDongle(string InstanceId, string Name, DongleDriver Driver, string? Service);
public interface IUsbProbe { Task<IReadOnlyList<UsbDeviceRecord>> EnumerateAsync(CancellationToken ct); }
public enum DriverInstallOutcome { Installed, InstalledRebootRequired, Declined, Refused, NotAnRtlSdr, NotElevated, DeviceGone,
                                   NoInboxDriver, Failed, TimedOut, HelperMissing }
public sealed record DriverInstallResult(DriverInstallOutcome Outcome, int ExitCode, string Detail);
public interface IDriverInstaller
{
    bool IsAvailable { get; }                                                     // the helper exe exists
    bool IsHelperRunning { get; }                                                 // the last launched helper is still alive (R15)
    Task<DriverInstallResult> InstallAsync(string instanceId, nint ownerHwnd, CancellationToken ct);
}

namespace ZeeSDR.Shell.Presets;
public readonly record struct HzRange(double Low, double High) { public bool Contains(double hz) => hz >= Low && hz <= High; }
public sealed record Regional<T>(T Default, IReadOnlyDictionary<string, T> Regions) { public T For(string region); }
public sealed record Preset(string Id, int Order, string Label, string Description, Regional<IReadOnlyList<HzRange>> Ranges,
    Regional<double>? TuneHz, string? Mode, double? BandwidthHz, Regional<int>? StepHz, Regional<string>? Deemphasis,
    string? Note, bool InfoOnly, bool Shipped);
public sealed record PresetItem(string Id, string Label, string Description, bool IsCustom);  // Id "custom" for Custom
public enum PresetOutcome { Applied, AppliedNotTuned, InfoOnly, Failed }
public sealed record PresetResult(PresetOutcome Outcome, string Message);

namespace ZeeSDR.Shell.Onboarding;
public static class TipIds { public const string Tune = "tune", Vfo = "vfo", Zoom = "zoom", Mode = "mode", Bandwidth = "bandwidth", Gain = "gain"; }
public static class TipTargets { public const string Waterfall = "waterfall", ModePicker = "mode-picker", BandwidthRow = "row:Radio/bandwidth",
                                 GainRow = "row:gainMode", SidePanelToggle = "side-panel-toggle"; }
public sealed record TipRequest(string Id, string Target, TipText Text, bool Fallback);
public static class CoachRules { public const string Overload = "overload", SquelchClosed = "squelch-closed", NothingReceived = "nothing-received"; }
```

## File Structure

```
engine/zeesdr/core_settings.cpp  engine/zeesdr/engine.cpp                                       MODIFY (T1, T3)
engine/zeesdr/config_repair.h                                                                    MODIFY (T1: loader decl, T3: ensureBundledModules decl; bodies in engine.cpp)
engine/tests/test_config.cpp                                                                     MODIFY (T1, T3: pure config tests, zeesdr_tests)
engine/tests/test_engine_abi_lifecycle.cpp                                                       MODIFY (T3: default source)
engine/sdrpp/source_modules/rtl_tcp_source/src/{endpoint.h,rtl_tcp_proto.h,bounded_tcp.h,bounded_tcp.cpp}  CREATE (T2)
engine/sdrpp/source_modules/rtl_tcp_source/{CMakeLists.txt,src/main.cpp,src/rtl_tcp_client.h,src/rtl_tcp_client.cpp} MODIFY (T3)
engine/CMakeLists.txt  engine/tests/CMakeLists.txt                                               MODIFY (T1–T3)
engine/tests/{test_core_iq.cpp,test_rtl_tcp.cpp,test_rtl_tcp_source.cpp}                         CREATE (T1–T3)
render/src/gpu/text_layer.h  render/shaders/composite_ps.hlsl  render/tests/{test_text.cpp,test_overlays.cpp,golden/*}  MODIFY (T4)
tools/zeesdr-driver-helper/{CMakeLists.txt,zeesdr-driver-helper.manifest}                       CREATE (T5)
tools/zeesdr-driver-helper/src/{main.cpp,helper_logic.h,helper_logic.cpp,rtl_ids.h,install_winusb.h,install_winusb.cpp}
tools/zeesdr-driver-helper/tests/{test_helper_logic.cpp,id_cases.txt,check_pe_imports.cmake}     CREATE (T5)
CMakeLists.txt (top level)                                                                       MODIFY (T5)
presets/*.json (10 files)                                                                        CREATE (T8)
app/NativeBinaries.targets                                                                       MODIFY (T5)
app/src/ZeeSDR.Shell/
   ZeeSDR.Shell.csproj (T6 embedded pack; T10 InternalsVisibleTo ZeeSDR.App)
   Help/        HelpPack.cs HelpKeys.cs help.en-US.json HelpResolver.cs ValueMeaning.cs TooltipText.cs (T6)
   Devices/     UsbDeviceRecord.cs RtlUsbIds.cs DriverClassifier.cs DriverInstanceId.cs IUsbProbe.cs IDriverInstaller.cs (T7)
   Presets/     Preset.cs Regional.cs PresetCatalog.cs (T8)  PresetApplier.cs RegionBandPlan.cs (T9)
   Onboarding/  TipIds.cs (T6: TipIds, TipTargets, TipRequest, CoachRules)  Coach.cs (T10)  TipScheduler.cs (T11)
   Settings/    AppDisplaySchema.cs (T6 help)  AppHelpSchema.cs (T11)  SectionMapper.cs (T3, T11)
   Storage/     AppSettings.cs (T9, T10)  AppPaths.cs (T8: PresetsDir)
   ViewModels/  DriverSetupViewModel.cs (T7)  PresetPickerViewModel.cs (T9)  FirstRunWizardViewModel.cs (T12)
                SettingBackends.cs (T11: AppHelpBackend, AppBackendRouter)  MainViewModel.cs (T7, T11)
app/src/ZeeSDR.Native/
   ZeeSDR.Native.csproj (T7: InternalsVisibleTo ZeeSDR.App)
   Devices/     UsbProbe.cs ElevatedDriverInstaller.cs (T7)   Interop/ SetupApi.cs Shell32.cs (T7)
app/src/ZeeSDR.App/
   Controls/    HelpCard.xaml(.cs) HelpIllustrations.cs (T13)  SettingRow.xaml(.cs) (T13)
   Services/    HelpPresenter.cs (T13)  TitleBarRegions.cs (T14)  OnboardingHost.cs (T15)
   Views/       FirstRunWizard.xaml(.cs) DriverSetupView.xaml(.cs) DriverDialog.xaml(.cs) (T16)  CommandPalette.xaml.cs (T14)
   MainWindow.xaml(.cs) AutomationIds.cs CommandLine.cs Composition/ShellComposition.cs SelfTest/SelfTestRunner.cs (T13–T16)
   ZeeSDR.App.csproj (T8: presets copy)
app/tests/ZeeSDR.Shell.Tests/  Fixtures/schema-v2.json (T3 regen)  Fixtures/presets-hostile/** (T8)
   HelpPackTests.cs (T6) DriverClassifierTests.cs DriverSetupViewModelTests.cs (T7) PresetCatalogTests.cs (T8)
   PresetApplierTests.cs PresetPickerViewModelTests.cs (T9) CoachTests.cs (T10) TipSchedulerTests.cs AppHelpSchemaTests.cs (T11)
   FirstRunWizardViewModelTests.cs (T12)  Fakes/{FakeUsbProbe.cs,FakeDriverInstaller.cs} (T7)  Fakes/FakeEngine.cs (T9)
app/tests/ZeeSDR.Native.Tests/ UsbProbeTests.cs ElevatedDriverInstallerTests.cs DriverHelperTests.cs InteropLayoutTests.cs (T7)
app/tests/ZeeSDR.App.Tests/    UiHelpTests.cs (T13) UiPresetTests.cs UiShellTests.cs (T14) UiOnboardingTests.cs (T15, T16) UiDriverTests.cs (T16)
                               UiSession.cs UiToolbar.cs CommandLineTests.cs SelfTestTests.cs AppOutputTests.cs (modify)
README.md  docs/superpowers/phase1d-handoff.md  docs/superpowers/plans/ROADMAP.md                                    (T17)
```

---

### Task 1: Engine — core IQ front-end settings

**Files:**
- Modify: `engine/zeesdr/core_settings.cpp` (new `appendIqDescriptors`, handler branch), `engine/zeesdr/engine.cpp` (live decimation; `loadIqConfig`), `engine/zeesdr/config_repair.h` (declares `loadIqConfig`), `engine/tests/CMakeLists.txt`, `engine/tests/test_config.cpp` (pure cases, `zeesdr_tests`)
- Create: `engine/tests/test_core_iq.cpp` (live cases, in `zeesdr_module_tests` on the **default** module_env config, R5)

**Interfaces:**
- Produces, on owner `core`, group `"Source"`, `Tier::Advanced`, each with all four help fields in plain language:
  - `iq.dcBlock`: bool, label "Remove the centre spike", default false, config key `iqCorrection`. Its help names SDR++'s "IQ correction".
  - `iq.invert`: bool, label "Swap I and Q (mirror the spectrum)", default false, config key `invertIQ`.
  - `iq.decimation`: enum with values `"1" "2" "4" "8" "16" "32" "64"` and labels "Off", "2×" … "64×", default `"1"`, config key `decimation` (int). Its option help says each step halves the visible width and lowers the CPU load.
- Setting `iq.decimation` while running calls `sigpath::iqFrontEnd.setDecimation(n)` **only**, under the same lock as the existing `setFFTSize` path (R13). `IQFrontEnd::setDecimation` already calls `core::setInputSampleRate`, which emits `SAMPLE_RATE_CHANGED` (with the new `effectiveSampleRate`) and runs `onSampleRateChanged`. So the VFOs are re-clamped and the view resets as for any rate change, and nothing is announced a second time.
- `struct IqConfig { bool dcBlock; bool invert; int decimation; std::vector<std::string> warnings; }`; `IqConfig loadIqConfig(const nlohmann::json& conf)`. It is pure, declared in `config_repair.h` and defined in `engine.cpp`. It uses the existing `validDecimation`: a value outside the options (for example `decimation: 3`) becomes 1 with a warning naming `decimation`. Init calls it and emits each warning as a LOG warning.

- [ ] **Step 1: Write the failing tests:**
  - Pure, in `test_config.cpp` (`zeesdr_tests`, no modules, R5):
    - `CoreIqConfig.LoadsSdrppValues`: `{decimation 8, invertIQ true, iqCorrection true}` → `{true, true, 8}` with no warnings.
    - `CoreIqConfig.BadDecimationRepaired`: `decimation 3` → 1, and a warning mentions `decimation`. A string `"x"` or a missing key → 1.
  - Live, in `test_core_iq.cpp`, on the `module_env` engine with its **default** config (no pre-init IQ hooks, so no other module test sees a changed rate). Every wait is bounded at 5 s + 10 s per R14.
    - `CoreIq.SchemaHasThreeAdvancedSourceSettings`: the `core` schema has `iq.dcBlock`, `iq.invert` and `iq.decimation`, each `tier "advanced"`, `group "Source"` and with non-empty `help.detail`, `effect` and `whenToChange`.
    - `CoreIq.DcBlockPersists`: setting `true` makes `zse_get_value` return `true`, and after the save the config has `iqCorrection == true`. The test restores `false`.
    - `CoreIq.DecimationChangesEffectiveRate`:
      1. The module_env File seed runs at 250 kS/s, so the test writes its own 1 024 000 S/s WAV (`<root>/iq_100000000Hz.wav`, 2 s) and selects it as `source.File/path` (R38).
      2. Set `"4"` → **exactly one** `SAMPLE_RATE_CHANGED` with `effectiveSampleRate == 256000` arrives (no second one within 1 s), and the `Radio` VFO's passband lies within ±128 000 Hz.
      3. Set `"1"` → 1 024 000 again.
      4. Afterwards the test restores the original path.
- [ ] **Step 2: Run** `ctest --test-dir build/all-x64-debug -R "CoreIq"` → FAIL.
- [ ] **Step 3: Implement** in `core_settings.cpp` next to `appendFftDescriptors`, persisted with the same `persist()` helper. The init path in `engine.cpp` uses `loadIqConfig`.
- [ ] **Step 4: Run** `-R "CoreIq|Lint|ModuleSchemas|RadioGolden"` → PASS. Run the whole CTest suite → no regressions.
- [ ] **Step 5: Commit:** `feat(engine): core IQ settings (DC block, invert IQ, decimation) as descriptors`

### Task 2: Engine — rtl_tcp endpoint, protocol and bounded TCP units

**Files:**
- Create: `engine/sdrpp/source_modules/rtl_tcp_source/src/{endpoint.h,rtl_tcp_proto.h,bounded_tcp.h,bounded_tcp.cpp}`, `engine/tests/test_rtl_tcp.cpp`
- Modify: `engine/tests/CMakeLists.txt` (add `test_rtl_tcp.cpp` and `../sdrpp/source_modules/rtl_tcp_source/src/bounded_tcp.cpp` to `zeesdr_module_tests`, with that `src/` on the include path, linking `ws2_32`)

**Interfaces** (namespace `zeesdr`; the headers are free of SDR++ GUI code):
- `endpoint.h`:
  - `struct RtlTcpEndpoint { bool ok; std::string host; std::optional<int> port; std::string error; };`
  - `RtlTcpEndpoint parseRtlTcpEndpoint(std::string_view text)`. It trims, then strips a leading `rtl_tcp://` or `tcp://`. It accepts `name`, `name:port`, an IPv4 address with optional port, `[v6]`, `[v6]:port`, and a bare IPv6 address (two or more colons, no port). Names use `[A-Za-z0-9.-]`, with labels of 1–63 characters and at most 253 in total; ports are 1–65535. Anything else returns `ok == false` with `error` = "Type a computer name or IP address, like 192.168.1.20 or raspberrypi.local (optionally followed by :1234)."
- `rtl_tcp_proto.h`:
  - `struct RtlTcpGreeting { uint32_t tunerType; uint32_t gainCount; };`
  - `std::optional<RtlTcpGreeting> parseGreeting(const uint8_t* p, size_t n)`. It needs exactly 12 bytes starting with `RTL0`, with big-endian fields, and `gainCount` clamped to 64.
  - `std::array<uint8_t,5> encodeCommand(uint8_t cmd, uint32_t param)` (big-endian, packed).
  - `const std::vector<int>& tunerGainTable(uint32_t tunerType)`, in tenths of a dB. The tables are copied from librtlsdr: E4000, FC0012, FC0013, FC2580, R820T and R828D. An unknown type gets the R820T table.
  - `int gainIndexForDb(uint32_t tunerType, double db)` (nearest step).
  - `class IqConverter { size_t convert(const uint8_t* in, size_t n, dsp::complex_t* out); }`. It holds at most one leftover byte between calls, and `(b - 127.5f) / 127.5f` per component.
- `bounded_tcp.h`:
  - `enum class TcpError { None, BadName, NameTimeout, Refused, ConnectTimeout, Unreachable, Closed, Stalled, Io };`
  - `class BoundedTcp` (one connection) with:
    - `TcpError connect(const std::string& host, int port, std::chrono::milliseconds resolveBudget, std::chrono::milliseconds connectBudget)`:
      - It resolves with `GetAddrInfoExW` (overlapped, event wait, `GetAddrInfoExCancel` on timeout).
      - The lookup state (`OVERLAPPED`, result pointer, event) is heap-held. After a cancel it is freed only once the completion event fires. The wait for that is bounded at 2 s; if the event still hasn't fired, the state is deliberately leaked and logged (R11).
      - It then tries at most 4 addresses with a non-blocking connect, within the shared budget.
      - It waits on `WSAWaitForMultipleEvents({socketEvent, cancelEvent})`, so `cancel()` also ends a connect in progress.
    - `TcpError recvExact(uint8_t*, size_t, std::chrono::milliseconds)` and `int recvSome(uint8_t*, size_t, std::chrono::milliseconds)` (>0 bytes, 0 timeout, <0 closed, error or cancelled). Both wait with `WSAEventSelect` + `WSAWaitForMultipleEvents({socketEvent, cancelEvent})`, never with a bare `select`/`recv` that another thread could pull the socket out from under (R11).
    - `bool sendAll(const uint8_t*, size_t)`: bounded by `SO_SNDTIMEO` 3 s.
    - `void cancel()`: thread-safe, any thread. It sets the cancel event and calls `shutdown(SD_BOTH)`; it never calls `closesocket`.
    - `void close()`: owner only, after the worker that uses the socket has joined. It calls `closesocket`, and the destructor calls it too.

    Winsock is initialised once per process (`WSAStartup` in a function-local static).
  - `constexpr size_t maxReadBytes(double sampleRate)` = `min(sampleRate / 100, 2 * (STREAM_BUFFER_SIZE - 1))`, in `rtl_tcp_proto.h` (R12). The module allocates its read buffer of this size once at start. A `static_assert` checks that the highest offered rate (3.2 MS/s) gives at most `2 * (STREAM_BUFFER_SIZE - 1)` bytes.
- Error copy, used by Task 3 (exact, with `{host}`/`{port}` substituted):
  - BadName: "Couldn't find the computer “{host}”. Check the name, or use its IP address (for example 192.168.1.20)."
  - NameTimeout: "Looking up “{host}” took too long. Check your network connection, or use the IP address instead."
  - Refused: "{host} answered, but nothing is listening on port {port}. Is rtl_tcp running there? Start it with: rtl_tcp -a 0.0.0.0"
  - ConnectTimeout / Unreachable: "No answer from {host}:{port} within 5 seconds. Check that the computer is on and on your network, and that its firewall allows port {port}."
  - Greeting timeout: "{host}:{port} accepted the connection but sent nothing. Is rtl_tcp running there, and is another program already connected to it?"
  - Greeting wrong: "{host}:{port} isn't an rtl_tcp server (it didn't introduce itself as one). Check the port number."

- [ ] **Step 1: Write the failing tests** in `test_rtl_tcp.cpp`:
  - `RtlTcpEndpoint.ParsesAndRejects`, as a table:
    - accepted:
      - `"192.168.1.5"` → host and no port
      - `" pi.local:1235 "` → port 1235
      - `"[::1]:1234"` → `::1`, 1234
      - `"::1"` → `::1`, no port
      - `"rtl_tcp://h:99"` → `h`, 99
    - rejected: `""`, `"a b"`, `"h:0"`, `"h:70000"`, `"h:abc"`, a 300-character name, `"http://x/y"`, `"h;rm"`, a label of 64 characters.
  - `RtlTcpProto.GreetingValid`: `RTL0` + type 5 + 29 → `{5,29}`. `GreetingBadMagic`: `HTTP` → nullopt. `GreetingShort`: 11 bytes → nullopt.
  - `RtlTcpProto.CommandIsBigEndian`: `encodeCommand(1, 100000000)` = `01 05 F5 E1 00`.
  - `RtlTcpProto.GainDbToIndexPerTuner`: R820T 0 dB → 0, 49.6 → 28, 30.0 → the nearest index. An unknown tuner uses R820T.
  - `RtlTcpProto.OddByteCountKeepsPairs`: feeding `{0,255,128}` then `{127}` yields one sample `(-1, +1)` and then one sample ≈ `(0.0039, -0.0039)`. No sample is lost or shifted over 10 000 random splits of a known buffer.
  - `RtlTcpProto.MaxReadBytesFitsStreamBuffer`: 3.2 MS/s → ≤ `2 * (STREAM_BUFFER_SIZE - 1)`, and 1.024 MS/s → 10 240.
  - `BoundedTcp.ConnectsToLoopbackListener` (a gtest-owned listener on `127.0.0.1:0`).
  - `BoundedTcp.RefusedIsFast`: a port just closed on `127.0.0.1` → `Refused` within 5 s. Windows retries a refused SYN, so 5 s is the R14 "fast" bound.
  - `BoundedTcp.UnroutableTimesOutWithinBudget`: `192.0.2.1:1234`, budgets 5 s/5 s. Either `Unreachable` (any time), or `ConnectTimeout` with elapsed in [4.5 s, 15 s] (R14).
  - `BoundedTcp.InvalidNameFailsWithinBudget`: `nonexistent.invalid` → `BadName` or `NameTimeout` in ≤ 15 s. Both are accepted, so it passes with or without DNS (R35).
  - `BoundedTcp.CloseUnblocksRecv`: `recvSome` with 30 s on a silent listener returns < 0 within 5 s of `cancel()` from another thread. Then `close()` on the owner thread succeeds.
  - `BoundedTcp.CloseDuringConnect`: `cancel()` 100 ms into a connect to `192.0.2.1` → `connect` returns within 5 s. Destroying the object afterwards doesn't crash, which proves the lookup and socket state outlive the cancel.
- [ ] **Step 2: Run** `ctest -R "RtlTcpEndpoint|RtlTcpProto|BoundedTcp"` → FAIL.
- [ ] **Step 3: Implement.** No exceptions cross these APIs. The converter writes at most `n/2 + 1` samples (the caller sizes the buffer).
- [ ] **Step 4: Run** the same → PASS, then run it 5 times in a row (`ctest --repeat until-fail:5`) → PASS.
- [ ] **Step 5: Commit:** `feat(rtl_tcp): endpoint parsing, protocol helpers and bounded TCP with plain-language errors`

### Task 3: Engine — rtl_tcp source on descriptors, bundled modules, fixture

**Files:**
- Modify:
  - `engine/sdrpp/source_modules/rtl_tcp_source/src/{main.cpp,rtl_tcp_client.h,rtl_tcp_client.cpp}` and `CMakeLists.txt` (link `ws2_32`)
  - `engine/CMakeLists.txt` (`OPT_BUILD_RTL_TCP_SOURCE` ON, `zeesdr_module(rtl_tcp_source)`)
  - `engine/zeesdr/engine.cpp` (`kDefaultModules` + `"rtl_tcp_source.dll"`, `defaultConfig` instance `"RTL-TCP Source"`)
  - `engine/zeesdr/config_repair.h` (declares `ensureBundledModules`; the body is in `engine.cpp` beside `repairConfigImpl`)
  - `engine/tests/{CMakeLists.txt,test_config.cpp,test_module_schemas.cpp,test_engine_abi_lifecycle.cpp}`
  - `app/tests/ZeeSDR.Shell.Tests/Fixtures/schema-v2.json` (regenerated)
  - Shell and Native tests that count owners or settings
  - `app/src/ZeeSDR.Shell/Settings/SectionMapper.cs` (core group `Source` → source section)
  - `app/tests/ZeeSDR.Shell.Tests/SectionMapperTests.cs`
- Create: `engine/tests/test_rtl_tcp_source.cpp`

**Interfaces:**
- Source name `RTL-TCP` (as upstream), owner `source.RTL-TCP`.
- Settings:

  | Key | Type | Tier | Details |
  |---|---|---|---|
  | `host` | string | simple | group "Server", default `"localhost"` |
  | `port` | int | simple | 1–65535, default 1234 |
  | `gainMode` | enum | simple | `auto`/`manual`, labels "Automatic"/"Manual" |
  | `gain` | float | simple | dB 0–49.6, step 0.1, `visibleWhen gainMode=='manual'` |
  | `sampleRate` | enum | advanced | the option values and labels of `source.RTL-SDR/sampleRate`; default `"1024000"` |
  | `directSampling` | enum | advanced | as RTL-SDR |
  | `ppm` | int | advanced | as RTL-SDR |
  | `biasT` | bool | advanced | |
  | `offsetTuning` | bool | advanced | |
  | `rtlAgc` | bool | advanced | |
  | `overloadFraction` | float | simple | readOnly, as RTL-SDR |

  **Every non-readOnly setting** (Simple and Advanced) has all four help fields (R6). The keys it shares with RTL-SDR reuse RTL-SDR's text. `host`'s help names rtl_tcp ("a small program that shares an RTL-SDR over the network").
- `host` set:
  - The value goes through `parseRtlTcpEndpoint`. When it carries a port, `port` is set too (`setFromModule`), and `host` stores the host only, without the port. A parse error rejects the set with the parse message.
  - A `host` read from `rtl_tcp_config.json` at load also goes through the parser; an invalid one falls back to `localhost` with a LOG warning (R34).
  - `host`, `port` and `sampleRate` set while running → rejected with "Stop the radio before changing the server." (upstream disables them while running).
- `start`:
  1. `BoundedTcp::connect` (5 s / 5 s), then `recvExact` of 12 bytes in 3 s, then `parseGreeting`.
  2. Then it sends the commands: frequency, sample rate, PPM, direct sampling, RTL AGC, bias-T, offset tuning, then gain mode and the gain index. These are upstream's commands with ZeeSDR's dB-to-index mapping.
  3. A failure calls `zeesdr::reportSourceStartFailed("RTL-TCP", <Task 2 copy>)`. A command send that fails after the greeting reports "{host}:{port} stopped answering while ZeeSDR was setting it up. Try Start again." (R34)
- The worker:
  - It reads up to `maxReadBytes(sampleRate)` bytes with `recvSome(…, 1 s)`, into a buffer allocated once at start (R12), and converts with `IqConverter`.
  - It feeds `OverloadMeter`. The `#include` is `"../../rtl_sdr_source/src/overload_meter.h"`, a librtlsdr-free header.
  - A close calls `reportSourceLost("RTL-TCP", "The rtl_tcp server closed the connection.")`. Ten consecutive empty seconds call `reportSourceLost("RTL-TCP", "No data from the rtl_tcp server for 10 seconds.")`.
- `tune` above 4 294 967 295 Hz is clamped, with a LOG warning (the protocol field is 32-bit).
- **RTL-TCP never calls `reportSourceAvailability(…, true)`** (R2). The module simply doesn't call it. Its only reader is `defaultSource()`, which returns the first source that reported available; a network source reporting true would become the default on every PC without a dongle, and a beginner's first Start would try `localhost:1234`.
- `stop()` calls `BoundedTcp::cancel()`, joins the worker, then calls `close()` (R11).
- `ensureBundledModules(nlohmann::json& conf)` per P16, called from the config repair at init.
- `SectionMapper.Map` rule 3 gains: core, group `"Source"` → `SectionIds.Source`.

- [ ] **Step 1: Write the failing tests:**
  - `test_rtl_tcp_source.cpp`, on the `module_env` engine. A `FakeRtlTcpServer` (a gtest-owned thread on `127.0.0.1:0`) sends a configurable greeting and then u8 noise with a tone, and records the 5-byte commands it receives.
    - `RtlTcpSource.StreamsFromLoopbackServer`: select `RTL-TCP`, set host `"127.0.0.1"` and the port, `zse_start` → OK. Then: `SOURCE_STARTED`, the FFT ring generation advances within 5 s, and the server received command 1 (the centre frequency) and command 2 (sample rate 1 024 000).
    - `RtlTcpSource.ManualGainSendsIndex`: `gainMode manual`, `gain 49.6` → the server receives command 3 with 1 and command 13 with 28.
    - `RtlTcpSource.HostWithPortSetsBoth`: `"127.0.0.1:4321"` makes `port` read 4321.
    - `RtlTcpSource.BadHostRejectedWithMessage`: `"a b"` → `ZSE_ERR_REJECTED`, and the last error starts with "Type a computer name".
    - `RtlTcpSource.HostWhileRunningRejected`.
    - `RtlTcpSource.RefusedSaysNothingListening`: a closed port on `127.0.0.1` → `zse_start` returns `ZSE_ERR_DEVICE` within 5 s ("fast", R14), and the error contains "nothing is listening".
    - `RtlTcpSource.SilentServerFailsWithinBudget`: the server accepts and stays silent → failure with elapsed in [2.5 s, 13 s] (the 3 s greeting budget, R14), containing "sent nothing".
    - `RtlTcpSource.NotRtlTcpServerSaysSo`: the greeting is `HTTP/1.1 200` → the error contains "isn't an rtl_tcp server".
    - `RtlTcpSource.ServerCloseReportsLost`: the server closes after 1 s of streaming → `DEVICE_LOST` with message "The rtl_tcp server closed the connection." and `SOURCE_STOPPED {"reason":"lost"}` within 15 s (R14).
    - `RtlTcpSource.OwnerListed`: on the default module_env config (which now lists `rtl_tcp_source.dll`), `zse_list_owners` contains `source.RTL-TCP` (R5).
  - `test_engine_abi_lifecycle.cpp` (it already scripts `reportSourceAvailability`), `Sources.FreshConfigWithoutDongleSelectsFile` (R2): this is a deterministic rewrite of the planned "never default" test.
    - A fresh config dir with every bundled module loaded, including RTL-TCP, and no RTL-SDR reporting available → `zse_get_selected_source` returns `"File"`.
    - The same with RTL-SDR reporting available → `"RTL-SDR"`.
    - In neither case `"RTL-TCP"`.
  - Pure, in `test_config.cpp` (`zeesdr_tests`, no modules, R5):
    - `Config.AddsMissingBundledModules`: a 1c-style JSON without `rtl_tcp_source.dll` → `ensureBundledModules` appends it to `modules` and adds instance `"RTL-TCP Source"` → `rtl_tcp_source`, enabled.
    - `Config.KeepsDisabledBundledInstance`: `"RTL-TCP Source"` with `enabled: false` stays disabled.
    - `Config.DoesNotClobberTakenName`: an instance named `"RTL-TCP Source"` of another module is left alone, and no second instance is added.
    - `Config.EnsureBundledIsIdempotent`.
  - `test_module_schemas.cpp`: `source.RTL-TCP` lints clean, and every non-readOnly key has `detail`, `effect` and `whenToChange` (R6).
- [ ] **Step 2: Run** `ctest -R "RtlTcpSource|Config|Sources|ModuleSchemas"` → FAIL.
- [ ] **Step 3: Implement.** Port in place, keeping upstream's file layout: replace `menuHandler` with `makeDescriptors` + `onSettingChanged`, mark ZeeSDR changes with `// ZeeSDR:` comments, and keep the upstream command methods in `rtl_tcp_client.*`, switched from `net::Socket` to `BoundedTcp`.
- [ ] **Step 4: Run** the whole CTest suite → PASS. Then regenerate the shell fixture exactly as 1c R5 did: `cmd /c "build\all-x64-debug\bin\zeesdr-cli.exe --config <new temp dir> --dump-schema > app\tests\ZeeSDR.Shell.Tests\Fixtures\schema-v2.json"`, then re-apply the 1c machine-neutral edits (the audio `device` options and the `[]` RTL-SDR `device` options, both labelled synthetic).
  - Update the owner and setting counts the regenerated fixture changes:
    - `SchemaParser.ParsesEveryOwnerOfTheRealDump`: 6 owners.
    - `EngineHost.OwnersIncludeCoreRadioAndSources`: adds `source.RTL-TCP` to the expected owners. Its `selected == "File"` assertion stays as it is and must still pass: RTL-TCP is never the default (R2).
  - Add the Shell fixture check `SchemaParser.FixtureHasFullHelpOnEveryRowSetting`: no non-readOnly, non-action setting in the fixture lacks `detail`, `effect` or `whenToChange`. This catches an RTL-TCP help gap here, not in Task 6 (R6).
  - Add the Shell tests:
    - `SectionMapper.CoreIqSettingsInSourceSection`: in Advanced, `core/iq.*` map to the source section.
    - `SectionMapper.RtlTcpRowsWhenSelected`: with `SelectedSource = "RTL-TCP"` in Simple, Source is `{host, port, gainMode}`.
  - The 1c Simple-with-File test must still give exactly 10.
  - Run `scripts/build-app.ps1 -Configuration Debug` and `scripts/test-app.ps1 -Configuration Debug` → PASS.
- [ ] **Step 5: Commit**, push `phase1d` (open a draft PR to `main` on the first push) and check CI: `feat(rtl_tcp): rtl_tcp source on descriptors with bounded connect, greeting check and loss reporting; bundled-module repair`

### Task 4: Renderer — VFO chip width, centre line off the axis

**Files:**
- Modify: `render/src/gpu/text_layer.h` (`kMaxChipDip` 160 → 240), `render/shaders/composite_ps.hlsl` (the step-2 edge lines and step-3 reference lines skip `gFreqAxis`; the frosted fill stays; R16), `render/tests/test_text.cpp`, `render/tests/test_overlays.cpp`, and the affected `render/tests/golden/*.png` (list each in the commit)

**Interfaces:** No ABI change. P13 records the light-theme axis as by design.

- [ ] **Step 1: Write the failing tests:**
  - `Text.VfoChipNotTruncated`: the chip for `formatChip("WFM", 100'000'000, 150'000)` and `formatChip("USB", 145'012'500, 2'800)` is placed at its full measured text width (no ellipsis) and stays ≤ `kMaxChipDip`.
  - `Overlays.VfoCentreLineSkipsFrequencyAxis` (R16): an offscreen 640×360 WARP render with the VFO centre at the x of an axis label, drawn twice: once with the VFO **selected** and once **unselected** (no reference line). The `layout.freqAxis` pixels in the centre column must be identical in the two frames. That isolates the line from the label text and the frosted fill, which stays. In the spectrum rows, the column must differ between the two frames, so the line is still drawn there.
- [ ] **Step 2: Run** `ctest -R "Text|Overlays"` → FAIL.
- [ ] **Step 3: Implement.** Regenerate only the goldens whose difference is the chip or the line (the existing golden-update procedure in `render/tests/golden`), and inspect each new PNG with the Read tool.
- [ ] **Step 4: Run** the whole CTest suite → PASS.
- [ ] **Step 5: Commit:** `fix(render): VFO chip fits its text; VFO centre line stays off the frequency axis`

### Task 5: The driver helper (`zeesdr-driver-helper.exe`)

**Files:**
- Create:
  - `tools/zeesdr-driver-helper/CMakeLists.txt`:
    - The executable: `WIN32`, `/MT` static CRT, links `setupapi cfgmgr32 newdev` with `/DELAYLOAD:cfgmgr32.dll /DELAYLOAD:newdev.dll` (and `delayimp.lib`) and `/DEPENDENTLOADFLAG:0x800`, output to `bin/` (R10).
    - The gtest target `zeesdr_driver_helper_tests` (`/MD`, as gtest), registered with CTest. It compiles `helper_logic.cpp` itself: no `/MT` static library is shared with the test (R28).
    - The CTest `DriverHelper.PeImportsSystemOnly`, which runs `check_pe_imports.cmake` (`dumpbin /headers /imports` from the dev shell). It checks `DependentLoadFlags` is 0x800 and that every static and delay-load import is a Windows system DLL (`KERNEL32`, `ADVAPI32`, `SETUPAPI`, `CFGMGR32`, `NEWDEV`, `SHELL32`, `USER32` or an `api-ms-win-*` set) (R10).
  - `tools/zeesdr-driver-helper/zeesdr-driver-helper.manifest`: `asInvoker`, PerMonitorV2, supportedOS Windows 10/11
  - `tools/zeesdr-driver-helper/src/{main.cpp,helper_logic.h,helper_logic.cpp,rtl_ids.h,install_winusb.h,install_winusb.cpp}`
  - `tools/zeesdr-driver-helper/tests/{test_helper_logic.cpp,id_cases.txt,check_pe_imports.cmake}`. `id_cases.txt` is the shared accept/reject table: one case per line, with the instance id, hardware ids, compatible ids, service and the expected result. Task 7's C# test reads the same file (R1).
- Modify: the top-level `CMakeLists.txt` (`add_subdirectory(tools/zeesdr-driver-helper)`), `app/NativeBinaries.targets` (copy `$(ZeeSdrNativeBin)zeesdr-driver-helper.exe` next to the exe), `app/tests/ZeeSDR.App.Tests/AppOutputTests.cs` (`ExeAndNativeBinariesPresent` also checks the helper)

**Interfaces:**
- Command line:
  - `zeesdr-driver-helper.exe --install-winusb "<instance id>"`
  - `zeesdr-driver-helper.exe --dry-run --install-winusb "<instance id>"` (validate and look up only; no elevation needed)
- **Exit codes, fixed for 1e and later:**

  | Code | Meaning |
  |---|---|
  | 0 | installed |
  | 1 | installed, restart needed |
  | 2 | bad arguments |
  | 3 | not an RTL-SDR interface 0 |
  | 4 | not elevated |
  | 5 | device not present |
  | 6 | inbox WinUSB driver node not found |
  | 7 | install failed (anything this run changed has been restored) |
  | 8 | another install is running (R15) |

  The order is:
  1. Parse (2), then the id syntax and VID:PID check (2/3).
  2. `--dry-run`: the presence check (exit 0 or 5).
  3. The elevation check (4).
  4. Acquire the named mutex `Global\ZeeSDR.DriverHelper` (8 if another process holds it).
  5. The presence and hardware-id re-check from SetupAPI (5/3).
  6. Install (0/1/6/7).
- `helper_logic.h` (pure, tested):
  - `struct HelperArgs { bool dryRun; std::wstring instanceId; }`
  - `std::optional<HelperArgs> parseArgs(const wchar_t* commandLine)`, which splits with `CommandLineToArgvW` (R28).
  - `bool isSafeInstanceId(std::wstring_view)`: the same rule as C# `DriverInstanceId.IsSafe`, which **requires `&MI_00`** in the device part.
  - `bool isRtlInterface0(const std::vector<std::wstring>& hardwareIds, const std::vector<std::wstring>& compatibleIds, std::wstring_view service)` (R1):
    - It is true only when some hardware id is `USB\VID_xxxx&PID_yyyy&MI_00` (case-insensitive) with the pair in `rtl_ids.h`, **and** no compatible id is `USB\COMPOSITE`, **and** the service isn't `usbccgp`.
    - The bare `USB\VID_xxxx&PID_yyyy` form, which the composite parent carries, is **never** accepted, so the elevated helper can't rebind the whole stick.
    - The helper reads `SPDRP_HARDWAREID`, `SPDRP_COMPATIBLEIDS` and `SPDRP_SERVICE` itself after elevation, and never trusts the caller for them.
- `rtl_ids.h`: `constexpr struct { uint16_t vid, pid; } kRtlIds[]`, copied verbatim (VID/PID pairs only) from `known_devices[]` in the rtlsdr-blog `librtlsdr.c` that vcpkg builds. A comment names that file and version.
- `install_winusb.cpp`, `int installWinUsb(const std::wstring& instanceId)`:
  1. `SetupDiCreateDeviceInfoList` + `SetupDiOpenDeviceInfoW`.
  2. Install params: `Flags |= DI_ENUMSINGLEINF`, `FlagsEx |= DI_FLAGSEX_ALLOWEXCLUDEDDRVS`, `DriverPath = <GetSystemWindowsDirectoryW>\INF\winusb.inf`.
  3. `SetupDiBuildDriverInfoList(SPDIT_CLASSDRIVER)` with the device's current class.
  4. Choose the node by `SetupDiGetDriverInfoDetailW`. Its `InfFileName` must equal (case-insensitive) `<GetSystemWindowsDirectoryW>\INF\winusb.inf`, and its `HardwareID` multi-sz must contain `USB\MS_COMP_WINUSB`. **Never** compare `Description` or `ProviderName`: both are localized (R3).
  5. Only if step 4 finds nothing:
     1. Build a class-specific list for `GUID_DEVCLASS_USBDEVICE` (`SetupDiBuildDriverInfoList` on a temporary info set created with that class GUID) and look for the node there by the same rule.
     2. Only once it has been found, remember the device's original `SPDRP_CLASSGUID` and write `GUID_DEVCLASS_USBDEVICE` (R4).
     3. Still nothing → exit 6, with nothing written.
  6. `SetupDiSetSelectedDriverW` → `DiInstallDevice(nullptr, set, &dev, &drv, 0, &reboot)` (from `newdev.dll`, delay-loaded).
  7. On any failure after step 5 wrote the class, the original `SPDRP_CLASSGUID` is restored before exit 6/7, so "nothing changed" stays true for the device's class (R4).

  On success it returns 0, or 1 when `reboot`.
- `main.cpp` (`wWinMain`, no window):
  1. `SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32)` first. Static imports are already restricted by `/DEPENDENTLOADFLAG:0x800`, and `cfgmgr32.dll`/`newdev.dll` are delay-loaded, so they load after this call (R10).
  2. Elevation through `GetTokenInformation(TokenElevation)`.
  3. Never reads files and never writes anything but the driver change.

- [ ] **Step 1: Write the failing tests** (`test_helper_logic.cpp`):
  - `HelperArgs.ParsesInstallAndDryRun`, `HelperArgs.RejectsUnknownMissingOrExtra`, `HelperArgs.QuotedIdWithAmpersands`.
  - `HelperIds.AcceptsKnownRtlInterface0`: `USB\VID_0BDA&PID_2838&MI_00` with service `WinUSB`, empty or `RTL2832UBDA`, and in lower case.
  - `HelperIds.RejectsCompositeParent` (R1, the blocker's test). Each of these is refused by `isRtlInterface0`:
    - hardware ids `{USB\VID_0BDA&PID_2838&REV_0100, USB\VID_0BDA&PID_2838}`, compatible `{USB\COMPOSITE, USB\Class_00}`, service `usbccgp`
    - the same with the service empty
    - the same with the compatible ids empty but service `usbccgp`
    - the bare `USB\VID_0BDA&PID_2838` alone

    And `isSafeInstanceId(L"USB\\VID_0BDA&PID_2838\\00000001")` (the parent's instance id) is false.
  - `HelperIds.RejectsInterface1`, `HelperIds.RejectsUnknownVidPid`: `USB\VID_046D&PID_C52B&MI_00`.
  - `HelperIds.SharedCaseTable`: every line of `id_cases.txt` gives its expected result. Task 7's C# test reads the same file.
  - `HelperIds.TableHasNoDuplicatesAndIncludesCommonSticks`: the table holds 0BDA:2838 and 0BDA:2832, has at least 30 entries and no duplicates.
  - `HelperIds.InstanceIdSyntax`: accepts `USB\VID_0BDA&PID_2838&MI_00\6&1A2B3C4D&0&0000`; rejects `"x"`, quotes, spaces, `..`, a 400-character id, and an id without `&MI_00`.
  - `DriverHelper.PeImportsSystemOnly` (see Files).
- [ ] **Step 2: Run** `ctest -R "Helper"` → FAIL.
- [ ] **Step 3: Implement.** `install_winusb.cpp` is exercised only by [HW] item 2: no automated test installs a driver, and no test runs the helper without `--dry-run` (code-review check).
- [ ] **Step 4: Run** `ctest -R Helper` → PASS. Run `zeesdr-driver-helper.exe --dry-run --install-winusb "USB\VID_0BDA&PID_2838&MI_00\FAKE"` → exit 5 (from PowerShell: `Start-Process -Wait -PassThru`). Rebuild the app, then `AppOutput.ExeAndNativeBinariesPresent` → PASS.
- [ ] **Step 5: Commit:** `feat(tools): zeesdr-driver-helper installs the inbox WinUSB driver on one RTL-SDR interface (explicit elevation only)`

### Task 6: Help pack, resolver, value meanings, help gaps

**Files:**
- Create: `app/src/ZeeSDR.Shell/Help/{HelpPack.cs,HelpKeys.cs,help.en-US.json,HelpResolver.cs,ValueMeaning.cs,TooltipText.cs}`, `app/src/ZeeSDR.Shell/Onboarding/TipIds.cs` (the whole `Onboarding` block of the shared contracts: `TipIds`, `TipTargets`, `TipRequest` and `CoachRules`; Tasks 10 and 11 consume it, R7), `app/tests/ZeeSDR.Shell.Tests/HelpPackTests.cs`
- Modify: `app/src/ZeeSDR.Shell/ZeeSDR.Shell.csproj` (`<EmbeddedResource Include="Help\help.en-US.json" LogicalName="ZeeSDR.Help.en-US.json" />`), `app/src/ZeeSDR.Shell/Settings/AppDisplaySchema.cs` (full help for every advanced key), `app/src/ZeeSDR.Shell/Settings/ShellJsonContext.cs` (pack types)

**Interfaces:**
- Consumes: 1c `SettingDescriptor`, `SettingHelp`, `ValueText`, `FrequencyText`.
- Produces: the `Help` namespace of the shared contracts.
  - `help.en-US.json` schema (`"schema": "zeesdr-help/1"`), with top-level objects `toolbar`, `tips`, `text`, `lines`, `valueHints` and `settings`.
  - `HelpKeys` holds `const string` keys for every `text`/`lines` entry used by 1d. At least these, and later tasks use exactly these names:
    - `CoachOverload` (`coach.overload`), `CoachOverloadAuto`, `CoachSquelch`, `CoachNothingTitle`, `CoachChecklistSteps` (lines)
    - `DriverExplain` (with `{device}`; **must contain "Windows will ask"**), `DriverZadigSteps` (lines; **must contain "Zadig"**), `DriverProbeSlow`, `DriverStartFailedNeedsDriver`, `DriverInstalled`, `DriverRebootNeeded` (R21)
    - The texts that may say "Nothing changed" (R4): `DriverDeclined` ("You chose not to allow it. Nothing changed."), `DriverDeviceGone`, `DriverHelperMissing`, `DriverNotElevated`, `DriverRefused`, `DriverNotAnRtlSdr`
    - The texts that must **not** say it: `DriverFailed` and `DriverNoInboxDriver` ("Windows couldn't finish; your device may need the steps below."), `DriverTimedOut`, `DriverAlreadyRunning` ("Another driver install is still running.", R15)
    - `PresetCustom` ("Custom"), `PresetJustExplore` ("Just explore"), `PresetPlaceholder` ("What are you listening to?")
    - `TipFallbackPrefix` ("In the settings panel: "), `TipsReset` ("Tips will show again.")
    - `WizardWelcomeTitle`, `WizardWelcomeText`, `WizardRadioReady`, `WizardRadioNeedsDriver`, `WizardRadioNotFound`, `WizardRadioNetwork`, `WizardListenTitle`, `WizardReadyTitle`, `WizardSkipConfirm`

    `ToolbarHelpIds` holds `Start`, `Source`, `Frequency`, `Preset`, `Tier` and `Search`. There is no `Mode`: the mode picker's tooltip and F1 use the `Radio/mode` descriptor, because setting help comes from descriptors (P2, R20).
- `HelpResolver.Resolve`: each non-empty field of `pack.Override(d.Id)` replaces the descriptor's field.
- `ValueMeaning.Describe`:
  - enum → the chosen option's `help`, or null if empty
  - number or frequency → the first `ValueHint` with `value < Below`
  - bool, string, file, action, color and readOnly → null
- `TooltipText.Build`: `Label` + "\n" + `Short`, plus "\nNow: " + `ValueText.Format(d, v)`, plus " — " + meaning when the meaning is non-null. A non-null value with no meaning gives "Now: <value>" only, and a null or undefined value leaves out the "Now" line.
- Spec-fixed copy that must be in the pack verbatim:
  - `coach.overload` = "Signal is clipping — try lowering Gain"
  - `coach.squelch` = "Squelch is muting everything — lower it"
  - tip `tune` text = "Click a bright line to tune to it."
- Initial `valueHints`:
  - `Radio/bandwidth`:
    - < 4 000 "very narrow: Morse code (CW)"
    - < 6 000 "narrow: speech on shortwave (SSB)"
    - < 16 000 "narrow: walkie-talkies, aircraft and ham FM"
    - < 60 000 "medium"
    - else "wide: FM music radio"
  - `Radio/squelchLevel`: < −90 "almost open: nearly everything plays"; < −50 "mutes only the background hiss"; else "mutes all but strong signals"
  - `source.*/gain`: < 15 "low: strong local stations"; < 38 "typical"; else "high: weak signals, watch for clipping"
  - `Radio/volume`: < 0.01 "silent"; else nothing

  Other `text` copy is the implementer's, in plain language, under the keys the later tasks name.

- [ ] **Step 1: Write the failing tests** (`HelpPackTests.cs`):
  - `HelpPack.EmbeddedParses`.
  - `HelpPack.EmbeddedHasEveryKey`: reflection over `HelpKeys`, `ToolbarHelpIds` and `TipIds` consts finds each in the pack, non-empty.
  - `HelpPack.SpecCopyVerbatim` (the three strings above).
  - `HelpPack.DriverCopyPinned` (R21, R4):
    - `DriverExplain` contains "Windows will ask", and `DriverZadigSteps` contains "Zadig".
    - `DriverFailed`, `DriverNoInboxDriver`, `DriverTimedOut` and `DriverAlreadyRunning` do **not** contain "Nothing changed".
  - `HelpPack.RejectsWrongSchema`: `"schema":"x"` → `HelpPackException`.
  - `HelpPack.SourceWildcardHints`: `ValueHints(source.RTL-TCP/gain)` equals `ValueHints(source.RTL-SDR/gain)`, and is non-empty.
  - `HelpResolver.OverrideFieldWins`: a pack with a `settings["Radio/volume"].short` override.
  - `ValueMeaning.EnumUsesOptionHelp`: `core/fft.window` `nuttall` → its option help.
  - `ValueMeaning.BandwidthRanges`: 12 500 → contains "walkie-talkies", 150 000 → contains "FM music".
  - `TooltipText.HasLabelShortAndNow`: `Radio/bandwidth`, 12 500 → three lines, the third starting `Now: 12.5 kHz — narrow`.
  - `TooltipText.NullValueHasNoNowLine`.
  - `HelpCoverage.EveryRowSettingHasFullHelp`: every non-readOnly, non-action descriptor in the fixture plus `AppDisplaySchema.Build(...)` has non-empty `Detail`, `Effect` and `WhenToChange` after `HelpResolver`. This is the help-gap test. Today it fails on the `app.display` advanced keys.
- [ ] **Step 2: Run** `scripts/test-app.ps1 -Filter "FullyQualifiedName~Help"` → FAIL.
- [ ] **Step 3: Implement.** The pack is parsed with the source-generated context, `MaxDepth` 16. Write the missing `app.display` help in `AppDisplaySchema.cs`. Descriptor help stays the source of setting help (P2).
- [ ] **Step 4: Run** the Shell tests → PASS (including 1c `AppDisplaySchema.LintsClean`).
- [ ] **Step 5: Commit:** `feat(shell): help pack, help resolver, value meanings and tooltip text; full help for display settings`

### Task 7: Driver detection, install launcher, driver view-model

**Files:**
- Create:
  - `app/src/ZeeSDR.Shell/Devices/{UsbDeviceRecord.cs,RtlUsbIds.cs,DriverClassifier.cs,DriverInstanceId.cs,IUsbProbe.cs,IDriverInstaller.cs}`
  - `app/src/ZeeSDR.Shell/ViewModels/DriverSetupViewModel.cs`
  - `app/src/ZeeSDR.Native/Devices/{UsbProbe.cs,ElevatedDriverInstaller.cs}`, `app/src/ZeeSDR.Native/Interop/{SetupApi.cs,Shell32.cs}`
  - tests `app/tests/ZeeSDR.Shell.Tests/{DriverClassifierTests.cs,DriverSetupViewModelTests.cs,Fakes/FakeUsbProbe.cs,Fakes/FakeDriverInstaller.cs}` and `app/tests/ZeeSDR.Native.Tests/{UsbProbeTests.cs,ElevatedDriverInstallerTests.cs,DriverHelperTests.cs}`
- Modify:
  - `app/src/ZeeSDR.Shell/ViewModels/MainViewModel.cs` (the RTL-SDR start-failure driver offer) and `app/tests/ZeeSDR.Shell.Tests/MainViewModelTests.cs`
  - `app/src/ZeeSDR.Native/ZeeSDR.Native.csproj` (`InternalsVisibleTo ZeeSDR.App`, for `LaunchCount`, R18)
  - `app/tests/ZeeSDR.Native.Tests/InteropLayoutTests.cs` (R27)
  - `app/tests/ZeeSDR.Shell.Tests/ZeeSDR.Shell.Tests.csproj` (links `tools/zeesdr-driver-helper/tests/id_cases.txt` as content)

**Interfaces:**
- Consumes: Task 5 exit codes and `rtl_ids.h`; Task 6 `HelpPack` (`driver.*` keys).
- Produces:
  - The `Devices` namespace of the shared contracts.
  - `RtlUsbIds.IsRtl(ushort vid, ushort pid)` and `RtlUsbIds.All`.
  - `DriverClassifier.Classify(IEnumerable<UsbDeviceRecord>) -> IReadOnlyList<RtlDongle>` per P9: **interface-0 instances only** (`&MI_00` hardware id, not `usbccgp`, no `USB\COMPOSITE` compatible id). The bare composite parent is never returned (R1). `Name` is the friendly name, else "RTL-SDR (VID:PID)".
  - `DriverInstanceId.IsSafe(string id)`: `^USB\\VID_[0-9A-F]{4}&PID_[0-9A-F]{4}&MI_00\\[A-Za-z0-9&_.#{}-]{1,160}$`, case-insensitive, no `..`. `&MI_00` is **required**, so a parent instance id is refused before any launch (R1).
  - `UsbProbe : IUsbProbe` (Native, SetupAPI per P9 including `SPDRP_COMPATIBLEIDS`, on `Task.Run`, honours `ct`). Its multi-sz parsing is a pure `internal static IReadOnlyList<string> SetupApi.ParseMultiSz(ReadOnlySpan<char>)` (R25).
  - `ElevatedDriverInstaller(string helperPath, ElevatedLaunch launch, TimeSpan timeout)`:
    - `IsAvailable = File.Exists(helperPath)`.
    - `internal int LaunchCount`: how many times `launch` was called (tests and the App self-test; IVT, R18).
    - `bool IsHelperRunning`: true while the process handle of the last launch is still alive (R15).
    - `InstallAsync` refuses an unsafe id without launching (`Refused`), and returns `HelperMissing` without launching when the file is missing.
    - It launches through `launch`, on `Task.Run`, and waits up to `timeout` (120 s). After `TimedOut` it keeps the process handle and watches it, so `IsHelperRunning` stays true until the elevated helper really exits.
  - `public delegate (int Win32Error, int? ExitCode, SafeHandle? Process) ElevatedLaunch(string exe, string args, nint ownerHwnd, TimeSpan timeout)`. The real one (`Shell32.RunElevated`) is `ShellExecuteExW` with `lpVerb "runas"`, `SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI`, then a wait on `hProcess` and `GetExitCodeProcess`. On a timeout it returns the still-open handle.
  - The mapping:
    - error 1223 → `Declined`
    - no exit within the timeout → `TimedOut`
    - exit codes: 0 `Installed`, 1 `InstalledRebootRequired`, 2 `Refused`, 3 `NotAnRtlSdr`, 4 `NotElevated`, 5 `DeviceGone`, 6 `NoInboxDriver`, 7/other `Failed`, 8 `Failed` with `Detail` = `HelpKeys.DriverAlreadyRunning` text (R15)
  - `enum DriverState { Checking, Ready, NeedsDriver, NotFound, Installing, Installed, Declined, Failed, HelperMissing }`
  - Outcome → state + text (R40):

    | Outcome | State | Help key | Guidance shown |
    |---|---|---|---|
    | Installed | Installed | `DriverInstalled` | no |
    | InstalledRebootRequired | Installed | `DriverRebootNeeded` | no |
    | Declined | Declined | `DriverDeclined` | yes |
    | HelperMissing | HelperMissing | `DriverHelperMissing` | yes |
    | DeviceGone | Failed | `DriverDeviceGone` | yes |
    | NotAnRtlSdr | Failed | `DriverNotAnRtlSdr` | yes |
    | NotElevated | Failed | `DriverNotElevated` | yes |
    | Refused | Failed | `DriverRefused` | yes |
    | NoInboxDriver | Failed | `DriverNoInboxDriver` | yes |
    | TimedOut | Installing while `IsHelperRunning`, then Failed | `DriverTimedOut` | yes |
    | Failed (incl. exit 8) | Failed | `DriverFailed` / `DriverAlreadyRunning` | yes |
  - `DriverSetupViewModel(IUsbProbe probe, IDriverInstaller installer, HelpPack help, IUiDispatcher ui, TimeProvider time)`:
    - `DriverState State`, `IReadOnlyList<RtlDongle> Dongles`, `RtlDongle? Target` (the first `NeedsDriver` dongle)
    - `string Explanation` (the help pack's `driver.explain` with `{device}`), `IReadOnlyList<string> GuidanceSteps` (`driver.zadigSteps`), `string? ResultText`, `bool ShowGuidance`
    - `Task RefreshAsync()`: probe bounded at 5 s; a timeout gives `NotFound` with `driver.probeSlow`
    - `IAsyncRelayCommand InstallCommand`: enabled only with a `Target` in `NeedsDriver`/`Declined`/`Failed`, while not `Installing`, `installer.IsAvailable` and not `IsHelperRunning` (R15)
    - `IRelayCommand ShowGuidanceCommand`
    - `Func<Task>? RefreshEngineDevices`: after `Installed`, it invokes `source.RTL-SDR/refresh`; the composition sets it
    - `nint OwnerWindow { get; set; }`
  - After `Installed` it re-probes. Every other outcome follows the table above. It never relaunches by itself.
  - `MainViewModel`:
    - `public Func<CancellationToken, Task<bool>>? RtlNeedsDriverAsync { get; set; }` and `public Func<Task>? ShowDriverSetup { get; set; }`.
    - When a start of `RTL-SDR` fails and `RtlNeedsDriverAsync` returns true within 3 s, the `start-failed` notification gets the message `driver.startFailedNeedsDriver` and the actions "Install driver…" (→ `ShowDriverSetup`) and "Try again". Otherwise it stays as in 1c.

- [ ] **Step 1: Write the failing tests:**
  - Shell `DriverClassifierTests`:
    - `DriverClassifier.WinUsbIsReady`.
    - `DriverClassifier.NoServiceIsNoDriver`, and the same for problem code 28.
    - `DriverClassifier.BdaDriverIsOtherDriver`: service `RTL2832UBDA`.
    - `DriverClassifier.CompositeParentAndInterface1Ignored` (R1): the parent (`USB\VID_0BDA&PID_2838`, compatible `USB\COMPOSITE`, service `usbccgp`) and `MI_01` are dropped; `MI_00` is kept. A parent with an empty service and the bare id is still dropped.
    - `DriverClassifier.SharedCaseTable`: every line of the helper's `id_cases.txt` gives the same accept/reject in C# as in `HelperIds.SharedCaseTable`.
    - `DriverClassifier.UnknownVidPidIgnored`.
    - `DriverInstanceId.IsSafeTable`: the same cases as the helper's `HelperIds.InstanceIdSyntax`, including the parent's instance id refused.
  - Shell `DriverSetupViewModelTests` (fake probe and installer, `FakeTimeProvider`):
    - `DriverSetup.ReadyWhenWinUsb`.
    - `DriverSetup.NeedsDriverExplainsDevice`: the explanation contains the dongle name and "Windows will ask".
    - `DriverSetup.InstallSuccessReprobesAndRefreshesEngine`.
    - `DriverSetup.DeclinedOffersGuidanceAndNoRetry`: one launch only, even after 10 minutes of fake time.
    - `DriverSetup.InstallIsNotReentrant`: a second `Execute` while installing → still one launch, and `CanExecute` is false.
    - `DriverSetup.DeviceGoneSaysPlugBackIn`.
    - `DriverSetup.HelperMissingShowsGuidanceWithoutLaunch`.
    - `DriverSetup.ProbeTimeoutIsNotFound`.
    - `DriverSetup.TimedOutKeepsButtonDisabledWhileHelperRuns` (R15): a fake installer returns `TimedOut` with `IsHelperRunning` true → `CanExecute` stays false until it turns false, and then the guidance shows.
    - `DriverSetup.EveryOutcomeMapsPerTable` (R40): a data-driven test over the outcome table.
  - Shell `MainViewModelTests`:
    - `MainViewModel.RtlStartFailureOffersDriverInstallWhenNeeded`.
    - `MainViewModel.NoDriverOfferWhenDriverIsFine`.
    - `MainViewModel.DriverCheckTimeoutShowsPlainFailure`: a check that never completes → the plain 1c notification after 3 s of fake time.
    - `MainViewModel.FileStartFailureNeverChecksDriver`.
  - Native:
    - `UsbProbe.EnumeratesWithoutThrowing`: completes within `Bounded.Io`, every record has a non-empty instance id, and the count is logged. On a VM with no USB devices it proves only that nothing throws.
    - `SetupApi.ParsesMultiSz` (R25): `"a\0b\0\0"` → `[a, b]`, `"\0"` → `[]`, an unterminated buffer → what was read.
    - `ElevatedDriverInstaller.MapsEveryExitCode`: a fake `ElevatedLaunch` gives 0, 1, 2, 3, 4, 5, 6, 7, 8 and 42, plus error 1223 and a timeout, each mapped.
    - `ElevatedDriverInstaller.RefusesUnsafeIdWithoutLaunching`: the launch count stays 0.
    - `ElevatedDriverInstaller.MissingHelperIsReported`.
    - `RtlUsbIds.MatchHelperHeader`: parse `tools/zeesdr-driver-helper/src/rtl_ids.h` under `TestPaths.RepoRoot` with a regex for `0x[0-9a-fA-F]{4}` pairs; the set equals `RtlUsbIds.All`.
    - `DriverHelper.DryRunUnknownDeviceExits5`: runs the real helper from the app output with `--dry-run` (unelevated, no UAC) → exit 5 within 30 s.
- [ ] **Step 2: Run** `scripts/test-app.ps1 -Filter "FullyQualifiedName~Driver|FullyQualifiedName~UsbProbe|FullyQualifiedName~RtlUsbIds|FullyQualifiedName~MainViewModel"` → FAIL.
- [ ] **Step 3: Implement.**
  - `SetupApi.cs` holds `LibraryImport`s for `SetupDiGetClassDevsW`, `SetupDiEnumDeviceInfo`, `SetupDiGetDeviceInstanceIdW`, `SetupDiGetDeviceRegistryPropertyW` (hardware ids, compatible ids, service, names) and `SetupDiDestroyDeviceInfoList` (setupapi), plus `CM_Get_DevNode_Status` (cfgmgr32). Multi-sz is parsed to a list.
  - `Shell32.cs` holds `ShellExecuteExW` with a blittable `SHELLEXECUTEINFOW` (size pinned by a test).
  - `InteropLayoutTests` gains `ShellExecuteInfoSize`: 112 bytes on x64.
- [ ] **Step 4: Run** the filter, then all three suites → PASS.
- [ ] **Step 5: Commit**, push and check CI: `feat(shell,native): RTL-SDR driver detection, explicit elevated install with guidance fallback, driver offer on start failure`

### Task 8: Preset catalog and the shipped presets

**Files:**
- Create:
  - `app/src/ZeeSDR.Shell/Presets/{Preset.cs,Regional.cs,PresetCatalog.cs}`
  - `presets/{fm-broadcast,airband,marine-vhf,ham-2m-70cm,hf-ham-ssb,shortwave-broadcast,pmr446-frs,weather-satellites,pagers,adsb}.json`
  - `app/tests/ZeeSDR.Shell.Tests/{PresetCatalogTests.cs,Fixtures/presets-hostile/*}`
- Modify:
  - `app/src/ZeeSDR.App/ZeeSDR.App.csproj` (`<Content Include="..\..\..\presets\*.json" Link="presets\%(Filename)%(Extension)" CopyToOutputDirectory="PreserveNewest" />`)
  - `app/src/ZeeSDR.Shell/Storage/AppPaths.cs` (`PresetsDir => Root\presets`)
  - `app/tests/ZeeSDR.App.Tests/AppOutputTests.cs` (`presets\fm-broadcast.json` present)

**Interfaces:**
- Produces: the `Presets` records of the shared contracts.
- `PresetCatalog.Load(string shippedDir, string userDir, Action<string> log) -> PresetCatalog`:
  - `All` is sorted by (`Shipped` first, `Order`, `Label`), with unique ids, and the shipped preset wins.
  - `Get(string id)`.
  - `static Preset? Parse(string json, bool shipped, out string? problem)`.
- **Schema `zeesdr-preset/1`** (strict). The allowed top-level keys are exactly:

  `schema`, `id`, `order`, `label`, `description`, `rangesHz`, `tuneHz`, `mode`, `bandwidthHz`, `stepHz`, `deemphasis`, `note`, `infoOnly`

  Any other key, a wrong type, a non-finite number, an id not matching `^[a-z0-9-]{1,64}$`, or a label over 48 characters refuses the file (`problem` says which). Further rules:
  - `mode` must be one of `WFM NFM AM DSB USB LSB CW RAW`.
  - `deemphasis` must be one of `none 22us 50us 75us`.
  - Ranges must satisfy 0 ≤ low < high ≤ 1e12.
  - Bounds (R30), so the engine never rejects a value mid-apply:
    - `bandwidthHz` 50–250 000 (the `Radio/bandwidth` range)
    - `stepHz` 1–1e9
    - `tuneHz.For(r)` must lie inside one of `rangesHz.For(r)`, for the default and for every region key named in either field
  - `infoOnly: true` forbids `tuneHz`, `mode`, `bandwidthHz`, `stepHz` and `deemphasis`.
  - A regional value is a plain value, or `{"default": v, "regions": {"US": v, …}}` with two-letter upper-case region keys (at most 64).
- Loading follows the untrusted-file rules of the Global Constraints. A refused file is logged and skipped, never thrown.
- Shipped values (`tuneHz`, `mode`, `bandwidthHz`, `stepHz`, `deemphasis`; regional entries in brackets):

  | id | label | rangesHz | tune | mode | bw | step | de-emph. |
  |---|---|---|---|---|---|---|---|
  | fm-broadcast | FM broadcast | 87.5–108 M [JP 76–95 M] | 100.0 M [JP 80.0 M] | WFM | 150 000 | 100 000 | 50us [US CA MX KR TW PH BR: 75us] |
  | airband | Airband (AM) | 118–137 M | 125.0 M | AM | 8 000 | 1 000 | — |
  | marine-vhf | Marine VHF | 156.0–162.025 M | 156.8 M | NFM | 16 000 | 25 000 | — |
  | ham-2m-70cm | Ham 2 m / 70 cm | 144–148 M, 420–450 M | 145.5 M [US CA: 146.52 M] | NFM | 12 500 | 12 500 [US CA: 5 000] | — |
  | hf-ham-ssb | HF ham SSB | 3.5–3.8 M, 7.0–7.3 M, 14.0–14.35 M | 14.2 M | USB | 2 800 | 100 | — |
  | shortwave-broadcast | Shortwave broadcast | 5.9–26.1 M | 9.6 M | AM | 8 000 | 5 000 | — |
  | pmr446-frs | PMR446 / FRS walkie-talkies | 446.0–446.2 M [US CA: 462.55–467.725 M] | 446.00625 M [US CA: 462.5625 M] | NFM | 12 500 | 6 250 [US CA: 12 500] | — |
  | weather-satellites | Weather satellites (137 MHz) | 137–138 M | 137.9 M | WFM | 150 000 | 1 000 | none |
  | pagers | Pagers | 138–175 M, 929–932 M | 153.35 M | NFM | 12 500 | 12 500 | — |
  | adsb | ADS-B aircraft positions | 1089–1091 M | (info only) | | | | |

  Notes:
  - `hf-ham-ssb` and `shortwave-broadcast`: "Below 24 MHz an RTL-SDR needs direct sampling (Advanced → Source → Direct sampling) or an RTL-SDR v4, and a long wire antenna."
  - `weather-satellites`: "NOAA's picture satellites stopped transmitting in 2025. Meteor-M satellites still pass a few times a day; turning their signals into pictures comes in a later ZeeSDR version."
  - `pagers`: "Pager channels differ by country: look for a channel with short bursts of chirping. Decoding the messages comes in a later version."
  - `adsb` (description): "Aircraft send their positions on 1090 MHz. ZeeSDR doesn't decode them: use a dedicated decoder such as dump1090 or readsb with your RTL-SDR (close ZeeSDR first; only one program can use the dongle at a time)."
  - Each preset's `description` is one plain sentence on what you hear.

- [ ] **Step 1: Write the failing tests** (`PresetCatalogTests.cs`):
  - `PresetCatalog.LoadsAllShipped`: the repo `presets/` gives 10 presets in order, and `fm-broadcast` is first.
  - `PresetCatalog.ShippedValuesAsPlanned`: FM `Deemphasis.For("US") == "75us"`, `For("DE") == "50us"`; PMR `TuneHz.For("US") == 462_562_500`; ADS-B `InfoOnly`.
  - `PresetCatalog.RefusesUnknownFields`: a preset with `"source.File/path"`, `"modules"` or `"gain"` is refused, and `problem` names the key.
  - `PresetCatalog.RefusesBadValues`: each of these is refused:
    - mode `FM`, NaN, a negative range
    - an infoOnly preset with `mode`
    - the id `../x`
    - `bandwidthHz` 300 000, `stepHz` 0
    - a `tuneHz` outside its ranges, and a regional `tuneHz` (`US`) outside the `US` ranges (R30)
  - `PresetCatalog.HostileFolderYieldsWarningsOnly` (`Fixtures/presets-hostile`): a 100 KiB file, nesting 1 000 deep, invalid UTF-8, an empty file, and 70 files. Each is skipped with a log line; at most 64 files are read; nothing is thrown.
  - `PresetCatalog.UserPresetLoadsAndShippedIdWins`.
  - `PresetCatalog.SkipsReparsePoints`: `Inconclusive` without the symlink privilege, like 1c `SkipsFileLinkEntries`.
- [ ] **Step 2: Run** `-Filter "FullyQualifiedName~PresetCatalog"` → FAIL.
- [ ] **Step 3: Implement.** Reading runs in `Task.Run`, with the 1c `ContainedFile`/`AtomicFile.ReadAllTextBounded` helpers where they fit.
- [ ] **Step 4: Run** → PASS. Build the app; `AppOutput.ExeAndNativeBinariesPresent` → PASS.
- [ ] **Step 5: Commit:** `feat(presets): strict preset schema, catalog and the ten shipped presets`

### Task 9: Preset applier and picker view-model

**Files:**
- Create: `app/src/ZeeSDR.Shell/Presets/{PresetApplier.cs,RegionBandPlan.cs}`, `app/src/ZeeSDR.Shell/ViewModels/PresetPickerViewModel.cs`, `app/tests/ZeeSDR.Shell.Tests/{PresetApplierTests.cs,PresetPickerViewModelTests.cs}`
- Modify:
  - `app/src/ZeeSDR.Shell/Storage/AppSettings.cs` (`LastPreset`, sanitised per P15)
  - `app/tests/ZeeSDR.Shell.Tests/Fakes/FakeEngine.cs`:
    - `TuneVfoAsync` takes an **absolute** Hz: offset = hz − centre, snapped, and `Rejected` outside the band when the centre is locked.
    - A `Radio/mode` change now also emits `VisibilityChanged` for the radio's mode-dependent keys (`bandwidth`, `deemphasis`, …, from the fixture's `visibleWhen`). It arrives **asynchronously**, posted after `SetValueAsync` returns, like the engine's events (R17).
  - the existing Shell tests that relied on the offset meaning (adjust their expected values only)
  - `app/tests/ZeeSDR.Shell.Tests/AppSettingsStoreTests.cs`

**Interfaces:**
- Consumes: Task 8 `Preset`; 1c `MainViewModel` (`TuneAsync`, `TunedHz`, `SelectedVfo`, `RunState`, `IsSourceSwitching`, `CenterLocked`), `SettingsCatalog`, `ISettingBackend` (`AppDisplayBackend`), `BandPlanCatalog`.
- `PresetApplier(IEngineClient engine, MainViewModel main, SettingsCatalog catalog, ISettingBackend display, BandPlanCatalog bands, string region, TimeProvider time)`. `display` is the **unwrapped** `AppDisplayBackend`, not the `Observed(...)` one (R27).
  - `Task<PresetResult> ApplyAsync(Preset p)`, in P6's order.
  - After setting the mode it waits, bounded at 2 s on `time`, until `catalog.ValueOf(radio/mode)` equals the new mode. Only then does it read the visibility of `bandwidth` and `deemphasis` (R17). The engine emits the visibility flips together with the value change, so this ordering is sufficient.
  - `int AppliedCount`.
  - The radio owner is `main.SelectedVfo?.Name`, else the first of `main.Sync.RadioInstances`. With none: `Failed` "There is no radio to set up."
  - While `IsSourceSwitching` it waits for the switch, bounded at 10 s.
  - Each `SetValueAsync` is awaited. A failure stops the apply with `Failed` and the engine's message, and nothing after it is sent.
  - A tune `Rejected` while `CenterLocked` gives `AppliedNotTuned`: "Set up for <label>. This recording can't be tuned to <MHz>; the other settings were applied." A tune that fails otherwise also gives `AppliedNotTuned`, with the engine's message.
  - `InfoOnly` sends nothing and returns `InfoOnly` with the description.
- `RegionBandPlan.Pick(string region, IReadOnlyList<string> names) -> string?`. The region-to-plan map uses the **real `name` fields** of `engine/sdrpp/root/res/bandplans/*.json` (R8):
  - US → `USA`, CA → `Canada`, GB → `UK`, DE → `Germany`, FR → `France`, IT → `Italy`, NL → `Netherlands`
  - BE → `Belgium`, AT → `Austria`, AU → `Australia`, CN → `China (Mainland)`, ID → `Indonesia`, IE → `Ireland`
  - KR → `Republic of Korea`, RU → `Russia`, SK → `Slovakia`, TR → `Turkey`

  BR is **not** mapped: `Brazilian Ham Bands` covers ham bands only, which is no beginner overlay. Each name is copied from the file's `name` at implementation time and checked by `RegionBandPlan.EveryMappedNameExists`. It returns null when that plan isn't in `names`.
- `PresetPickerViewModel(PresetCatalog catalog, PresetApplier applier, MainViewModel main, SettingsCatalog settings, AppSettingsStore store, HelpPack help)`:
  - `IReadOnlyList<PresetItem> Items`: the presets, then `Custom` (`HelpKeys.PresetCustom` label "Custom").
  - `PresetItem Current`: `LastPreset` while the radio's mode equals that preset's mode and `TunedHz` is inside its ranges (an infoOnly preset is never current); else Custom. It is recomputed on `TunedHz`, `Radio/mode` and `LastPreset` changes.
  - `IAsyncRelayCommand<PresetItem> ChooseCommand`, for user picks only: Custom → nothing; otherwise `ApplyAsync`. `LastPreset` is saved when the outcome is `Applied` **or** `AppliedNotTuned` (R9), so Airband on the File source stays current. It is not saved for `InfoOnly` or `Failed`.
  - `event Action<PresetResult>? Applied`.
  - `bool IsApplying`.

- [ ] **Step 1: Write the failing tests:**
  - `PresetApplier.AppliesInOrder`: FakeEngine `Calls` show `Radio/mode "AM"`, `bandwidth 8000`, `snapInterval 1000`, then a tune to 125 000 000.
  - `PresetApplier.KeepsFrequencyInsideRange`: tuned at 101.1 MHz, FM → no tune call.
  - `PresetApplier.DeemphasisOnlyWhenVisible`: AM → no `deemphasis` call; FM in region US → `"75us"`.
  - `PresetApplier.FixedCentreSourceAppliesModeAndSaysSo`: File selected, Airband → mode set, outcome `AppliedNotTuned`, and the message contains "can't be tuned".
  - `PresetApplier.ModeFailureStopsAndReports`: `FailNext("SetValueAsync", Rejected, "nope")` → `Failed`, and no later call.
  - `PresetApplier.WaitsForPendingSourceSwitch`.
  - `PresetApplier.InfoOnlySendsNothing`.
  - `PresetApplier.AppliesDeemphasisAfterModeSwitch` (R17): the radio starts in AM (deemphasis hidden). Apply FM in region US → `deemphasis "75us"` is sent, even though FakeEngine's visibility flip arrives asynchronously after the mode set.
  - `PresetApplier.BandPlanOnlyReplacesDefaultGeneral`: General + region GB → `"UK"`; None → unchanged; Germany → unchanged (R8).
  - `RegionBandPlan.EveryMappedNameExists` (R8): loads the repo's `engine/sdrpp/root/res/bandplans/*.json` names through `BandPlanCatalog`, and every mapped region gives a non-null `Pick`. `Pick("BR", names)` is null.
  - `PresetApplier.NeverTouchesSourceOrFileSettings`: after applying every shipped preset, `Calls` has no `source.*` owner and no `File`-type key.
  - `PresetPicker.LoadingSendsNothing`: construct, recompute 10 times, set `LastPreset` → `Calls` is empty and `AppliedCount` is 0.
  - `PresetPicker.ChoosingCustomSendsNothing`.
  - `PresetPicker.CurrentBecomesCustomWhenTunedAway`.
  - `PresetPicker.ChoiceSavesLastPreset`, `PresetPicker.NotTunedStillSavesLastPreset` (R9): Airband on the File source → `LastPreset == "airband"`, and `Current` is Airband.
  - `PresetPicker.CurrentBecomesCustomOnModeChange`: apply FM, then set `Radio/mode` to AM → `Current` is Custom.
  - `AppSettingsStore.LastPresetSanitized`: `"../x"` → null.
- [ ] **Step 2: Run** `-Filter "FullyQualifiedName~Preset|FullyQualifiedName~AppSettingsStore"` → FAIL.
- [ ] **Step 3: Implement.** Make the `FakeEngine` change first, run the whole Shell suite, and fix only the expected values that encoded the old offset meaning. Record the count in the commit message.
- [ ] **Step 4: Run** the whole Shell suite → PASS.
- [ ] **Step 5: Commit:** `feat(presets): preset applier (mode first, keeps your station, region band plan) and picker view-model; FakeEngine tunes absolute`

### Task 10: Live coaching

**Files:**
- Create: `app/src/ZeeSDR.Shell/Onboarding/Coach.cs`, `app/tests/ZeeSDR.Shell.Tests/CoachTests.cs`
- Modify: `app/src/ZeeSDR.Shell/Storage/AppSettings.cs` (`Coaching`, `CoachingMuted`, sanitised), `app/tests/ZeeSDR.Shell.Tests/AppSettingsStoreTests.cs`, `app/src/ZeeSDR.Shell/ZeeSDR.Shell.csproj` (`InternalsVisibleTo ZeeSDR.App`, for `SimulateOverloadForTest`, R18)

**Interfaces:**
- Consumes: 1c `MainViewModel` events (`SourceStarted`, `SourceStopped`, `OverloadChanged`, `TelemetryUpdated`), `StatusBarViewModel.PostMessage`, `NotificationCenter`, `SettingsCatalog`; Task 6 `HelpPack` and `CoachRules` (`Onboarding/TipIds.cs`).
- `Coach` reads `store.Current.Coaching` and `CoachingMuted` **on every decision** and never caches them, because `ResetSeen` and `app.help/coaching` change them at runtime (R31).
- `Coach(MainViewModel main, SettingsCatalog catalog, AppSettingsStore store, HelpPack help, IUiDispatcher ui, TimeProvider time) : IDisposable`:
  - `static readonly TimeSpan RepeatAfter = 5 min, SquelchAfter = 20 s, NothingAfter = 30 s, MessageTime = 10 s`
  - `const double NothingSnrDb = 6`
  - `Func<Task>? ChoosePreset { get; set; }`
  - `event Action<string>? Fired` (the rule id)
  - `internal void SimulateOverloadForTest()`: runs the overload rule as if `OverloadChanged(true)` arrived (the Task 15 self-test step; `InternalsVisibleTo` the App)

  Rules are per P5. Messages go to `Status.PostMessage(text, StatusPriority.Coaching, MessageTime)`. The checklist goes to `Notifications.Show(new ShellNotification("coach-nothing-received", Informational, help.Text(HelpKeys.CoachNothingTitle), string.Join("\n", help.Lines(HelpKeys.CoachChecklistSteps)), [ "Choose a preset" → ChoosePreset, "Don't show this again" → mute ]))`. Timers are `TimeProvider` timers posting to `ui`, and they are cancelled on `SourceStopped` and `Dispose`.
- `AppSettings`: `bool Coaching = true`, `List<string> CoachingMuted = []`.

- [ ] **Step 1: Write the failing tests** (`FakeTimeProvider`, `QueueDispatcher`, `FakeEngine`):
  - `Coach.OverloadPostsGainAdviceOnce`: the message equals `coach.overload` at priority Coaching, and a second `true` within 5 min posts nothing.
  - `Coach.OverloadInAutoGainSaysSwitchToManual`.
  - `Coach.FlappingOverloadIsRateLimited`: toggling every second for 10 min of fake time gives at most 2 fires.
  - `Coach.SquelchClosedTwentySecondsAdvises`, `Coach.SquelchOpeningCancels`: open at 15 s → no fire.
  - `Coach.NothingReceivedShowsChecklist`: `RTL-SDR`, snr 2 dB → the notification with both actions at 30 s.
  - `Coach.SignalWithinThirtySecondsShowsNothing`, `Coach.FileSourceNotCoachedForNothingReceived`, `Coach.StopCancelsPendingChecks`.
  - `Coach.MutedRuleStaysQuietAcrossRestarts`: invoke "Don't show this again" → `CoachingMuted` contains `nothing-received`. A new `Coach` on a reloaded store doesn't fire it.
  - `Coach.DisabledSendsNothing`, `Coach.ReenabledAtRuntimeSpeaksAgain` (R31): flipping `Coaching` false then true through the store, with no new `Coach`, gives no fire while it is off and a fire once it is on again.
  - `Coach.NeverAboveWarning`: a device-lost sticky Warning is showing → the overload advice doesn't replace it.
  - `Coach.NeverChangesSettings`: after all of the above, FakeEngine `Calls` has no `SetValue*`, `TuneVfo` or `Invoke*`.
  - `AppSettingsStore.CoachingMutedSanitized`: duplicates are dropped, and at most 16 are kept.
- [ ] **Step 2: Run** `-Filter "FullyQualifiedName~Coach|FullyQualifiedName~AppSettingsStore"` → FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** → PASS.
- [ ] **Step 5: Commit:** `feat(onboarding): live coaching for clipping, a closed squelch and silence after start, rate-limited and mutable`

### Task 11: Tip scheduler and the `app.help` settings

**Files:**
- Create: `app/src/ZeeSDR.Shell/Onboarding/TipScheduler.cs` (`TipIds.cs` comes from Task 6, R7), `app/src/ZeeSDR.Shell/Settings/AppHelpSchema.cs`, `app/tests/ZeeSDR.Shell.Tests/{TipSchedulerTests.cs,AppHelpSchemaTests.cs}`
- Modify: `app/src/ZeeSDR.Shell/ViewModels/SettingBackends.cs` (`AppHelpBackend`), `app/src/ZeeSDR.Shell/ViewModels/MainViewModel.cs` (inserts the `app.help` owner beside `app.display`), `app/src/ZeeSDR.Shell/Settings/SectionMapper.cs` (`app.help` → general), `app/tests/ZeeSDR.Shell.Tests/SectionMapperTests.cs`

**Interfaces:**
- Consumes: Task 6 `HelpPack`; 1c `MainViewModel` (`SourceStarted`, `TunedHz` changes, `OverloadChanged`, `RunState`, `SelectedSource`) and `SettingsCatalog` (`Radio/mode` changes, the selected source's `gainMode`).
- `TipScheduler(MainViewModel main, SettingsCatalog catalog, AppSettingsStore store, HelpPack help, IUiDispatcher ui, TimeProvider time) : IDisposable`:
  - `static readonly TimeSpan MinGap = 20 s, AfterStart = 5 s`
  - `bool Enabled { get; set; }`: the composition sets it false under `--skip-onboarding` or while the wizard is pending
  - `Func<bool> IsBlocked { get; set; }`
  - `event Action<TipRequest>? ShowRequested`
  - `void Request(string id)`, `void Shown(string id)` (adds to `TipsSeen`), `void Closed(string id)`, `void TargetUnavailable(string id)` (re-raises once with `Fallback = true` and target `SidePanelToggle`), `void ResetSeen()` (clears `TipsSeen` and `CoachingMuted`)
  - Triggers per P4.
  - Requests that arrive while blocked, inside the gap or while a tip is open are queued (FIFO, de-duplicated), and a 1 s `TimeProvider` timer runs only while the queue is non-empty.
  - It reads `TipsSeen` from the store on every decision and never caches it (R31).
- `AppHelpSchema.Owner = "app.help"`; `Build(AppSettings current) -> (Settings, Values)`, both keys advanced, in group "Help", with full help:
  - `coaching` (bool, label "Coaching tips in the status bar")
  - `resetTips` (action, label "Show the tips again")
- `AppHelpBackend(AppSettingsStore store, SettingsCatalog catalog, TipScheduler tips, StatusBarViewModel status, HelpPack help) : ISettingBackend` (R19):
  - `Set` for `coaching`: stores it and updates the catalog value, as `AppDisplayBackend` does.
  - `InvokeAsync` for `resetTips`: `tips.ResetSeen()` + `status.PostMessage(help.Text(HelpKeys.TipsReset), Info, 4 s)`.
- `AppBackendRouter : ISettingBackend`, in `SettingBackends.cs`. The 1c panel sends every `app.*` owner to its one `appBackend`, so the composition passes a router instead of `AppDisplayBackend`:
  - `void Register(string owner, ISettingBackend backend)`
  - `Set` and `InvokeAsync` dispatch by `id.Owner`. An unregistered owner fails with `EngineStatus.NotFound`.

  The composition registers `app.display` at construction and `app.help` once the `TipScheduler` exists (Task 15).

  The router replaces `DisplayBackend` **inside** the existing `Observed(...)` wrapper, so `SettingsSent` still records every app-owned send (R27).

- [ ] **Step 1: Write the failing tests:**
  - `TipScheduler.StartTriggersTuneAfterFiveSeconds`.
  - `TipScheduler.ShowsEachTipOnce`: all six triggers twice → six `ShowRequested`, each id once.
  - `TipScheduler.NeverTwoAtOnce`.
  - `TipScheduler.RespectsMinGap`.
  - `TipScheduler.WaitsWhileBlocked`: blocked for 2 min → shown 1 s after unblocking.
  - `TipScheduler.SeenSurvivesRestart`.
  - `TipScheduler.ResetShowsAgain`.
  - `TipScheduler.DisabledShowsNothing`.
  - `TipScheduler.ModeChangeTriggersBandwidth`.
  - `TipScheduler.UnavailableTargetFallsBackOnce`.
  - `AppHelpSchema.LintsClean` (`SchemaLint` empty).
  - `AppHelpSchema.ResetTipsClearsSeenAndMuted`.
  - `AppBackendRouter.DispatchesByOwner`: `app.display` and `app.help` reach their backends, and `app.other` gives `NotFound`.
  - `SectionMapper.AppHelpInGeneral`.
  - `SectionMapper.RealSchemaInSimpleWithFileSelected` (1c) still gives exactly 10, with `app.help` present.
- [ ] **Step 2: Run** `-Filter "FullyQualifiedName~TipScheduler|FullyQualifiedName~AppHelp|FullyQualifiedName~SectionMapper"` → FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the whole Shell suite → PASS.
- [ ] **Step 5: Commit:** `feat(onboarding): TeachingTip scheduler (six tips, once each, one at a time) and Help settings`

### Task 12: First-run wizard view-model

**Files:**
- Create: `app/src/ZeeSDR.Shell/ViewModels/FirstRunWizardViewModel.cs`, `app/tests/ZeeSDR.Shell.Tests/FirstRunWizardViewModelTests.cs`

**Interfaces:**
- Consumes: Task 7 `DriverSetupViewModel`; Tasks 8–9 `PresetCatalog`, `PresetApplier`; Task 11 `TipScheduler`; 1c `MainViewModel` (`Sources`, `SelectSourceAsync`, `StartStopCommand`, `RunState`, `Panel.Reveal`).
- `enum WizardStep { Welcome, Radio, Listen, Ready }`
- `enum RadioFinding { Looking, Ready, NeedsDriver, NotFound, Network }`
- `FirstRunWizardViewModel(MainViewModel main, DriverSetupViewModel driver, PresetCatalog presets, PresetApplier applier, TipScheduler tips, AppSettingsStore store, HelpPack help, IUiDispatcher ui, TimeProvider time) : ObservableObject, IDisposable`:
  - `static bool ShouldShowAtStartup(AppSettings s, bool skipOnboarding) => !s.FirstRunCompleted && !skipOnboarding`
  - `WizardStep Step`, `RadioFinding Finding`, `string FindingText`, `DriverSetupViewModel Driver`
  - `IReadOnlyList<PresetItem> Choices` (the non-infoOnly presets, then "Just explore" with id `custom`), `PresetItem? Chosen` (default `fm-broadcast`)
  - `string Summary`
  - `IAsyncRelayCommand NextCommand, BackCommand, SkipCommand, FinishCommand, UseNetworkCommand`
  - `event Action? Closed`
  - `static readonly TimeSpan LookAgainEvery = 2 s`

  On `Radio`, it probes on entry. While `Finding is Looking or NotFound`, it starts the next probe 2 s after the previous one **completes**, so a slow (up to 5 s) probe never overlaps the next (R29). It stops when it leaves the step or is disposed. `UseNetworkCommand` sets `Finding = Network`.

  `NextCommand` is enabled on `Radio` in every finding except `Looking`. With `NotFound` it reads "Continue without a radio", and with `NeedsDriver` "Set it up later". Finish then selects nothing and doesn't start.

  `FinishCommand` does, in order:
  1. `Network` → `SelectSourceAsync("RTL-TCP")`, `Panel.Reveal(source.RTL-TCP/host)`, no start. `Ready` → `SelectSourceAsync("RTL-SDR")` if it isn't selected.
  2. The chosen preset, unless "Just explore".
  3. The start (`Ready` only, and only when not running).
  4. `FirstRunCompleted = true`.
  5. `Closed`.
  6. `tips.Request(TipIds.Tune)`.

  A start failure still completes the wizard: the 1c and Task 7 `start-failed` notification takes over. `SkipCommand` only sets `FirstRunCompleted` and raises `Closed`.

- [ ] **Step 1: Write the failing tests:**
  - `Wizard.ShouldShowOnlyOnFirstRun`.
  - `Wizard.SkipMarksCompleteAndSendsNothing`.
  - `Wizard.NothingSentBeforeFinish`: walk every step and Back → FakeEngine `Calls` has only reads and the probe count.
  - `Wizard.ReadyDongleFinishSelectsRtlSdrAppliesPresetAndStarts`: the call order is select, mode, …, `StartAsync`.
  - `Wizard.JustExploreStartsWithoutPreset`.
  - `Wizard.NeedsDriverShowsDriverPage`.
  - `Wizard.NotFoundLooksAgainEveryTwoSeconds`: with instant probes, 3 probes in 4 s of fake time; it stops after leaving the step.
  - `Wizard.SlowProbesNeverOverlap` (R29): each probe takes 4 s of fake time → never two in flight at once, and the next one starts 2 s after the previous completed.
  - `Wizard.NetworkChoiceSelectsRtlTcpRevealsHostAndDoesNotStart`.
  - `Wizard.FinishRequestsTuneTip`.
  - `Wizard.FinishWithFailedStartStillCompletes`.
  - `Wizard.BackKeepsChoice`.
- [ ] **Step 2: Run** `-Filter "FullyQualifiedName~Wizard"` → FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the whole Shell suite → PASS.
- [ ] **Step 5: Commit**, push and check CI: `feat(onboarding): first-run wizard view-model (radio check, driver, task preset, start)`

### Task 13: Help UI — ⓘ button, flyout, tooltips, F1

**Files:**
- Create: `app/src/ZeeSDR.App/Controls/{HelpCard.xaml,HelpCard.xaml.cs,HelpIllustrations.cs}`, `app/src/ZeeSDR.App/Services/HelpPresenter.cs`, `app/tests/ZeeSDR.App.Tests/UiHelpTests.cs`
- Modify:
  - `app/src/ZeeSDR.App/Controls/{SettingRow.xaml,SettingRow.xaml.cs}`: the ⓘ in `HelpSlot`, the row tooltip, F1
  - `app/src/ZeeSDR.App/MainWindow.xaml(.cs)`: toolbar tooltips from `HelpPack.Toolbar`, a window-level F1 for toolbar controls
  - `app/src/ZeeSDR.App/AutomationIds.cs`: `SettingHelp`, `HelpFlyout`
  - `app/src/ZeeSDR.App/Composition/ShellComposition.cs`: `HelpPack`, `ShellServices.HelpPresenter`
  - `app/src/ZeeSDR.App/SelfTest/SelfTestRunner.cs`

**Interfaces:**
- Consumes: Task 6 `HelpResolver`, `TooltipText`, `ValueMeaning`; 1c `IHelpPresenter`, `SettingRow`, `SettingsPanelViewModel.Reveal`.
- `HelpPresenter : IHelpPresenter`:
  - `Show(SettingViewModel s, FrameworkElement anchor)` opens one `Flyout` (`Placement = RightEdgeAlignedTop`, falling back to `Auto`) holding `HelpCard`.
  - `ShowToolbar(string toolbarHelpId, FrameworkElement anchor)`.
  - `bool IsOpen`, `void Close()`.
  - A second `Show` replaces the first.
  - Related links (R23):
    - The card links only related keys that resolve to something the user can reach:
      - a row that exists → `Panel.Reveal`
      - an advanced key while in Simple → `Panel.RevealAdvanced`, which gives the 1c "Pin to Simple / Show Advanced" choice
      - `Radio/mode` (no row: the toolbar owns it) → focus `ModePicker`
    - Any other key is left out. Choosing a link closes the flyout.
- `HelpCard`: AutomationId `HelpFlyout`, title `TitleTextBlockStyle`, sections per P3, max width 360 DIP, `IsTabStop` on the first link. `AutomationProperties.Name` is the label plus " help".
- `HelpIllustrations.For(SettingId id) -> UIElement?`: only `Radio/bandwidth` (a 240×56 DIP Canvas, Night background, three static signal humps, a Cyan 30 % rectangle whose width animates 140 → 48 → 140 DIP over 3 s, `RepeatBehavior.Forever`, static when `new UISettings().AnimationsEnabled` is false). The storyboard stops on `Unloaded`.
- `SettingRow`:
  - **ⓘ:** a `Button` (24×24, glyph `\uE946`, transparent; AutomationId `SettingHelp`, Name "Help for <Label>") when the resolved `Short` is non-empty.
  - **Tooltip:** `ToolTipService.ToolTip` on `RootGrid`, a `ToolTip` whose `Opened` sets its content to `TooltipText.Build(...)`. It replaces the 1c label-only tooltip, and `AutomationProperties.HelpText` stays `Short`.
  - **F1:** handled as in 1c, now with a presenter.
- Toolbar: each control's `ToolTipService.ToolTip` = toolbar `Short`. F1 while focus is inside the toolbar opens `ShowToolbar` for that control. The mode picker has no toolbar help id: its tooltip and F1 use the `Radio/mode` descriptor through `Show` (R20). The preset picker's tooltip and F1 come in Task 14, which creates it (R22).
- Self-test steps (after `settings-controls`):
  - `help-flyout`: `HelpPresenter.Show` on `Radio/bandwidth` → `IsOpen` and the card text contains the descriptor's `Detail` within 25 s (R14). Then open and close it 5 times; `SettingsSent` is unchanged afterwards (help sends nothing).
  - `tooltip-text`: `TooltipText.Build` for the realised bandwidth row's value contains "Now:".

- [ ] **Step 1: Write the failing tests** (App; each calls `UiSession.RequireDesktop()` and has `[Timeout(180000, CooperativeCancellation = true)]`, R26):
  - `UiHelp.InfoButtonOpensFlyout`: in Simple, find `Setting:Radio/bandwidth` → its `SettingHelp` button → Invoke → an element `HelpFlyout` whose text contains "When to change it" appears within `Bounded.Io`. Esc closes it.
  - `UiHelp.F1OpensFlyout`: focus `Setting:Radio/volume`'s control, send F1 → `HelpFlyout` appears.
  - `UiHelp.RelatedLinkRevealsRow` (R23): in **Advanced**, open help on `Setting:Radio/bandwidth`; its `related` are `mode` and `snapInterval`. Invoke the `snapInterval` link → the flyout closes and `Setting:Radio/snapInterval` is on screen.
  - `SelfTest.PassesWithFileSource` includes `help-flyout` and `tooltip-text`.
- [ ] **Step 2: Run** `-Filter "FullyQualifiedName~UiHelp|FullyQualifiedName~SelfTest"` → FAIL.
- [ ] **Step 3: Implement.** Every flyout or tooltip callback checks `UiLifetime.IsClosed`.
- [ ] **Step 4: Run** the App suite → PASS. Record the self-test duration on CI after the push following this task, and apply the R14 headroom rule.
- [ ] **Step 5: Commit:** `feat(app): help button, flyout, rich tooltips and F1 for every setting and toolbar control`

### Task 14: Toolbar preset picker, title-bar drag regions, palette close

**Files:**
- Create: `app/src/ZeeSDR.App/Services/TitleBarRegions.cs`, `app/tests/ZeeSDR.App.Tests/UiPresetTests.cs`
- Modify:
  - `app/src/ZeeSDR.App/MainWindow.xaml(.cs)`: the `PresetPicker` in `PresetSlot`, `ToolbarParts`, `ApplyToolbarStep` step 5, `ToolbarProblem`, `SetTitleBar(TitleBar)`
  - `app/src/ZeeSDR.App/Views/CommandPalette.xaml.cs` (raises `IsOpenChanged`)
  - `app/src/ZeeSDR.App/AutomationIds.cs`: `PresetPicker`, `OverflowPresets`
  - `app/src/ZeeSDR.App/Composition/ShellComposition.cs`: `PresetCatalog`, `PresetApplier`, `PresetPickerViewModel`, and the palette actions "What are you listening to?" (opens the picker) and one action per preset titled "Preset: <label>"
  - `app/src/ZeeSDR.App/SelfTest/SelfTestRunner.cs`
  - `app/tests/ZeeSDR.App.Tests/{UiToolbar.cs,UiPaletteTests.cs,UiShellTests.cs}` (R27)

**Interfaces:**
- Consumes: Task 9 `PresetPickerViewModel`; Task 13 `HelpPresenter.ShowToolbar`.
- The preset picker gets its toolbar tooltip (`ToolbarHelpIds.Preset`) and its F1 → `ShowToolbar(Preset, picker)` here, because Task 13 ran before the picker existed (R22). The `OverflowPresets` submenu item gets the same tooltip.
- The composition passes `PresetApplier` the **unwrapped** `DisplayBackend`, not the `Observed(...)` one (R27).
- **`PresetPicker`** (`ComboBox`, AutomationId `PresetPicker`):
  - Setup: placeholder "What are you listening to?", `MinWidth` 168 (120 from step 3), its own 8 DIP right margin, items `PresetItem.Label`, each item's tooltip its `Description`.
  - Binding: one-way to `Current`, with a `SelectionChanged` handler that calls `ChooseCommand` only for a loaded, armed picker and a user-driven change. The 1c mode-picker pattern: arm after `Loaded` + first sync; programmatic `SelectedItem` sets are guarded by a flag.
  - Results: `Applied` → a 6 s status message with `PresetResult.Message` (Info, or Warning for `AppliedNotTuned`/`Failed`). `InfoOnly` → an Informational notification `preset-info` with the description.
- **Toolbar step 5:**
  - The picker collapses, and `OverflowPresets` (a `MenuFlyoutSubItem` "What are you listening to?" with one item per preset) shows in the "More" menu.
  - `MostCompactToolbar` becomes 5.
  - `ToolbarProblem` also requires the preset choice on the toolbar or in the menu.
  - `UiToolbar.ChoosePreset(UiSession s, string label)` uses either.
- `TitleBarRegions(AppWindow w, FrameworkElement titleBar, Func<IEnumerable<FrameworkElement>> interactive, Func<bool> paletteOpen)`:
  - `void Update()`, called on layout updates of the title bar, `FitToolbar`, DPI changes and `CommandPalette.IsOpenChanged`. It sets `NonClientRegionKind.Passthrough` rects in physical pixels: each visible interactive control's bounds, or the whole title-bar row while the palette is open.
  - `IReadOnlyList<Windows.Graphics.RectInt32> LastPassthrough` (self-test).
  - It returns at once when `UiLifetime.IsClosed`.
  - While the wizard overlay or a `ContentDialog` is open, the passthrough stays as it is (only the palette widens it). An exposed title-bar gap therefore stays a drag area. That is accepted and stated here (R27).
- Self-test steps:
  - `preset-picker`: the picker shows `Current` and `AppliedCount == 0`. It is part of the extended `settings-untouched` check.
  - `preset-apply` (ordered after every step that assumes 1c defaults, R39): `ChooseCommand` with Airband on the File source → `Radio/mode` reads `AM` within 25 s (R14), and the result is `AppliedNotTuned`. The step restores what it changed: mode WFM with the 1c bandwidth, step and de-emphasis values read before, the band plan, and `LastPreset`.
  - `title-bar-regions`: every visible `ToolbarParts` element's bounds lie inside a passthrough rect, no rect reaches into `CaptionColumn`, and with the palette open there is one rect covering the row.
  - `toolbar-narrow` (1c): at 800 DIP, step 5 passes `ToolbarProblem`.

- [ ] **Step 1: Write the failing tests:**
  - `UiPreset.PickerAppliesAirband`: `UiToolbar.ChoosePreset(s, "Airband (AM)")` → `ModePicker` shows `AM` within `Bounded.Io`, the status message mentions the recording can't be tuned, and the picker still reads "Airband (AM)" (`LastPreset` saved on `AppliedNotTuned`, R9).
  - `SelfTest.StartInAdvancedSendsNothingUntouched` (1c) stays green with the picker on the toolbar: its `settings-untouched` step now also requires `PresetApplier.AppliedCount == 0`.
  - `UiPreset.CustomShownAfterModeChange` (R9; replaces the infeasible tune-away version). The UI WAV's centre is locked at 100 MHz, so typing `125` would be rejected:
    1. Apply "FM broadcast" and check the picker reads "FM broadcast" (precondition).
    2. Pick `AM` in `ModePicker` → the picker reads `Custom`.

    Tuning away stays covered by the Shell test `PresetPicker.CurrentBecomesCustomWhenTunedAway`.
  - `UiPalette.TitleBarClickCloses`: open Ctrl+K, click at the title-bar row's vertical centre, 40 DIP left of the caption buttons → `PaletteBox` is gone within `Bounded.Io`.
  - `UiShell.WindowDragsByToolbarGap`: drag from the pixel just right of `ModePicker` → the window's position changes.
  - `SelfTest.PassesWithFileSource` includes the four steps.
- [ ] **Step 2: Run** → FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the App suite → PASS. Run `--self-test` locally at 125 % if available, and note the result in the commit message.
- [ ] **Step 5: Commit:** `feat(app): "What are you listening to?" picker, whole-row title-bar drag, palette closes on a title-bar click`

### Task 15: TeachingTips and coaching in the window

**Files:**
- Create: `app/src/ZeeSDR.App/Services/{OnboardingHost.cs,DialogGate.cs}`, `app/tests/ZeeSDR.App.Tests/UiOnboardingTests.cs`
- Modify (also): `app/src/ZeeSDR.App/MainWindow.xaml.cs` (`ShowImportAsync`, `ShowAboutAsync` and the 1c dialog helper go through `DialogGate`)
- Modify:
  - `app/src/ZeeSDR.App/MainWindow.xaml(.cs)` (one `TeachingTip x:Name="Tip"`, AutomationId `TeachingTip`)
  - `app/src/ZeeSDR.App/AutomationIds.cs` (`TeachingTip`)
  - `app/src/ZeeSDR.App/CommandLine.cs` (`--skip-onboarding` → `SkipOnboarding`; `--self-test` implies it)
  - `app/src/ZeeSDR.App/Composition/ShellComposition.cs`: `Coach` (with `ChoosePreset` opening the picker or the "More" submenu), `TipScheduler`, `AppHelpBackend` registered on the `AppBackendRouter` (which replaces `AppDisplayBackend` as the panel's `appBackend`; `app.display` is registered at construction), the palette action "Show the tips again"
  - `app/src/ZeeSDR.App/SelfTest/SelfTestRunner.cs` (the steps below, plus `QueueUiWorkForClose` opens a tip)
  - `app/tests/ZeeSDR.App.Tests/{UiSession.cs,CommandLineTests.cs}`: `Start(string extraArgs, CancellationToken ct, string? configRoot = null, bool onboarding = false)` adds `--skip-onboarding` unless `onboarding`; `CommandLine.ParsesSkipOnboarding`

**Interfaces:**
- Consumes: Task 11 `TipScheduler`; Task 10 `Coach`; 1c `AutomationIds`, `MainWindow` parts and `SidePanel`.
- `OnboardingHost(MainWindow w, TipScheduler tips, HelpPack help)`:
  - It resolves targets: `waterfall` → `WaterfallView`; `mode-picker` → `ModePicker`; `row:<owner>/<key>` and `row:gainMode` (the selected source's `gainMode` row) → the realised `SettingRow`, only when `IsShown`, visible, with a non-zero size and the side panel open; `side-panel-toggle` → `SidePanelToggle`.
  - An unresolvable target → `tips.TargetUnavailable`.
  - It shows the request in `Tip`: `Title`, `Subtitle = Text`, with the fallback prefix when `Fallback`, `CloseButtonContent "Got it"`, `PreferredPlacement Auto`, `IsLightDismissEnabled false`.
  - Then `tips.Shown`; on `Closed`, `tips.Closed`.
  - `IsBlocked` = the palette, a `ContentDialog` (through the `DialogGate` below), the wizard or the help flyout is open.
- `Services/DialogGate.cs` (App, R33): `static bool IsOpen`, `static Task<ContentDialogResult?> ShowAsync(ContentDialog d)`. WinUI allows one `ContentDialog` at a time, so when one is already open it returns null without showing. Every `ContentDialog` in the app goes through it: About, Import, the Task 16 `DriverDialog`. It also feeds `IsBlocked`.
- Self-test steps (ordered after every step that assumes 1c defaults; each restores what it changed, R39; waits 25 s, R14):
  - `tips`: `Request(tune)` with `Enabled` forced on → `Tip.IsOpen` with `Target == WaterfallView`. Close → `TipsSeen` contains `tune`. Restore `TipsSeen` and `Enabled`.
  - `tip-fallback`: close the side panel, request `bandwidth` → the target is `SidePanelToggle` and the text starts with the fallback prefix. Close the tip, reopen the panel, restore `TipsSeen`.
  - `coach`: raise the coach's test seam `Coach.SimulateOverloadForTest()` → the status message equals `coach.overload`.
  - `close-with-pending-tip`: `QueueUiWorkForClose` queues a tip request and a 50 ms timer that touches `Tip`, and the exit code must be 0.

- [ ] **Step 1: Write the failing tests:**
  - `UiOnboarding.TipShownOnceAcrossRestarts`: `Start(…, onboarding: true)` on a root whose `shell.json` is pre-written with `"firstRunCompleted": true` (R24). Press Start → `TeachingTip` with text "Click a bright line to tune to it." appears within `Bounded.Io`. Click "Got it". Restart on the same root and press Start → no `TeachingTip` within 15 s.
  - `UiOnboarding.TipFallsBackWhenTargetHidden`: a root pre-written with `"firstRunCompleted": true` (R24), `tune`, `vfo`, `zoom` and `mode` pre-seen, and the side panel closed. Select a mode → the `bandwidth` tip appears targeted at `SidePanelToggle` (its text starts with "In the settings panel").
  - `UiOnboarding.ShowTipsAgainFromPalette`: a root pre-written with `"firstRunCompleted": true`, `TipsSeen` holding all six ids and `CoachingMuted` holding `nothing-received` (R24, otherwise the test would assert nothing). Palette "Show the tips again" → both lists are empty in `shell.json` within `Bounded.Io`.
  - Self-test step `dialog-gate` (R33):
    1. Open About through `DialogGate`.
    2. Call `composition.ShowImport()` → it returns without throwing, `DialogGate.IsOpen` stays true, and no second dialog is in the visual tree.
    3. Close About.
  - `CommandLine.ParsesSkipOnboarding`.
  - `SelfTest.PassesWithFileSource` includes the five steps (`tips`, `tip-fallback`, `coach`, `close-with-pending-tip`, `dialog-gate`) and exits 0.
- [ ] **Step 2: Run** → FAIL.
- [ ] **Step 3: Implement.** Every 1c UI test keeps passing, because `UiSession` now adds `--skip-onboarding`.
- [ ] **Step 4: Run** the App suite → PASS.
- [ ] **Step 5: Commit:** `feat(app): TeachingTips with target fallback, coaching wired to the status bar and notifications`

### Task 16: First-run wizard, driver dialog, rtl_tcp in the app

**Files:**
- Create: `app/src/ZeeSDR.App/Views/{FirstRunWizard.xaml,FirstRunWizard.xaml.cs,DriverSetupView.xaml,DriverSetupView.xaml.cs,DriverDialog.xaml,DriverDialog.xaml.cs}`, `app/tests/ZeeSDR.App.Tests/UiDriverTests.cs`
- Modify:
  - `app/src/ZeeSDR.App/MainWindow.xaml(.cs)` (the wizard overlay in the root grid, `Canvas.ZIndex` 20)
  - `app/src/ZeeSDR.App/AutomationIds.cs` (below)
  - `app/src/ZeeSDR.App/Composition/ShellComposition.cs`:
    - `UsbProbe`, and `ElevatedDriverInstaller(Path.Combine(AppContext.BaseDirectory, "zeesdr-driver-helper.exe"), Shell32.RunElevated, 120 s)`
    - `DriverSetupViewModel` with `OwnerWindow` = the window handle
    - `MainViewModel.RtlNeedsDriverAsync` / `ShowDriverSetup`
    - the palette actions "Run the setup again" and "Install the RTL-SDR driver"
  - `app/src/ZeeSDR.App/SelfTest/SelfTestRunner.cs`
  - `app/tests/ZeeSDR.App.Tests/UiOnboardingTests.cs`
  - `app/tests/ZeeSDR.App.Tests/{AppOutputTests.cs,UiShellTests.cs}`: check only (R32), see below

**Interfaces:**
- Consumes: Tasks 7, 12, 15.
- Launches that bypass `UiSession` will now show the wizard on their fresh roots. That is kept on purpose, as close-with-wizard coverage. These are `AppOutput.LaunchesAndShowsWindow`, `AppOutput.CloseDuringStartupExitsCleanly` and the two `UiShell` second-instance tests. Each must still assert exit code 0; check them, and add the assertion wherever it's missing (R32).
- `AutomationIds`: `WizardOverlay`, `WizardNext`, `WizardBack`, `WizardSkip`, `WizardFinish`, `WizardChoices`, `WizardFinding`, `WizardNetwork`, `DriverDialog`, `DriverExplanation`, `DriverInstallButton`, `DriverGuidanceButton`, `DriverGuidance`, `DriverResult`.
- `FirstRunWizard : UserControl`:
  - Layout: a 560 DIP card on a Night 60 % smoke layer, a page per `WizardStep` with a 150 ms cross-fade (none when animations are off), and the `Radio` step embedding `DriverSetupView` when `NeedsDriver`.
  - The card has `MaxHeight` = the window height − 48 DIP, and each page's body sits in a `ScrollViewer`. So the Listen page's ten choices scroll inside the card on the CI runner's roughly 700 DIP-tall window, while the buttons stay visible.
  - Keyboard: Enter = Next/Finish, Esc = Skip (asks "Skip the setup? You can run it again from the search (Ctrl+K)." with Yes/No).
  - Focus moves to each page's first control.
  - It opens after the first `Loaded` when `ShouldShowAtStartup` is true; `TipScheduler.Enabled` turns true when it closes.
- `DriverSetupView : UserControl`, bound to `DriverSetupViewModel`:
  - It shows the explanation (`DriverExplanation`).
  - Buttons: **Install driver** (`DriverInstallButton`, accent style, a ProgressRing while `Installing`), **Show me how to do it myself** (`DriverGuidanceButton`) and **Not now**.
  - The result goes in `DriverResult` (`InfoBar`), and the numbered Zadig steps in `DriverGuidance`, with a `HyperlinkButton` to `https://zadig.akeo.ie`.
  - Before the click nothing is launched.
- `DriverDialog : ContentDialog` hosts `DriverSetupView`. It opens from the `start-failed` action and the palette, **only through `DialogGate`** (R33), and refreshes the probe on open.
- Self-test steps (ordered last, before `shutdown`; each restores what it changed, R39; waits 25 s, R14):
  - `wizard`: open the wizard VM explicitly, go Next → `Radio` (the probe finishes in some state) → Next → choose `fm-broadcast` → Finish.
    - Expected: `FirstRunCompleted` true, the source unchanged when no RTL-SDR is present (`NotFound` → no start), and `tune` requested.
    - Restore: `FirstRunCompleted` (the self-test root started false), the tip queue, `LastPreset`.
  - `driver-dialog`: open `DriverDialog` on the real probe's output. `DriverInstallButton` is enabled only when the state is `NeedsDriver` (on CI: `NotFound`, so disabled). The installer is never invoked: `ElevatedDriverInstaller.LaunchCount == 0` (IVT from Task 7). Close the dialog.
  - `rtl-tcp`: start an in-process `TcpListener` on `127.0.0.1:0` that sends `RTL0` + tuner 5 + 29 and then u8 noise. Select `RTL-TCP`, set host and port through the catalog backend, Start → `Running` and `FftFramesIngested` rising. Restore: Stop, select `File`, and Start again if it was running before.
  - `rtl-tcp-refused`: a closed port → a `start-failed` notification containing "nothing is listening". Restore: dismiss it and select `File`.

- [ ] **Step 1: Write the failing tests:**
  - `UiOnboarding.WizardOnFreshRootAndSkip`: `Start(…, onboarding: true)` on a fresh root → `WizardOverlay` within `Bounded.Io`. `WizardSkip`, then confirm Yes → it closes, and `shell.json` has `"firstRunCompleted": true` within `Bounded.Io`. Restart → no wizard within 15 s.
  - `UiOnboarding.WizardKeyboardOnly`: Tab and Enter reach `WizardFinish` with "Just explore" chosen. On CI there is no RTL-SDR, so Finish doesn't start, and the tune tip appears within `Bounded.Io`. `WizardFinish` stays visible while the Listen page's list scrolls.
  - `UiDriver.DialogExplainsBeforeElevating`: palette "Install the RTL-SDR driver" → `DriverDialog` with `DriverExplanation` text containing "Windows will ask". `DriverInstallButton` is not invoked by the test. `DriverGuidanceButton` → `DriverGuidance` contains "Zadig".
  - `SelfTest.PassesWithFileSource` includes `wizard`, `driver-dialog`, `rtl-tcp` and `rtl-tcp-refused`.
- [ ] **Step 2: Run** → FAIL.
- [ ] **Step 3: Implement.** The wizard's 2 s poll and every dialog continuation check `UiLifetime.IsClosed`.
- [ ] **Step 4: Run** all three suites, Debug → PASS.
- [ ] **Step 5: Commit**, push and check CI: `feat(app): first-run wizard, driver dialog with explained UAC step and Zadig guidance, rtl_tcp self-test`

### Task 17: Docs, handoff, final verification

**Files:**
- Create: `docs/superpowers/phase1d-handoff.md`, `docs/superpowers/phase1d/*.png`
- Modify: `README.md` (status line; "Beginner help" and "rtl_tcp" paragraphs; where presets live and how to add one), `docs/superpowers/plans/ROADMAP.md` (row 1d → Done, with links to this plan and the handoff), `app/src/ZeeSDR.App/{CommandLine.cs,SelfTest/SelfTestRunner.cs}` and `app/tests/ZeeSDR.App.Tests/CommandLineTests.cs` (`--screenshot-scene`, in its own commit, R36)

- [ ] **Step 1: Full verification, Debug and Release:**
  - `cmake --build build/all-x64-<cfg>`, `ctest --test-dir build/all-x64-<cfg> --output-on-failure` (the only skips are the 1b expected skips)
  - `scripts/build-app.ps1 -Configuration <cfg>`, `scripts/test-app.ps1 -Configuration <cfg>`: every test PASS; the allowed non-passes are the 1c ones (`SkipsFileLinkEntries` and `PresetCatalog.SkipsReparsePoints` without the symlink privilege, "no interactive desktop" on CI)
  - Record the totals.
- [ ] **Step 2: Screenshots** with `--screenshot`, at the current scale, dark and light: `wizard-radio.png` (the wizard's radio page), `help-flyout.png` (the bandwidth flyout), `preset-picker.png` (the picker open), `tip-tune.png` (the tune tip). Add a test-only flag `--screenshot-scene wizard|help|presets|tip` (`CommandLine.ParsesScreenshotScene`) that opens the scene before capturing. Inspect each with the Read tool: nothing clipped, brand colours, readable text.

  `--screenshot-scene` is product code, so it gets its own commit (`feat(app): --screenshot-scene for the 1d docs`) and the normal task review, before the docs commit (R36).
- [ ] **Step 3: Write the handoff** in the 1c handoff's structure:
  - What shipped, expected skips and known limitations:
    - one illustration only
    - no `.resw` yet (help pack)
    - the driver helper untested on hardware until [HW] 2
    - upconverter offsets in Phase 2
    - preset regional values best-effort
  - Notes for 1e:
    - the helper and presets folders, and `rtl_tcp_source.dll`
    - the installer must ship `zeesdr-driver-helper.exe` beside `ZeeSDR.exe` and install **per-machine** (Program Files); the portable zip carries the inherent risk of an unsigned elevated exe in a user-writable folder (R10)
    - the helper's exit codes 0–8 are frozen
  - Planner's calls P1–P16 and the pre-flight rulings R1–R40 and D1–D3 with any changes, the owner [HW] batch below, and the deferred minors.
- [ ] **Step 4: Commit:** `docs: Phase 1d handoff, README beginner-help and rtl_tcp sections, roadmap`
- [ ] **Step 5:** Push and confirm CI is green on the draft PR. Do not merge (the owner decides).

## Phase 1d exit criteria

- **Wizard:** a fresh config root opens the first-run wizard. Its radio check reports Ready, Needs a driver or Not found from a real SetupAPI probe. Finish applies the chosen preset and starts; Skip only marks it done. It never shows again.
- **Help:** every setting row has an ⓘ button and a tooltip with its label, short help and (where defined) the meaning of its value. F1 opens the same flyout for rows and toolbar controls. `HelpCoverage.EveryRowSettingHasFullHelp` passes.
- **TeachingTips:** the six tips each show at most once, one at a time, with target fallback, and "Show the tips again" brings them back.
- **Coaching:** it reacts to clipping, a closed squelch and silence after start, is rate-limited and mutable, and never changes a setting.
- **Presets:** the toolbar (and the "More" menu at 800 DIP) offers the ten shipped presets plus Custom. A preset changes only its own fields, keeps an in-range station, and is refused if its file carries anything else.
- **Driver:** the driver is installed only after an explained page and a user click, through the Windows UAC prompt. Every other outcome leads to the Zadig steps. No test or code path elevates on its own.
- **`rtl_tcp`:** it streams from a loopback server in the engine tests and the app self-test. All network waits are bounded, and each failure has a plain message.
- **Core IQ:** DC block, invert IQ and decimation are advanced settings in the Source section.
- **Title bar:** the window drags by any empty title-bar pixel, a title-bar click closes the palette, and the 800 DIP toolbar passes `toolbar-narrow`.
- **Build and tests:** ABIs are zse 2 / zsr 1. All CTest and `dotnet test` suites pass locally (Debug and Release) and on CI.

## Owner [HW] batch (needs you, the RTL-SDR and an unlocked desktop)

From the worktree after `. scripts/devshell.ps1`, `cmake --build build/all-x64-release` and `scripts/build-app.ps1 -Configuration Release`. Run `app\src\ZeeSDR.App\bin\x64\Release\net10.0-windows10.0.26100.0\win-x64\ZeeSDR.exe`. Items that say "fresh" add `--config-root C:\ZeeSDR-trial-<n>` (a new folder each time) so your own settings stay untouched.

1. **First listen, the beginner way (the §2 goal):** fresh, RTL-SDR plugged in. The wizard opens and says your RTL-SDR is ready. Choose FM broadcast and press Start listening. Time it from launch to hearing a station (the goal is under 2 minutes). The TeachingTip "Click a bright line to tune to it." points at the waterfall: click a bright line and check you hear that station. Note anything that confused you.
2. **Driver install (optional, about 10 minutes, reversible):**
   1. Device Manager → Universal Serial Bus devices → your RTL-SDR ("Bulk-In, Interface (Interface 0)") → Uninstall device, tick "Attempt to remove the driver", OK. Unplug and replug: it now shows with a yellow mark or as "RTL2838UHIDIR".
   2. Fresh ZeeSDR: the wizard says it needs a driver. Read the explanation (is it clear?) and press Install driver. Windows asks for permission (unknown publisher): answer **No**. ZeeSDR says nothing changed and offers the Zadig steps, and no second permission window appears.
   3. Press Install driver again and answer **Yes**. "Driver installed" appears, then Start listening plays.
   4. If it says it couldn't, note the message, then use the Zadig steps it shows (they must work as written) to get back to WinUSB.
3. **In use elsewhere:** with SDR++ (or another SDR program) holding the dongle, press Start in ZeeSDR. The message says the RTL-SDR is in use, with no driver offer.
4. **Tooltips and help:** hover Gain, Bandwidth, Squelch level and Volume. Each tooltip appears after about half a second with "Now: … — …". Press ⓘ on Bandwidth: the flyout reads well and its little animation plays (and stands still with Settings → Accessibility → Visual effects → Animation effects off). Focus the frequency box and press F1.
5. **Coaching:**
   - Gain mode Manual and Gain at maximum near a strong FM station → "Signal is clipping — try lowering Gain" in the status bar.
   - Squelch on, level dragged to the top → after 20 s, "Squelch is muting everything — lower it".
   - Remove the antenna, tune an empty frequency, Stop and Start → after 30 s, the checklist; "Don't show this again" keeps it away after a restart.
6. **Presets:** try each preset from the toolbar. Note any frequency, mode or band plan that is wrong for your country. ADS-B only shows information. After tuning away, the picker shows Custom.
7. **TeachingTips:** fresh. Over the first few minutes of listening, the six tips appear one at a time, never two together, and never again after a restart. Advanced → General → Help → "Show the tips again" brings them back.
8. **rtl_tcp (optional; needs `rtl_tcp.exe` from the rtl-sdr-blog Windows release):**
   - Close ZeeSDR, run `rtl_tcp -a 127.0.0.1`. In ZeeSDR pick RTL-TCP, set Server `127.0.0.1` and Start: it plays.
   - Stop it, set the port to 1235 and Start → "nothing is listening on port 1235".
   - While playing, close the rtl_tcp window → "The rtl_tcp server closed the connection" and the button returns to Start.
   - On a second PC on your network, use its IP address.
9. **IQ settings:** Advanced → Source. "Remove the centre spike" removes the spike in the middle of the spectrum; Decimation 2× halves the visible width; "Swap I and Q" mirrors the spectrum.
10. **Title bar:** drag the window by the gaps between toolbar controls and by the "ZeeSDR" name. Narrow the window to its minimum: "What are you listening to?" is in the "⋯" menu. With Ctrl+K open, click the title bar: the search closes.
11. **Waterfall labels:** the VFO chip reads in full ("WFM · 100.000 MHz · 150 kHz"), and the VFO line no longer crosses the axis numbers.
12. **Narrator:** with Narrator on, the TeachingTip, the help flyout and every wizard page are read out, and the wizard works with the keyboard only (Tab, Enter, Esc).
13. **No crash on close:** close ZeeSDR once with a tip showing, once with the wizard open and once with a help flyout open. No "ZeeSDR stopped working", and no Application-log error 0xc000027b.
14. **Still pending:** the 1c [HW] batch ([phase1c-handoff.md](../phase1c-handoff.md)), the 1b and 1a batches and the Phase 0 checklist.
