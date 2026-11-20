<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# ZeeSDR Phase 5a: Polish (accessibility, localisation readiness, signal detection, release hygiene) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Make ZeeSDR usable by everyone and ready to hand out. Phase 5a has four deliverables:
- **Accessibility.** Every control has a Narrator name, and every feature can be reached with the keyboard alone. High contrast works, text scaled to 200% doesn't clip, and focus is always visible. Automated UIA audits keep it that way.
- **Localisation readiness.** Every user-visible English string comes from the help pack. A pseudo-locale run catches hard-coded, truncated and concatenated text. Numbers and frequencies are shown in the user's culture and saved culture-invariant. No translations ship.
- **Signal detection.** The waterfall marks active signals automatically. A beginner turns on **Find signals**, sees a list of what is on the air ("162.025 MHz · strong · about 12 kHz wide · likely FM voice"), and clicks or presses a key to tune to one.
- **Release hygiene that needs no certificate.** The installer and the portable zip carry the GPL source offer and third-party notices for every bundled component. A source zip is built next to every installer. The About box shows the exact version and build and copies the details for bug reports. Logging survives crashes and stays bounded.

**Architecture:** Two lanes in parallel git worktrees that meet at two merge points, as in 3a, 3b and 4a.
- **Lane N (native C++ and packaging):**
  - a pure signal-detector library in `zeesdr_core`;
  - a ZeeSDR-own engine module, **Signal Finder**. It is off by default and reads the engine's FFT ring like the scanner. It publishes the found signals over the existing ABI v3 `zse_call` plus a telemetry doorbell.
  - the third-party notices manifest and its generator and coverage check;
  - the GPL source offer, the source zips and the commit-stamped version in `package.ps1`, the installer and the release workflow.
- **Lane S (shell C# and app WinUI):**
  - culture-aware help-pack loading, text templates and a pseudo-locale;
  - every remaining literal string moved into the pack, and culture-safe number formatting;
  - the accessibility work and its audits;
  - high contrast and text scaling;
  - the signals client, view-model, waterfall chips, click snapping and Signals section, built against the contract below and a `FakeEngine` until M1;
  - the About box v2 and crash-safe logging.

**No ABI change:** the engine stays at ABI **3** and the renderer at ABI **2**. Signal markers use the renderer v2 bookmark chips. Click-to-tune snapping happens in the shell's handling of `ZSR_REQ_TUNE`. High contrast maps to existing display settings (P3).

**Tech Stack:** Unchanged from 4a: .NET SDK 10.0.404, Windows App SDK 1.8 (`Microsoft.WindowsAppSDK.WinUI` 1.8.260803003), CommunityToolkit.Mvvm 8.4.2, System.Text.Json (source-generated), MSTest 4.5.3, FlaUI.UIA3 4.0.0; C++20, CMake, vcpkg; Inno Setup 6. No new NuGet package and no new vcpkg port.

**Spec:** `docs/superpowers/specs/2026-11-15-zeesdr-design.md`. Binding sections:
- §9 item 5 (Polish): "Signal detection, 3D view, localisation, accessibility audit (Narrator, high contrast), ARM64, code signing + MSIX, winget/Store listing".
- §7.4: "Signal detection: outline detected carriers; hover shows estimated bandwidth and a guessed mode ('likely NFM voice')".
- §2 Goals: "keyboard navigation, screen-reader support", "high-DPI"; Anti-goal: "Expert workflows becoming *slower* … missing shortcuts".
- §3: GPLv3 "all ZeeSDR source is published"; "No code-signing certificate for now. Releases ship unsigned … Signing … and MSIX are added later without changing the app."
- §6.1: "Help strings … keyed by setting id so they can be localised; the engine ships English defaults."
- §10 (credit line in About), §1 (product rules), §12 (testing).

Inputs:
- The 4a plan and its pre-flight rulings: B2 (bundled modules start off), B3 (the doorbell pattern), the CPU constraint and the **hard rule**.
- The handoffs, read with `git show phase4a-shell:docs/superpowers/phase3a-handoff.md`, `phase3b-handoff.md` and `phase4a-handoff.md`. They hold the known flakes and test totals (Shell 671 + 3 skipped, Native 81, App 78, CTest 910 + 4 skipped).
- Engine:
  - `engine/sdrpp/misc_modules/scanner/src/scan_logic.h` (`noiseFloor`, `expectedNoisePeak`, `Frame`; how the scanner reads the FFT ring);
  - `engine/zeesdr/fft/fft_ring.h`, `engine/zeesdr/engine.cpp` (`kBundledModules`, `BundledModule.enabledByDefault`);
  - `docs/module-porting.md` ("Decoders (Phase 4)", the hard rule).
- Shell:
  - `app/src/ZeeSDR.Shell/Help/{HelpPack.cs,HelpKeys.cs,HelpResolver.cs,help.en-US.json}`;
  - `Text/{FrequencyText.cs,ValueText.cs}`;
  - `Storage/{FileLog.cs,AppPaths.cs}`;
  - `Decoders/DecoderOutputClient.cs` (the coalesced fetch pattern);
  - `Bookmarks/StationMatcher.cs`, `Waterfall/WaterfallBookmark.cs`.
- App:
  - `app/src/ZeeSDR.App/{AutomationIds.cs,App.xaml.cs,CommandLine.cs,MainWindow.xaml(.cs),Themes/Brand.xaml}`;
  - `Views/AboutDialog.xaml(.cs)`, `Controls/WaterfallView.xaml(.cs)`, `SelfTest/SelfTestRunner.cs`;
  - `app/src/ZeeSDR.Native/Render/RendererHost.cs` (the `ZsrConst.ReqTune` case).
- Packaging: `scripts/package.ps1`, `installer/zeesdr.iss`, `.github/workflows/release.yml`, `engine/vcpkg.json`, `render/vcpkg.json`, `engine/vcpkg-ports/`, `app/Directory.Packages.props`.

**Owner decisions applied (2026-11-20):**
- The owner is a beginner with an RTL-SDR only, in New Zealand.
- There is no code-signing certificate, so releases stay unsigned. Signing and MSIX are blocked, and winget is blocked for now (P12).
- Testing is local only, and hardware checks go to the owner's [HW] batch.
- Phase 5 is split into **5a** (this plan) and **5b**: the 3D view, ARM64, signing, MSIX and winget, Discord presence, and anything that needs a renderer ABI change. 5b is outlined in ROADMAP.md.

## Global Constraints

- Every new source file starts with an SPDX line:
  - `// SPDX-License-Identifier: GPL-3.0-or-later` (C#, C++);
  - `<!-- … -->` (XAML, csproj, Markdown);
  - `# …` (CMake, PowerShell, YAML).
  - JSON data files and licence texts can't carry one.
- **Platform, projects, packages:** as 4a: Windows 10 1809+, x64. Package versions live only in `app/Directory.Packages.props`. **No new NuGet package and no new vcpkg port.**
- **ABIs:** `zse_abi_version() == 3` and `zsr_abi_version() == 2` throughout.
  - Nobody edits `engine/zeesdr/abi/zeesdr_engine.h`, `render/include/zeesdr_render.h` or the `ShellComposition` ABI constants.
  - A task that finds it needs an ABI change stops and reports, because 3c holds the claim on renderer ABI 3 (P3).
  - The Signal Finder JSON (Shared contracts) is frozen like a protocol: fields may be added, never renamed or removed.
- **Lanes and file ownership:**
  - Lane N owns `engine/**`, `render/**`, `scripts/**`, `installer/**`, `licenses/**`, `.github/workflows/**` and `docs/module-porting.md`.
  - Lane S owns `app/**`, `presets/**`, `README.md`, `docs/INSTALL.md` and the handoff.
  - A task that must touch the other lane's files says so in its Files list.
- **CPU (owner rule, as 4a):**
  - The Signal Finder instance is **disabled by default**.
  - While disabled it has no thread and does no work: the constructor registers settings, methods and config only, and `enable()` starts the worker.
  - Its `_test` method (only under `ZEESDR_TESTING`) returns `{"runningBlocks": n, "threads": n}`, and a test asserts zeros while it is disabled.
  - Enabled, one analysis of at most 65 536 bins costs under 2 ms on the dev machine (benchmark test).
- **Threading:** as 4a.
  - The finder's worker never takes `Engine::apiMutex()`. It reads the FFT ring lock-free and publishes through the throttled `telemetry().publish`.
  - Methods return within 100 ms.
  - Destructors and `disable()` follow the hard rule.
  - Shell: every `zse_*` call runs on the `EngineWorker`. Signal fetches coalesce: at most one in flight, plus a follow-up when the doorbell rang meanwhile.
- **No XAML work after `Window.Close`:** every new timer, dispatcher callback, dialog continuation and announcement returns at once when `UiLifetime.IsClosed` and joins `QueueUiWorkForClose`. Every UI test that closes the app asserts exit code 0.
- **Controls never send a value the user didn't pick.**
  - Loading the Signals section, the About box or a high-contrast or culture change sends nothing to the engine or any store.
  - Find signals turns on only from its toggle, the palette or its shortcut.
  - The 1c `settings-untouched` self-test step still passes.
- **Copy (localisation, P5):**
  - Every user-visible string in `app/src/ZeeSDR.App/**` and every user-visible string a Shell view-model produces comes from the help pack: `HelpPack.Text`, `Lines`, `Toolbar` or `Tip`, the `{loc:S}` markup extension, or `TextTemplate.Fill`.
  - Exceptions are numbers, frequencies, user data (bookmark and list names, paths, station names), brand words on the allowlist (`ZeeSDR`, `Zee`, `SDR`, `SDR++`, `RTL-SDR`), and engine text shown verbatim (P6).
  - A sentence with variable parts is one pack template with `{name}` tokens, never `+` or `string.Join` of English pieces.
  - Keys are stable ids, never English (1d ruling D2).
- **Culture (P7):**
  - Text shown to the user formats numbers with `UiFormat.Culture`, which defaults to `CultureInfo.CurrentCulture`.
  - Everything persisted, logged, sent to the engine or the renderer, or exported is culture-invariant.
  - Parsing accepts both `.` and `,` as the decimal separator (1d `FrequencyText` rule).
  - Rules CA1304, CA1305, CA1307, CA1309, CA1310 and CA1311 are errors in all app projects.
- **Accessibility rules (P8), for every new or changed control:**
  - It has a non-empty UIA name from the pack.
  - It is reachable with Tab or arrow keys, and works with Enter or Space.
  - It shows the system focus visual (`UseSystemFocusVisuals` true).
  - It uses theme resources, never hard-coded colours, outside the allowlist in Task 9.
  - Changing status text is a polite live region or raises a notification event.
- **Privacy (4a P4, unchanged):** no pager text, address or recording content is ever in a log line, a crash marker, the About box's "Copy details" text or the notices. Logging changes in Task 12 keep `FileLog`'s callers unchanged.
- **Product rules (§1):**
  - Every new descriptor has `help.short`. Every non-readOnly one also has `detail`, `effect` and `whenToChange` (engine `Lint.*`, shell `SchemaLint`, `HelpCoverage.EveryRowSettingHasFullHelp`).
  - **The Simple setting count stays exactly 10.** Signal Finder settings and `app.signals/*` are advanced. The Signals section and the Find signals toggle are section UI, like Bookmarks.
  - Jargon is explained where it first appears: "noise floor" is "the background hiss level"; "SNR" is "how far the signal stands above the background hiss".
- **Tests (as 4a):**
  - Every test has `[Timeout(ms, CooperativeCancellation = true)]` and passes `TestContext.CancellationToken` to every `Bounded` wait. Shell tests take at most 10 000 ms, Native 60 000 and App 180 000.
  - Waits use real conditions, never fixed sleeps.
  - Native and App assemblies stay `[assembly: DoNotParallelize]`. Tests never play sound.
  - UI tests start with `UiSession.RequireDesktop()`, run at 1024 DIP and pass `--skip-onboarding`.
  - A test that changes `CultureInfo.CurrentCulture` or `CurrentUICulture` restores both in `finally`.
  - No test changes a system-wide setting (high contrast, text size, region): the testing switches of P9 stand in for them.
  - Tests never need hardware, a GPU (WARP), elevation, the network or audio devices.
  - A test named here without listed assertions still needs one assertion that fails if the named behaviour is removed.
- **Build** (from `. scripts/devshell.ps1`, PowerShell 5.1, no `&&`):
  - Native: `cmake --build build/all-x64-<cfg> -j 6`. Tests: `ctest --test-dir build/all-x64-<cfg> -j 2 --output-on-failure [-R <regex>]`.
  - App: `scripts/build-app.ps1 -Configuration <cfg>` and `scripts/test-app.ps1 -Configuration <cfg> [-Filter <expr>]`. `MaxCpuCount` stays 2 in `app/tests/zeesdr.runsettings`.
  - C#: `TreatWarningsAsErrors`, nullable, `latest-recommended`, source-generated JSON only.

### CPU-throttle and workspace notes for implementers (read before every task)
- This machine is shared and both lanes build on it.
  - Native builds use `-j 6`. When both lanes build natively at once, set `$env:ZEESDR_JOBS = 3` in each shell.
  - CTest uses `-j 2`, and `dotnet test` uses `MaxCpuCount` 2.
  - Never run two full app test runs at once, and never run `package.ps1` while the other lane builds. Run your task's filtered tests, and the full suites only at the batch points.
- **Never search the whole disk.** Search and read only inside your worktree (`G:\ZeeSDR-wt\phase5a-native` or `G:\ZeeSDR-wt\phase5a-shell`), with Grep/Glob rooted there.
  - Never scan `C:\`, `G:\` or the user profile.
  - The one exception is Task 3's reads of the vcpkg `downloads` folder and the NuGet runtime-pack folder, and only through the paths `$env:VCPKG_ROOT` and `dotnet nuget locals global-packages --list` give.
- Commits are signed with the owner's key.
- **Local tests are the gate.** CI is unavailable (billing), so record local totals in the handoff. Push only at batch points, if at all: Lane N after Tasks 2 and 4, Lane S after Tasks 9 and 11.
- Known flakes (3a handoff): `UiOnboardingTests.TipShownOnceAcrossRestarts`, `UiPresetTests.CustomShownAfterModeChange`, and keyboard UI tests when another window holds the foreground. The new keyboard tests (Task 8) run with the window brought to the front first and retry focus once before failing.

## Review Focus

1. **The finder on a real, messy band.**
   - Cases:
     - a crowded FM band (30 stations, some 200 kHz apart, one overloading);
     - the RTL-SDR's DC spike at the centre and the filter roll-off at both edges;
     - a retune mid-analysis, a sample-rate change and a File recording with a locked centre;
     - 65 536 bins;
     - a burst signal (a pager) that comes and goes every few seconds;
     - two signals 3 bins apart;
     - a minimised window (no FFT frames).
   - Expected:
     - at most `maxSignals` signals, with ids that stay stable while a signal persists and lists that don't flicker (confirm and hold rules);
     - the centre spike and the edges are never reported;
     - a retune or rate change resets the list;
     - the state says `paused` when no frames arrive;
     - each analysis stays under its CPU budget.
   - Tests: Task 1 `SignalDetector.CentreSpikeIgnored`, `…EdgesIgnored`, `…CrowdedFmBand`, `…ClosePairMergedOrSplit`, `SignalTracker.NoFlickerUnderNoise`, `…BurstHeldThenDropped`, `SignalDetector.Bench65536Bins`; Task 2 `SignalFinder.RetuneResets`, `SignalFinder.PausedWithoutFrames`.
2. **A string that bypasses the pack.**
   - Cases:
     - a XAML literal;
     - a `"Found " + n + " stations"` in code;
     - a dialog built in code with its own button text;
     - a status sentence built from two pack strings joined with " · ";
     - a pack template whose `{token}` the caller doesn't supply;
     - a localised pack that lacks a key.
   - Expected:
     - lint tests fail on the literal and the code assignment;
     - the pseudo-locale audit flags any visible text that isn't exactly one pseudo segment;
     - a missing token fails a test;
     - a missing key falls back to English per key, never to an empty string.
   - Tests: Task 6 `LocalisationLint.XamlHasNoLiteralText`, `…CodeHasNoLiteralUiText`; Task 5 `TextTemplate.MissingTokenThrowsInStrictMode`, `HelpPack.LocalisedPackFallsBackPerKey`; Task 8 self-test `pseudo-audit` via `UiLocalisation.PseudoAuditPasses`.
3. **A user outside New Zealand.**
   - Cases:
     - Windows region German (`,` decimal), French (U+202F grouping) or Turkish (dotted İ);
     - the user types `100,3` or `100.3`;
     - `shell.json`, `bookmarks.json` and presets are saved under de-DE and read back under en-NZ;
     - a CSV export under de-DE;
     - a setting row's number box shows and parses `0,5`.
   - Expected:
     - display uses the culture's decimal separator, and both separators parse;
     - every file round-trips byte-identical whatever the culture;
     - casing never depends on Turkish rules;
     - the CSV keeps its documented invariant format (3a P12).
   - Tests: Task 7 `CultureSafety.FilesRoundTripUnderEveryCulture`, `FrequencyText.CommaCultureRoundTrip`, `UiNumber.ParsesBothSeparators`, `CultureSafety.TurkishCasingNeverUsed`.
4. **A keyboard-only or Narrator user.**
   - Cases:
     - Tab through everything from the toolbar;
     - F6 between regions;
     - the waterfall with no mouse;
     - code-built cards (Decoders, Connections, Recordings, Signals);
     - dialogs (About, Import, bookmark editor, pager notice, LAN warning);
     - the compact toolbar's More menu;
     - a focus trap in the output pane.
   - Expected:
     - every focusable element has a real name (not its class or automation id);
     - Tab never traps and reaches every required control;
     - F6 cycles the five regions;
     - Esc closes dialogs and focus returns to the opener;
     - Find signals and next/previous signal work from the keyboard and are announced.
   - Tests: Task 8 `UiAccessibility.EveryFocusableElementHasAName`, `…TabReachesRequiredControls`, `…F6CyclesRegions`, `…DialogsCloseWithEscapeAndReturnFocus`; Task 11 `UiSignals.KeyboardNextSignalAnnounces`.
5. **The log when things go wrong.**
   - Cases:
     - a module logging in a tight loop for an hour, then a crash;
     - an unhandled exception on a thread-pool thread;
     - the process killed from Task Manager;
     - a read-only or missing log folder, or a full disk;
     - midnight passing;
     - two days of 64 MiB each.
   - Expected:
     - the crash line is on disk even after the info cap;
     - the next launch says once that the last session ended unexpectedly, with Open log folder;
     - total log size stays under 64 MiB and 7 days;
     - logging never throws or blocks the UI;
     - no message content is logged.
   - Tests: Task 12 `FileLog.ErrorsWrittenPastInfoCap`, `FileLog.RollsToNewPartAtSizeLimit`, `FileLog.PrunesToTotalBudget`, `SessionMarker.UncleanExitDetectedOnce`, `App.UnhandledThreadPoolExceptionLogged` (App test), `FileLog.ReadOnlyFolderNeverThrows`.

## Planner's calls (decisions made without asking; cost if wrong in brackets)

- **P1. Split, lanes and merge points.**
  - 5a runs in two worktrees created from the `phase4a-shell` tip once the 4a engine second-review fixes have merged into it:
    - `G:\ZeeSDR-wt\phase5a-native` (branch `phase5a-native`, Lane N);
    - `G:\ZeeSDR-wt\phase5a-shell` (branch `phase5a-shell`, Lane S).
  - Merge points, each a merge of `phase5a-native` into `phase5a-shell`. Lane N never merges Lane S.
    - **M1** after Task 2 (Signal Finder module), before the integration steps of Task 11.
    - **M2** after Tasks 3 and 4 (notices, source offer), before Task 12's packaged checks and Task 13.
  - At the end, `phase5a-shell` holds everything. The owner decides when it merges to `main`.
  - 5a doesn't depend on 3c or 4b and can run before either, because it changes no ABI (P3).
  - [A merge conflict: the ownership rule keeps them to `scripts/package.ps1`, which only Lane N edits.]
- **P2. 5a vs 5b.**
  - **5a** covers the owner's four highest-value items: accessibility, localisation readiness, signal detection, and release hygiene without a certificate.
  - **5b** covers the rest:
    - the 3D view, which needs a renderer ABI;
    - ARM64, which the owner can't test;
    - signing, MSIX and winget, which are blocked (P12);
    - opt-in Discord presence;
    - the renderer-side follow-ups that need an ABI after 3c's: signal outlines, hover hints drawn, and a full high-contrast renderer theme;
    - an engine message catalog;
    - the first real translation.
  - Signal detection stays in 5a although the roadmap lists it with the 3D view. It is the most visible beginner feature of the phase, and it needs no ABI.
  - [If the owner wants the 3D view sooner, it becomes 5b's first task.]
- **P3. No ABI change; how each feature avoids one.**
  - **Signal markers:** the renderer v2 bookmark chips. A chip draws a line in the spectrum and a labelled chip on the waterfall, with its own colour and priority.
    - The shell already sends an optional `hint`, which v2 ignores. Signal chips send the guessed mode and width as that hint, so 3c's hover card (renderer ABI 3) shows it with no shell change.
    - True carrier outlines (§7.4) wait for a renderer ABI after 3c's (5b).
  - **Click-to-tune:** the renderer already sends `ZSR_REQ_TUNE` with the clicked frequency. `RendererHost` passes it through a shell `SnapTune` function, which moves it to the centre of a detected signal under the click.
  - **High contrast:** the shell maps it to the existing `zsr_display_settings`:
    - the theme is picked from the high-contrast background's luminance;
    - the Grayscale palette;
    - glow, bloom, vignette, fill and persistence turned off;
    - chip colours from the system's high-contrast colours.
    - VFO accent colours and renderer text colours stay the renderer's (5b).
  - **Signals data:** the Signal Finder's `signals` method over `zse_call` and its `seq` telemetry doorbell.
  - [The waterfall in high contrast is readable but not fully system-coloured until 5b; the owner checks it in the manual batch.]
- **P4. Signal detection lives in the engine, as a module.**
  - The engine owns the FFT frames (the scanner already searches them), so detection works whatever the zoom and pan, can be tested with CTest, and feeds an accessible list.
  - The pure library `engine/zeesdr/detect/` holds the floor, peak, average and track logic. The scanner's `noiseFloor` and `expectedNoisePeak` move there, and `scan_logic.h` includes them, so the two never diverge.
  - The module is ZeeSDR's own, in the new folder `engine/zeesdr_modules/signal_finder/`. ZeeSDR-own modules live in `engine/zeesdr_modules/`, which upstream sync never touches (recorded in `docs/upstream-sync.md`).
  - Owner `Signal Finder`, bundled instance "Signal Finder", disabled by default. It is not in `kDecoderModules`, so its on/off state persists across launches like any module. It is cheap, and a user who turned it on expects it to stay on.
  - [A detector in the renderer would follow the view and be faster to draw, but couldn't feed the shell without an ABI.]
- **P5. Localisation is a help-pack matter, not `.resw`.**
  - The 1d decision (P2 there) stands: copy lives in `help.<culture>.json`, embedded in `ZeeSDR.Shell`. Spec §6.1 says `.resw`; that is recorded as a spec issue.
  - **Loading:** `HelpPack.ForCulture(CultureInfo)` loads the most specific embedded pack (`de-AT` → `de` → `en-US`) and merges it key by key over English. A localised pack may be partial.
  - **XAML:** text comes from `{loc:S Key=…}` (a WinUI `MarkupExtension`).
  - **Templates:** `TextTemplate.Fill(template, (name, value)…)` replaces `{name}` tokens. In strict mode (tests, and Debug builds with `--self-test`) a missing or unused token throws.
  - **No translations ship in 5a.** `en-US` is the only real pack. Pseudo-locale `qps-ploc` is generated at runtime, never shipped as a file.
  - **Descriptor help:** app schemas (`AppDisplaySchema` and friends) and engine descriptors keep English defaults in code, as spec §6.1 says ("the engine ships English defaults"). The pack's existing `settings` override map is their translation path. `HelpResolver` applies the pseudo transform to them too.
  - [Translators get one JSON file plus the override map; nothing needs recompiling but the embed.]
- **P6. Engine sentences stay English in 5a.**
  - These are refusal sentences (`zse_last_error`), module `status` and `notice` telemetry, and `lastStop`. They are shown verbatim.
  - The pseudo audit allowlists their surfaces by automation id: setting-row error text, decoder card status, Connections notice and recorder stop notice.
  - 5b adds stable message ids so the shell can look them up in the pack.
  - [A translated UI would show some English sentences until 5b.]
- **P7. Culture rules.**
  - Display follows the user's Windows region (`CultureInfo.CurrentCulture`). Only its decimal separator is taken, and only `.` or `,` (anything else gives `.`). Digit grouping stays ZeeSDR's: the toolbar's spaces (`100.300 000 MHz`, or `100,300 000 MHz` with a comma culture) and none elsewhere.
  - Parsing keeps the 1d rule: `.` is always a decimal point; `,` is a decimal point when it is the only separator, otherwise a thousands separator. So `100,3` and `100.3` both mean 100.3 MHz everywhere.
  - Files, JSON, logs, the clipboard's "Copy address" and "Copy details", CSV and engine/renderer calls stay invariant. The CSV keeps comma separators and `.` decimals (3a P12) and says so in its help.
  - The app's UI language follows `CultureInfo.CurrentUICulture` (Windows display language) with English fallback. There is no in-app language picker until a translation exists.
  - [A German user sees `100,300 000 MHz`; a test pins it.]
- **P8. Accessibility baseline (what "done" means in 5a).**
  - **Names:** every focusable element's UIA name is non-empty, comes from the pack, and is not its automation id or a class name. Icon-only buttons get a name and a tooltip with the same text.
  - **Landmarks and headings:** the five regions carry landmarks:
    - toolbar: `LandmarkType` Navigation, localized "Toolbar";
    - side panel: Custom, "Settings";
    - waterfall: Main;
    - output pane: Custom, "Decoder output";
    - status bar: Custom, "Status".
    - Section headers are `HeadingLevel` 2, and dialog titles level 1.
  - **Keyboard:**
    - **F6** and **Shift+F6** cycle the regions.
    - Access keys (Alt) on the toolbar come from the pack: `accessKeys.start` "S", `.frequency` "F", `.mode` "M", `.preset` "P", `.tier` "T", `.search` "K", `.panel` "B", `.signals` "G".
    - Esc closes every dialog and flyout, and focus returns to the control that opened it.
    - Global shortcuts: **Ctrl+Shift+F** turns Find signals on or off; **Ctrl+]** goes to the next signal above the tuned frequency and **Ctrl+[** to the one below. They are listed in the palette and in the ⓘ help of the Signals section.
    - Existing shortcuts are unchanged (Ctrl+K, Ctrl+L, F5, Ctrl+R, Ctrl+B, Ctrl+Shift+S).
  - **The waterfall** gets a UIA peer:
    - ControlType Custom, localized control type "waterfall";
    - name from `waterfall.a11yName`: "Waterfall, {centre} in the middle, {span} wide";
    - help text listing its keys from `waterfall.a11yKeys`;
    - `ItemStatus` "{n} signals found" while Find signals is on.
  - **High contrast:**
    - every brand brush is defined in each theme dictionary (Default, Light, HighContrast), and the HighContrast values reference only `SystemColor*` resources;
    - XAML uses `ThemeResource` for them;
    - the About wordmark uses the system text colour;
    - the renderer mapping is P3.
  - **Text scaling:** layouts tolerate 200% text: no fixed widths on text containers, wrapping instead of trimming except where a tooltip shows the full text, and dialogs `MaxWidth` rather than `Width`.
  - **Focus visuals:** `Application.FocusVisualKind = HighVisibility`. No focusable element turns system focus visuals off. Code-built clickable rows are Buttons (or ListView items), never Borders with `Tapped`.
  - **Reduce motion:** when Windows animations are off (`UISettings.AnimationsEnabled`), view changes the shell asks for are sent with `animate = 0`, and the shell's own transitions are skipped. Renderer drag inertia is unchanged (5b).
  - [Real Narrator, real high-contrast themes and real 200% text are checked by the owner (manual batch); automation covers the rules.]
- **P9. Testing switches** (parsed in `CommandLine`, accepted in every build, undocumented in `--help`):
  - `--ui-language <tag>`: `en-US`, `qps-ploc`, or any embedded pack. It sets the culture used for packs only.
  - `--text-scale <1.0–2.25>`: scales the WinUI theme font-size resources and the app's `Zs*FontSize` resources. It stands in for Windows "Text size", which tests may not change.
  - `--high-contrast-test`: applies P3's renderer mapping and the `HighContrast` brand dictionary as if Windows high contrast were on. It stands in for the system setting.
  - `--culture <tag>`: sets `CultureInfo.CurrentCulture` for the process (number display).
  - `--self-test-steps <a,b,…>`: runs only the named self-test steps, plus `startup` and `waterfall-attached`.
  - [`--text-scale` scales fonts, not the system's other text-size effects; the owner's manual check covers the real setting.]
- **P10. Pseudo-locale (`qps-ploc`).**
  - `PseudoLocale.Transform(s)` works as follows:
    - it maps `a e i o u A E I O U c n y s z` to accented forms (`á é í ó ú Á É Í Ó Ú ç ñ ý š ž`);
    - it keeps `{tokens}`, `\n`, URLs (`https?://…` up to whitespace) and the brand allowlist words unchanged;
    - it pads with `·` to 140% of the length, at least 2 more characters;
    - it wraps the result in `［` … `］` (U+FF3B / U+FF3D).
  - The **pseudo audit** (self-test step `pseudo-audit`, only with `--ui-language qps-ploc`) checks every visible `TextBlock`, `RichTextBlock` run, button content, header, placeholder and tooltip containing a letter. Each must be one pseudo segment: after trimming it starts with `［`, ends with `］`, and contains exactly one `［`. Exceptions are elements whose automation id is on the P6 list or the user-data list (bookmark names, station label, frequency texts, paths, list names).
    - Two segments in one element means concatenation.
    - No segment means a hard-coded string.
  - The **layout audit** (`layout-audit`) runs with `--text-scale 2` and with `qps-ploc`. It fails on any visible `TextBlock` with `IsTextTrimmed` that has no tooltip, and on any button whose content's desired width exceeds its actual width.
  - [Allowlists are files in the test project, so additions are reviewed.]
- **P11. Release hygiene: the GPL source offer and the source zips.**
  - The repository is private, so recipients can't fetch the source from GitHub. GPLv3 §6(d) is met by offering the Corresponding Source **from the same place, at no charge**.
  - Every `package.ps1` run builds, next to the installer and the portable zip:
    - `ZeeSDR-<ver>-source.zip`: `git archive` of the exact commit, including the vendored SDR++ tree, the `engine/vcpkg-ports` overlays and every build script, plus `COMMIT.txt`;
    - `ZeeSDR-<ver>-third-party-source.zip`: the vcpkg download archives used by the Release build, everything in `$env:VCPKG_ROOT\downloads` except its `tools\` folder, with `SOURCES-MANIFEST.txt` listing each archive and its SHA-256.
  - `SOURCE.txt` (generated per version, in the app folder and shown by the installer's information page) states:
    - that ZeeSDR is GPLv3;
    - that the complete source code for exactly this version (commit `{commit}`) is in the two zip files named, available from the same place as the installer at no charge for at least three years;
    - that whoever passes ZeeSDR on must pass on the source the same way.
  - **Owner action:** hand out or publish the two source zips with every installer. The handoff says so. A dirty tree is refused unless `-AllowDirty`, which marks the version `-dirty` everywhere.
  - The MIT-licensed runtime parts (.NET runtime, Windows App SDK) aren't in the zips. Their exact versions and source locations are in the notices. This is common practice; it is recorded for the owner.
  - [If the owner later makes the repository public, `SOURCE.txt` can point at the release tag instead; the zips stay.]
- **P12. Signing, MSIX, winget (5b, blocked).**
  - **Signing and MSIX need a certificate,** and an MSIX package can't be installed normally unsigned. Both are blocked until the owner has one. Azure Trusted Signing needs a paid subscription and identity validation.
  - **winget:**
    - The `winget-pkgs` repository needs a **publicly downloadable HTTPS installer URL** and validates installers automatically (Defender/SmartScreen reputation checks and possible manual review). A private repository's release assets aren't publicly downloadable, so winget is blocked while the repository is private.
    - Microsoft's documentation found during planning doesn't say plainly whether unsigned installers are accepted. Many unsigned packages exist in the repository, but this is unconfirmed; 5b checks the current `winget-pkgs` policy first.
    - **SmartScreen:** the unsigned installer gets the "Windows protected your PC" prompt when downloaded with a browser until it builds reputation. Installing through winget skips the browser's mark-of-the-web prompt but still relies on the manifest hash and on validation.
  - 5a does the certificate-free groundwork: a stable `AppId`, silent install switches checked (`/VERYSILENT /SUPPRESSMSGBOXES /NORESTART` work: Task 4 test), and a SHA-256 file per artifact. A winget manifest can then be written the day the installer has a public URL.
  - [None for 5a.]
- **P13. Crash-safe logging** (Task 12) keeps `FileLog`'s API and changes its limits:
  - Parts of at most 8 MiB, with up to 4 parts a day (`zeesdr-YYYYMMDD.log`, `-2`, `-3`, `-4`).
  - After the fourth part fills, only WARN and ERROR lines are written, into a 1 MiB reserve, then the one closing line.
  - The newest 7 days are kept and at most 64 MiB in total. The oldest parts are deleted first, never the file in use.
  - ERROR lines are flushed to disk (`Flush(true)`).
  - A session marker `logs\session.running` holds the PID and start time. It is written at startup and deleted at the end of a clean `ShutdownAsync`. Found at the next start with that PID not running, it logs a WARN and shows the notification `log.uncleanExit` once, with "Open log folder".
  - `AppDomain.CurrentDomain.UnhandledException` and `TaskScheduler.UnobservedTaskException` are logged. Behaviour isn't changed: unobserved tasks are logged, not marked observed.
  - **No crash dumps:** a minidump can hold pager text from memory (4a P4). WER LocalDumps is not configured.
  - [Without dumps, a native crash leaves only the last log lines; the owner's bug reports rely on "Copy details" plus the log.]
- **P14. About box v2.**
  - It shows:
    - the version and build, "Version 0.5.0 (build 1a2b3c4d5e6f)" from `InformationalVersion` = `<semver>+<12-hex commit>`, with "development build" when there is no commit;
    - the licence summary;
    - the SDR++ credit (§10);
    - **Open source licences** (opens `<exe>\THIRD-PARTY-NOTICES.txt` with the default text editor through `LaunchRules`-style checks);
    - **Get the source code** (opens `<exe>\SOURCE.txt`);
    - **Open log folder**;
    - **Copy details**.
  - "Copy details" is invariant text: ZeeSDR version and commit, engine and renderer ABI, Windows version and build, architecture, UI language and culture, and whether the session was the self-test. It never includes paths with the user name: the log folder is written `%LOCALAPPDATA%\ZeeSDR\logs`.
  - [None.]
- **P15. Signal detector parameters** (pinned; [HW] item 6 tunes the threshold):
  - **Analysis:** every 250 ms. Each new frame since the last analysis updates a dB exponential average (α 0.3). The averager resets when the bin count, centre or sample rate changes.
  - **Local floor:**
    - the bins are split into 32 equal segments, and each segment's floor is its 20th percentile (`noiseFloor`);
    - the floor at a bin is linearly interpolated between segment centres;
    - the reported `noiseFloorDb` is the median of the segment floors.
  - **Threshold:** a bin is above when it reaches floor + `thresholdDb` (default 8 dB; range 3–30).
  - **Ignored bins:** the outer 2% at each edge, and ±3 bins around the centre while `ignoreCentreSpike` (default on).
  - **Regions:** runs of above bins. Gaps of at most 3 bins merge, and a region needs at least 2 bins.
    - Centre: the linear-power centroid of the region.
    - Bandwidth: the region width (bins × bin Hz).
    - Peak: the maximum dB. SNR: peak minus the local floor at the peak.
  - **Tracking:**
    - a detection matches a tracked signal when the centres differ by at most max(either bandwidth / 2, 2 bins);
    - a new signal is published after 3 consecutive analyses (about 0.75 s);
    - a signal unseen for `holdMs` (default 3000) is dropped, and in between it is published with `active: false`;
    - at most `maxSignals` (default 32, range 1–64) are published, the strongest SNR first;
    - ids increase and are never reused within a session;
    - the published list "changes", ringing the doorbell, when a signal is added or removed, flips `active`, moves its centre by more than one bin, or changes its bandwidth by more than 25%.
  - **Reset:** a centre or sample-rate change empties the list at once (doorbell rung).
  - **Paused:** no new frame for 1 s while the source runs puts the state at `paused` (for example while minimised).
  - [Threshold and confirm counts are guesses until [HW] item 6.]
- **P16. The signals UI.**
  - **Find signals:**
    - a toggle in the waterfall's top-right corner (`SignalsToggle`) and in the Signals section header;
    - the palette items "Find signals", "Stop finding signals", "Next signal" and "Previous signal";
    - Ctrl+Shift+F.
  - **The Signals section** (a side-panel section like Bookmarks, after it; shown in Simple and Advanced; collapsed by default):
    - empty and off state: one sentence and the toggle;
    - on: a list of rows, nearest to the tuned frequency first. Each row reads "{freq} · {strength} · about {width} wide · {guess}" (the template `signals.row`), followed by **Tune** and **Bookmark** buttons;
    - a row's name comes from the station matcher when the signal is on a bookmark ("Channel 16 (Marine VHF)"), else from the band plan's band name, else nothing.
  - **Strength words:** weak below 12 dB SNR, medium 12–25, strong 25 and above.
  - **Guessed mode** (`ModeGuess`, first match wins; the copy is in the pack):
    1. bandwidth ≥ 120 kHz inside 76–108 MHz → `signals.guess.wfm` "likely FM broadcast radio";
    2. 108–137 MHz with bandwidth 3–12 kHz → `signals.guess.airband` "likely aircraft voice (AM)";
    3. bandwidth 6–16 kHz → `signals.guess.nfm` "likely FM voice (NFM)";
    4. bandwidth 1.5–4 kHz → `signals.guess.ssb` "possibly single-sideband voice or data";
    5. bandwidth below 1 kHz → `signals.guess.carrier` "a narrow carrier or Morse code";
    6. bandwidth 16–120 kHz → `signals.guess.data` "probably a digital or data signal";
    7. otherwise none.
  - **Tune** moves the selected VFO to the signal's centre with `TuneVfoAsync`. It never changes mode or bandwidth: the preset or the user decides those.
  - **Bookmark** opens the 3a bookmark editor prefilled with the frequency and the guessed mode's name.
  - **Waterfall chips:**
    - one per published signal unless a shown bookmark is within that bookmark's station-matcher tolerance;
    - name `FrequencyText.Short(hz)`;
    - colour Magenta `#F472B6`, or `#F472B680` while inactive; system Highlight in high contrast;
    - priority 2 while active, 1 while inactive;
    - hint "{guess} · about {width} wide";
    - pushed through the existing bookmark push (at most 4 a second) after the bookmark chips.
  - **Snap:** while `app.signals/snapClicks` (advanced, default on) is set, a click within max(bandwidth / 2, 1 kHz) of a published signal tunes to its centre.
  - **Next/previous:** the nearest signal more than 1 kHz above (or below) the selected VFO's frequency. At the end of the list it announces `signals.noneAbove` or `signals.noneBelow` and changes nothing.
  - **Announcements:**
    - each Tune, Next and Previous raises a UIA notification on the waterfall peer: `signals.announce` "{freq}, {strength}, about {width} wide. {guess}", or `signals.announceNamed` with "{name}";
    - a count change is a polite live region on the section header ("{n} signals"), at most once every 5 s.
  - **Settings:** `app.signals/showOnWaterfall` (advanced, default on) hides the chips but keeps the list.
  - [Guess rules are heuristics; the copy says "likely" and "possibly" for that reason.]
- **P17. Third-party notices.** `licenses/third-party.json` is the curated list, one entry per component:
  - fields: `name`, `version`, `spdx` (licence), `homepage`, `source` (URL of the exact version), `kind` (`vcpkg` | `nuget` | `vendored` | `runtime`), `files` (globs of shipped files it covers), `text` (a path under `licenses/texts/`, or `"vcpkg"` to take `vcpkg_installed/x64-windows/share/<port>/copyright` from the build);
  - **coverage check:** `scripts/check-notices.ps1` fails when:
    - a vcpkg dependency (from both manifests and, when a build exists, the installed status file, which adds transitive ports such as libusb) has no entry;
    - a non-test NuGet package referenced by `app/src/**` has no entry;
    - a vendored tree (`engine/sdrpp`) has no entry;
    - after packaging, a shipped `*.dll` or `*.exe` matches no entry's `files` and isn't ZeeSDR's own (`ZeeSDR*`, `zeesdr*`, `modules\*.dll` built from this repo);
  - **generation:** `scripts/make-notices.ps1 -Stage <dir>` writes `THIRD-PARTY-NOTICES.txt`: ZeeSDR's own notice and the source-offer sentence, then each component with name, version, licence, homepage, source and full licence text;
  - entries for the .NET runtime include the runtime pack's own `LICENSE.TXT` and `THIRD-PARTY-NOTICES.TXT`. The Windows App SDK runtime gets its licence. The VC++ runtime is redistributed under the Visual Studio redistribution terms, stated as such;
  - [A vcpkg port without a copyright file fails the build until a committed text is added.]

## Spec issues found (for the owner)

- §6.1 says help lives in `.resw`; ZeeSDR keeps the JSON help pack chosen in 1d (P5).
- §7.4 "outline detected carriers; hover shows estimated bandwidth": 5a shows chips, a spectrum line and a list. Outlines, and drawing the hover hint, need a renderer ABI after 3c's (P3).
- §3 "strictly sequential": 5a runs two lanes, as 3a–4a did on the owner's instruction.
- §9 item 5 "code signing + MSIX, winget/Store listing": blocked without a certificate and a public download URL (P12). ARM64 and the 3D view are in 5b.
- §3 "all ZeeSDR source is published": the repository is private. The source zips beside every installer meet GPLv3 §6(d) only if they are handed out with it (P11).

## Hooks for 5b

- Signal chips already carry a `hint`. Renderer ABI 3's hover card shows it, and a later renderer ABI can outline carriers from the same signal list.
- The `signals` method can feed the scanner (a "Scan these signals" list) and a future "record when a signal appears" rule.
- `HelpPack.ForCulture` plus the pseudo audit are ready for a first translation. Engine message ids (P6) are the missing piece.
- The source zips, SHA-256 files and silent-install check are the inputs of a winget manifest.

---

## Shared contracts (written now so both lanes can code against them)

### Signal Finder (engine ↔ shell; JSON over `zse_call` and telemetry)

Owner **`Signal Finder`**, module `signal_finder`, bundled instance "Signal Finder", `enabledByDefault = false`. All settings are `Tier::Advanced`, group `"Signal finder"`.

| key | type | values / range | default | notes |
|---|---|---|---|---|
| `thresholdDb` | float | 3–30 | 8 | "How far above the background hiss a signal must rise to be marked" |
| `holdMs` | int | 0–30 000 | 3000 | how long a signal that stopped stays listed (faded) |
| `maxSignals` | int | 1–64 | 32 | |
| `ignoreCentreSpike` | bool | | true | the RTL-SDR's spike at the centre frequency |
| `state` | string | readOnly: `off`, `waiting`, `finding`, `paused` | | `waiting` = enabled, source stopped |
| `count` | int | readOnly | | published signals |
| `noiseFloorDb` | float | readOnly | | median of segment floors, dBFS |
| `seq` | int | readOnly | | the doorbell: +1 when the published list changes (throttled publish, final value never lost) |

Methods:
- `signals {}` →
  ```json
  {"seq": 17, "centerHz": 100000000, "sampleRate": 2400000, "noiseFloorDb": -92.5,
   "signals": [{"id": 4, "hz": 100200000, "bandwidthHz": 175000, "peakDb": -41.2, "snrDb": 51.3,
                "active": true, "ageMs": 5250}]}
  ```
  - Signals are sorted by `hz`, at most 64.
  - `noiseFloorDb` is `null` when no frame has been analysed.
  - With the instance disabled the method returns `{"seq": <last>, "signals": []}` and `ZSE_OK`.
- `_test {}` (only under `ZEESDR_TESTING`) → `{"runningBlocks": n, "threads": n}`.

### Engine C++ (`engine/zeesdr/detect/`, namespace `zeesdr::detect`, exported with `ZEESDR_API`; Task 1)

```cpp
float noiseFloor(std::span<const float> binsDb);                 // moved from scan_logic.h, unchanged behaviour
float expectedNoisePeak(float floorDb, size_t bins);              // moved from scan_logic.h
struct DetectorParams { float thresholdDb = 8; int segments = 32; double edgeFraction = 0.02;
                        int centreGuardBins = 3; bool ignoreCentreSpike = true; int mergeGapBins = 3; int minBins = 2; };
struct Peak { double hz; double bandwidthHz; float peakDb; float snrDb; };
std::vector<float> localFloor(std::span<const float> binsDb, int segments);
std::vector<Peak> findPeaks(std::span<const float> binsDb, double centerHz, double sampleRate, const DetectorParams& p);
class Averager { public: void reset(); void add(std::span<const float> binsDb, double centerHz, double sampleRate, float alpha);
                 std::span<const float> value() const; bool empty() const; };   // resets itself on a bin-count/centre/rate change
struct Tracked { uint32_t id; Peak peak; bool active; int64_t firstMs; int64_t lastMs; };
class Tracker { public:
    void reset();
    bool update(const std::vector<Peak>& found, int64_t nowMs, int holdMs, int maxSignals, double binHz); // true = list changed
    std::vector<Tracked> published() const; };                                                            // sorted by hz
```

### Shell (C#; Tasks 5–7, 10–12)

```csharp
namespace ZeeSDR.Shell.Help;
public sealed class HelpPack { public static HelpPack ForCulture(CultureInfo ui);            // fallback chain, per-key merge
                               public static HelpPack Current { get; }                       // set once at startup
                               public HelpPack Pseudo(); }                                    // the qps-ploc transform of this pack
public static class TextTemplate { public static string Fill(string template, params (string Name, string Value)[] args);
                                   public static bool Strict { get; set; }                   // missing/unused token throws
                                   public static IReadOnlySet<string> Tokens(string template); }
public static class PseudoLocale { public const string Tag = "qps-ploc"; public static string Transform(string s); }

namespace ZeeSDR.Shell.Text;
public static class UiFormat { public static CultureInfo Culture { get; set; }              // default CurrentCulture
                               public static char DecimalSeparator { get; } }                // '.' or ','
public static class UiNumber { public static string Format(double v, int decimals);
                               public static bool TryParse(string s, out double v); }        // both separators
// FrequencyText gains: Toolbar(double hz, IFormatProvider p), Short(double hz, IFormatProvider p); the old overloads
// stay invariant (logs, files).

namespace ZeeSDR.Shell.Signals;
public sealed record DetectedSignal(uint Id, double Hz, double BandwidthHz, float PeakDb, float SnrDb, bool Active, long AgeMs);
public sealed record SignalSnapshot(long Seq, double CenterHz, double SampleRate, float? NoiseFloorDb,
                                    IReadOnlyList<DetectedSignal> Signals);
public static class SignalProtocol { public const string Owner = "Signal Finder";
    public static bool TryParse(string json, out SignalSnapshot snapshot, out int dropped); } // re-validates every field
public enum SignalStrength { Weak, Medium, Strong }
public static class ModeGuess { public static string? Key(double hz, double bandwidthHz); }  // a signals.guess.* key or null
public sealed class SignalFinderClient : IDisposable { public event Action<SignalSnapshot>? Updated;
    public bool IsEnabled { get; } public Task<EngineResult> SetEnabledAsync(bool on); }
public sealed partial class SignalsViewModel : ObservableObject {
    public ObservableCollection<SignalItemViewModel> Items { get; } public bool IsOn { get; }
    public IAsyncRelayCommand ToggleCommand { get; } public IAsyncRelayCommand<SignalItemViewModel> TuneCommand { get; }
    public IAsyncRelayCommand NextCommand { get; } public IAsyncRelayCommand PreviousCommand { get; }
    public IRelayCommand<SignalItemViewModel> BookmarkCommand { get; }
    public double SnapHz(double clickedHz);
    public IReadOnlyList<WaterfallBookmark> Chips(IReadOnlyList<WaterfallBookmark> shownBookmarks);
    public event Action<string>? Announce; }
public sealed record AppVersion(string SemVer, string? Commit) { public static AppVersion Parse(string informational); }
// Storage: FileLog keeps Info/Warn/Error; gains MaxBytesPerPart (8 MiB), MaxPartsPerDay (4), ReserveBytes (1 MiB),
// MaxTotalBytes (64 MiB). SessionMarker { static SessionMarker Begin(string logsDir, Func<int,bool> isRunning);
// bool PreviousEndedUnexpectedly; DateTimeOffset? PreviousStart; void EndCleanly(); }
```

### Files Lane N produces for Lane S (M2)

- In the app folder (portable and installed): `THIRD-PARTY-NOTICES.txt`, `SOURCE.txt` (UTF-8 with BOM, CRLF), `LICENSE.txt` (exists).
- `InformationalVersion` = `<semver>+<12 lowercase hex>` in packaged builds. Dev builds may have no `+`.
- Next to the installer: `ZeeSDR-<ver>-source.zip`, `ZeeSDR-<ver>-third-party-source.zip`, and a `.sha256` file per artifact (`<hex>  <file name>`).

## File Structure

```
Lane N
engine/zeesdr/detect/{noise.h,signal_detector.h,signal_detector.cpp}                        CREATE (T1)
engine/sdrpp/misc_modules/scanner/src/scan_logic.h                                          MODIFY (T1: include detect/noise.h)
engine/zeesdr/CMakeLists.txt  engine/tests/CMakeLists.txt                                    MODIFY (T1, T2)
engine/tests/{test_signal_detector.cpp,test_signal_finder.cpp}                               CREATE (T1, T2)
engine/tests/support/spectrum_synth.h                                                        CREATE (T1: synthetic dB spectra)
engine/zeesdr_modules/signal_finder/{CMakeLists.txt,src/main.cpp}                            CREATE (T2)
engine/CMakeLists.txt  engine/zeesdr/engine.cpp                                              MODIFY (T2: option, zeesdr_module, bundled row)
engine/tests/test_engine_init.cpp                                                            MODIFY (T2)
docs/module-porting.md  docs/upstream-sync.md                                                MODIFY (T2: zeesdr_modules rule)
licenses/third-party.json  licenses/texts/*.txt                                              CREATE (T3)
scripts/{check-notices.ps1,make-notices.ps1}                                                 CREATE (T3)
scripts/package-source.ps1  installer/{SOURCE.template.txt,before-install.txt}               CREATE (T4)
scripts/package.ps1  installer/zeesdr.iss  .github/workflows/release.yml                     MODIFY (T3, T4)

Lane S
app/src/ZeeSDR.Shell/
   Help/ HelpPack.cs TextTemplate.cs PseudoLocale.cs HelpResolver.cs HelpKeys.cs help.en-US.json (T5, T6, T10, T12)
   Text/ UiFormat.cs UiNumber.cs FrequencyText.cs ValueText.cs (T7)
   Signals/ SignalModels.cs SignalProtocol.cs SignalFinderClient.cs ModeGuess.cs (T10)
   ViewModels/ SignalsViewModel.cs SignalItemViewModel.cs MainViewModel.cs PaletteViewModel.cs (T10)
   Settings/ AppSignalsSchema.cs SectionMapper.cs (T10)   Palette/PaletteProvider.cs (T10)
   Waterfall/ HighContrastDisplay.cs (T9)   Storage/ FileLog.cs SessionMarker.cs (T12)   AppVersion.cs (T12)
app/src/ZeeSDR.Native/Render/RendererHost.cs (T10: SnapTune)
app/src/ZeeSDR.App/
   Localization/ S.cs (T6)   CommandLine.cs App.xaml.cs Program.cs (T5, T9, T12)
   every Views/*.xaml(.cs), Controls/*.xaml(.cs), MainWindow.xaml(.cs) (T6 strings; T8 names, landmarks, keys)
   Accessibility/ RegionNavigator.cs WaterfallAutomationPeer.cs Announcer.cs (T8)
   Themes/Brand.xaml (T9)   Services/ TextScale.cs ContrastWatcher.cs (T9)
   Views/ SignalsSection.cs (T11)  Controls/WaterfallView.xaml(.cs) (T8, T11)  Views/AboutDialog.xaml(.cs) (T12)
   SelfTest/SelfTestRunner.cs SelfTest/A11yAudit.cs SelfTest/PseudoAudit.cs SelfTest/LayoutAudit.cs (T8, T9, T11)
app/.editorconfig (T7: CA13xx errors)
app/tests/ZeeSDR.Shell.Tests/ HelpPackTests.cs TextTemplateTests.cs PseudoLocaleTests.cs (T5) LocalisationLintTests.cs (T6)
   CultureSafetyTests.cs UiNumberTests.cs FrequencyTextTests.cs (T7) HighContrastDisplayTests.cs BrandThemeTests.cs (T9)
   SignalProtocolTests.cs ModeGuessTests.cs SignalsViewModelTests.cs (T10) FileLogTests.cs SessionMarkerTests.cs
   AppVersionTests.cs (T12) Fakes/FakeEngine.cs (T10) Fixtures/l10n-allowlist.txt Fixtures/pseudo-audit-allowlist.txt (T6, T8)
app/tests/ZeeSDR.App.Tests/ UiAccessibilityTests.cs UiLocalisationTests.cs (T8) UiHighContrastTests.cs (T9)
   UiSignalsTests.cs (T11) UiAboutTests.cs AppLoggingTests.cs (T12) CommandLineTests.cs SelfTestTests.cs UiSession.cs (modify: ExpandAllSections, ClickWaterfallAtHz)
README.md docs/INSTALL.md docs/superpowers/phase5a-handoff.md docs/superpowers/plans/ROADMAP.md (T13)
```

---

## Run order and lanes

`[engine]` and `[packaging]` tasks are Lane N (worktree `phase5a-native`). `[shell]` (C#, no WinUI) and `[app]` (WinUI) tasks are Lane S (worktree `phase5a-shell`). Within a lane, run tasks in the order listed.

| # | Lane | Task | Depends on |
|---|---|---|---|
| 1 | N [engine] | Signal detector library (pure); the scanner shares its noise helpers | — |
| 2 | N [engine] | Signal Finder module (ZeeSDR-own, off by default) → **M1** | 1 |
| 3 | N [packaging] | Third-party notices: manifest, texts, coverage check, generator | — (after 2 in the lane) |
| 4 | N [packaging] | GPL source offer, source zips, commit-stamped version, installer page → **M2** | 3 |
| 5 | S [shell] | Localisation core: culture packs, templates, pseudo-locale, testing switches | — |
| 6 | S [app] | Every literal into the pack: `{loc:S}`, templates for joined sentences, lint tests | 5 |
| 7 | S [shell] | Culture-safe numbers: `UiFormat`, frequency and value display, number boxes, CA rules | 5 |
| 8 | S [app] | Accessibility I: names, landmarks, headings, F6, access keys, waterfall peer, dialogs; UIA audits; pseudo audit | 6, 7 |
| 9 | S [app] | Accessibility II: high contrast, 200% text, focus visuals, reduced motion; layout audit | 8 |
| 10 | S [shell] | Signals: protocol, client, view-model, mode guess, chips, snap, palette | 5, 7 (contract; FakeEngine) |
| 11 | S [app] | Signals UI: toggle, Signals section, shortcuts, announcements, self-test step | 10; 8; M1 for integration steps |
| 12 | S [shell+app] | About box v2, crash-safe logging, session marker | 6; M2 for the packaged check |
| 13 | S [all] | Docs, handoff, roadmap, final verification | all; final merge |

Lane N runs 1 → 2 → 3 → 4, and Lane S runs 5 → 6 → 7 → 8 → 9 → 10 → 11 → 12 → 13.

**Priority if time runs short:**
- **Must:** 5, 6, 7, 8, 9 (accessibility and localisation readiness), 3 and 4 (the GPL obligation), and 12.
- **Then:** 1, 2, 10 and 11 (signal detection end to end).
- Nothing is stretch. If signals slip, they become 5b's first task, and the handoff says so.

---

### Task 1: [engine] Signal detector library (pure); the scanner shares its noise helpers

**Files:**
- Create: `engine/zeesdr/detect/{noise.h,signal_detector.h,signal_detector.cpp}`, `engine/tests/test_signal_detector.cpp`, `engine/tests/support/spectrum_synth.h`
- Modify: `engine/sdrpp/misc_modules/scanner/src/scan_logic.h` (drop its `noiseFloor`/`expectedNoisePeak` bodies, `#include "zeesdr/detect/noise.h"`, `using` them; mark `// ZeeSDR:`), `engine/zeesdr/CMakeLists.txt`, `engine/tests/CMakeLists.txt`

**Interfaces:**
- Produces: the Engine C++ block of the Shared contracts, with the P15 rules exactly.
- `spectrum_synth.h` (test support): `std::vector<float> synthSpectrum(size_t bins, double sampleRate, float floorDb, std::vector<Tone> tones, uint32_t seed, bool dcSpike, bool rollOff)`. `Tone{double offsetHz; double widthHz; float levelDb;}`. Noise is exponential power per bin, converted to dB.

- [ ] **Step 1: Write the failing tests** (`zeesdr_tests`):
  - `SignalDetector.NoiseFloorMovedUnchanged`: the old scanner test vectors give the same `noiseFloor` and `expectedNoisePeak` values to 1e-6.
  - `SignalDetector.SingleCarrierFound`: 8192 bins at 2.4 MS/s, a floor of −95 dB, and a 12 kHz tone at +200 kHz, 30 dB up. That gives exactly 1 peak, |hz − (centre + 200 kHz)| ≤ 1 bin, bandwidth within ±2 bins of 12 kHz, and SNR 30 ± 3.
  - `SignalDetector.BelowThresholdIgnored`: a 6 dB tone with threshold 8 → 0 peaks; threshold 4 → 1.
  - `SignalDetector.CentreSpikeIgnored`: `dcSpike` (+25 dB in the centre bin) gives 0 peaks with `ignoreCentreSpike`, and 1 without it.
  - `SignalDetector.EdgesIgnored`: `rollOff` plus tones in the outer 2% gives 0 peaks.
  - `SignalDetector.LocalFloorFollowsSlope`: a floor sloping 15 dB across the band, with two equal tones near each end, gives both found with SNRs within 2 dB of each other.
  - `SignalDetector.ClosePairMergedOrSplit`: two tones 3 bins apart merge into one; 6 bins apart they give two.
  - `SignalDetector.CrowdedFmBand`: 30 WFM-like tones (150 kHz wide, 200 kHz spacing, levels 10–50 dB) across 20 MHz at 65 536 bins. Every tone is found once and no peak lies between tones.
  - `SignalDetector.Bench65536Bins`: averaged over 200 runs, `findPeaks` takes under 2 ms in Release. The test is skipped in Debug with a message.
  - `Averager.ResetsOnShapeChange`: changing the bin count, centre or rate resets it; α 0.3 converges as expected after 10 frames.
  - `SignalTracker.ConfirmAfterThree`: a peak present in 2 analyses isn't published; at the 3rd it is published (with a new id) and `update` returns true.
  - `SignalTracker.NoFlickerUnderNoise`: 200 analyses of noise plus one steady tone with ±1 bin jitter give exactly 1 published signal with one id the whole time, and `update` returns true at most 3 times.
  - `SignalTracker.BurstHeldThenDropped`: a tone present for 1 s, then absent, stays published `active:false` until `holdMs`, then disappears. The id isn't reused when it returns.
  - `SignalTracker.MaxSignalsKeepsStrongest`: 40 confirmed with `maxSignals` 32 gives the 32 highest SNRs, sorted by hz.
- [ ] **Step 2: Run** `ctest --test-dir build/all-x64-debug -j 2 -R "SignalDetector|Averager|SignalTracker|Scan"` → FAIL (and the existing scanner tests still PASS once Step 3 is done).
- [ ] **Step 3: Implement** with plain loops over spans (no allocation per bin). `localFloor` uses `std::nth_element` on a reused scratch buffer per segment.
- [ ] **Step 4: Run** the filter, then the whole CTest suite (`-j 2`) → PASS (the scanner's behaviour is unchanged).
- [ ] **Step 5: Commit:** `feat(engine): signal detector library (floor, peaks, averaging, tracking); scanner shares the noise helpers`

### Task 2: [engine] Signal Finder module (ZeeSDR-own, off by default)

**Files:**
- Create: `engine/zeesdr_modules/signal_finder/{CMakeLists.txt,src/main.cpp}`, `engine/tests/test_signal_finder.cpp`
- Modify:
  - `engine/CMakeLists.txt` (`OPT_BUILD_SIGNAL_FINDER` ON, `zeesdr_module(signal_finder)` with the new source dir);
  - `engine/zeesdr/engine.cpp` (`kDefaultModules`, plus a `kBundledModules` row `{signal_finder, "Signal Finder", enabledByDefault=false}`; not in `kDecoderModules`);
  - `engine/tests/{CMakeLists.txt,test_engine_init.cpp}`;
  - `scripts/package.ps1` (`modules\signal_finder.dll` required);
  - `docs/module-porting.md` (a section "ZeeSDR-own modules" with the folder rule, and the Signal Finder as the example of an FFT-reading module);
  - `docs/upstream-sync.md` (`engine/zeesdr_modules/` is never synced).

**Interfaces:**
- Consumes: Task 1.
- Produces: the Signal Finder contract.
  - The constructor registers settings, methods and config. `enable()` starts one worker thread; `disable()` stops and joins it (hard rule), resets the tracker, publishes `state` `off` and `count` 0, and rings `seq`.
  - The worker wakes every 250 ms, reads every completed FFT frame since its last frame number (`fftRing()`, as the scanner's reader does), feeds the `Averager`, runs `findPeaks` and `Tracker::update`, and publishes `count`, `noiseFloorDb` and, on change, `seq`.
  - A setting change applies at the next analysis. A `thresholdDb` change resets the tracker.

- [ ] **Step 1: Write the failing tests** (`zeesdr_module_tests`, default `module_env`, restoring what they change):
  - `SignalFinder.DisabledStartsNothing`: on a fresh config the instance is listed disabled, `_test` → zeros, `state` `off`, `signals` → `[]`. Enable → `_test.threads` 1; disable → zeros again.
  - `SignalFinder.FindsCarrierInFile`: select File with the app tests' 1.024 MS/s recording (carrier +200 kHz; regenerate it with the same generator as `IqWavWriter`/`package.ps1`), start, enable. Within 5 s, `signals` has one active signal within 2 kHz of 100.2 MHz with `snrDb` > 15. `seq` rang at least once.
  - `SignalFinder.RetuneResets`: retune the centre by 500 kHz; the next `signals` is empty or holds only signals relative to the new centre, and `seq` advanced.
  - `SignalFinder.PausedWithoutFrames`: enabled with frames stopped (engine visibility off, as the 1a test does) → `state` `paused` within 2 s, then `finding` again when visibility returns.
  - `SignalFinder.WaitingWhileSourceStopped`: `state` `waiting`.
  - `SignalFinder.EnabledPersistsAcrossInit`: enable, shut the engine down and initialise it again → still enabled (unlike decoders, B2), and finding resumes.
  - `SignalFinder.ToggleWhileStreamingNoDeadlock` (`--repeat until-fail:20`).
  - `SignalFinder.DeleteWhileRunningHardRule`: `zse_delete_instance` while the worker runs → no crash; re-create afterwards.
  - `SignalFinder.SettingsValidated`: `thresholdDb` 2 → `OUT_OF_RANGE`; `maxSignals` 65 → `OUT_OF_RANGE`.
  - `Lint.SignalFinderOwnerClean`; `EngineInit.ModuleListIncludesSignalFinder`.
- [ ] **Step 2: Run** `ctest -j 2 -R "SignalFinder|Lint|EngineInit"` → FAIL.
- [ ] **Step 3: Implement.** The help copy for each setting follows the Shared contracts' notes, in plain language, with "background hiss" for noise floor.
- [ ] **Step 4: Run** the filter, then the whole suite → PASS.
- [ ] **Step 5: Commit:** `feat(engine): Signal Finder module — marks active signals from the FFT, off by default`
- [ ] **Step 6: M1.** Tell the controller: Lane S merges `phase5a-native` before Task 11's integration steps and regenerates `Fixtures/schema-v3.json`.

### Task 3: [packaging] Third-party notices: manifest, texts, coverage check, generator

**Files:**
- Create: `licenses/third-party.json`, `licenses/texts/*.txt` (committed texts for components whose licence doesn't come from vcpkg), `scripts/check-notices.ps1`, `scripts/make-notices.ps1`
- Modify:
  - `scripts/package.ps1`: run `check-notices.ps1 -Stage $stage` after step 3, then `make-notices.ps1 -Stage $stage`; add `THIRD-PARTY-NOTICES.txt` to `$required`.
  - `engine/tests/CMakeLists.txt`: `add_test(NAME Notices.CoverEveryDependency COMMAND powershell -NoProfile -ExecutionPolicy Bypass -File ${REPO}/scripts/check-notices.ps1)`, the source-only mode.

**Interfaces:**
- Produces: the P17 manifest and scripts.
  - `check-notices.ps1 [-Stage <dir>] [-VcpkgInstalled <dir>]` exits 0, or 1 with one line per gap ("vcpkg port 'libusb' has no entry in licenses/third-party.json").
  - `make-notices.ps1 -Stage <dir> -VcpkgInstalled <dir>` writes `<dir>\THIRD-PARTY-NOTICES.txt` (UTF-8 with BOM, CRLF).
- Initial entries:
  - ZeeSDR's dependencies `fftw3`, `zstd`, `rtaudio`, `libvolk`, `rtlsdr-blog`, `nlohmann-json` and their transitive ports from the installed status file (at least `libusb`, plus whatever `engine/vcpkg-ports` overlays add);
  - SDR++ (vendored, GPL-3.0);
  - `Microsoft.WindowsAppSDK.WinUI` and its runtime parts;
  - `CommunityToolkit.Mvvm`;
  - the .NET runtime (self-contained);
  - the VC++ runtime;
  - fonts or palettes taken from elsewhere, if any (the implementer checks `assets/` and `render/` palettes; Aurora and friends are ZeeSDR's own);
  - test-only packages (MSTest, FlaUI, gtest) are excluded and listed in the script's exclusion list with that reason.

- [ ] **Step 1: Write the failing check:** add the CTest entry and the script skeleton that exits 1 when the manifest is missing. Run `ctest -R Notices` → FAIL ("licenses/third-party.json not found").
- [ ] **Step 2: Write the manifest and the texts.**
  - The vcpkg versions come from the installed status file of `build/all-x64-release`.
  - The NuGet versions come from `Directory.Packages.props`.
  - The .NET runtime pack's `LICENSE.TXT` and `THIRD-PARTY-NOTICES.TXT` path is found from the publish assets. Record the path rule in the script's header.
- [ ] **Step 3: Run** `ctest -R Notices` → PASS. Then remove `zstd` from the manifest in a scratch copy and check that the script names it. Then run `scripts/package.ps1 -Version 0.5.0-dev -NoInstaller -NoSelfTest -NoBuild`: the stage check passes, and `THIRD-PARTY-NOTICES.txt` lists every entry with its full licence text. Inspect it with the Read tool: no empty licence and no `TODO`.
- [ ] **Step 4: Commit:** `build: third-party notices for every bundled component, with a coverage check`

### Task 4: [packaging] GPL source offer, source zips, commit-stamped version, installer page

**Files:**
- Create: `scripts/package-source.ps1`, `installer/SOURCE.template.txt`, `installer/before-install.txt`
- Modify:
  - `scripts/package.ps1`:
    - refuse a dirty tree unless `-AllowDirty`;
    - `-p:SourceRevisionId=<git rev-parse --short=12 HEAD>` and `IncludeSourceRevisionInInformationalVersion=true`;
    - write `SOURCE.txt` into the stage (add it to `$required`);
    - call `package-source.ps1`;
    - write a `.sha256` per artifact;
    - add `-NoSourceZip` for quick local runs, which writes a `SOURCE.txt` that still names the zips.
  - `installer/zeesdr.iss`: `InfoBeforeFile={#SourceInfo}`, where `package.ps1` passes `/DSourceInfo=<stage>\SOURCE.txt` and the default is `before-install.txt` for a bare ISCC run.
  - `.github/workflows/release.yml`: upload the two source zips and the `.sha256` files with the release.

**Interfaces:**
- Consumes: Task 3 (the notices sentence about the source points at the same zips).
- Produces: the "Files Lane N produces for Lane S" contract and P11.
- `package-source.ps1 -Version <v> -OutDir <dir> [-AllowDirty]`:
  - `git archive --format=zip --prefix=ZeeSDR-<v>/` of `HEAD`, plus `COMMIT.txt` (the full SHA, `git describe --always --dirty`);
  - the third-party zip from `$env:VCPKG_ROOT\downloads` (every file except `tools\`), with `SOURCES-MANIFEST.txt` (file name, size, SHA-256);
  - it refuses to run without `VCPKG_ROOT`, with a plain message.
- `SOURCE.template.txt` tokens: `{Version}`, `{Commit}`, `{SourceZip}`, `{DepsZip}`. Its wording follows P11 and is reviewed in this task.

- [ ] **Step 1: Write the checks first** as `package.ps1` assertions that fail before the implementation:
  - `SOURCE.txt` exists in the stage and contains the 12-hex commit and both zip names;
  - the source zip's `COMMIT.txt` equals the commit in `ZeeSDR.dll`'s `InformationalVersion`, read back with `[Diagnostics.FileVersionInfo]::GetVersionInfo(...).ProductVersion`;
  - each `.sha256` matches its file.

  Run `package.ps1 -Version 0.5.0-dev -NoInstaller -NoSelfTest -NoBuild` → FAIL on the first assertion.
- [ ] **Step 2: Implement.**
- [ ] **Step 3: Run** `package.ps1 -Version 0.5.0-dev` (full, with the self-test and the installer if ISCC is present) → PASS.
  - Unzip the source zip into a scratch folder in the session scratchpad and check `engine/sdrpp` and `engine/vcpkg-ports` are present.
  - With ISCC installed: run the installer silently into a scratch folder (`/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /DIR=<scratch>`; it needs admin, so skip it with a note when not elevated) and check `SOURCE.txt` and `THIRD-PARTY-NOTICES.txt` are installed. Uninstall silently.
  - With a dirty tree, `package.ps1` refuses with a plain message.
- [ ] **Step 4: Commit:** `build: GPL source offer — source zips beside every installer, SOURCE.txt, commit-stamped version`
- [ ] **Step 5: M2.** Tell the controller: Lane S merges `phase5a-native` before Task 12's packaged check.

### Task 5: [shell] Localisation core: culture packs, templates, pseudo-locale, testing switches

**Files:**
- Create: `app/src/ZeeSDR.Shell/Help/{TextTemplate.cs,PseudoLocale.cs}`, `app/tests/ZeeSDR.Shell.Tests/{TextTemplateTests.cs,PseudoLocaleTests.cs}`
- Modify:
  - `Help/HelpPack.cs`: `ForCulture`, `Current`, `Pseudo`, and resource names `ZeeSDR.Help.<tag>.json`;
  - `Help/HelpResolver.cs`: the pseudo transform for descriptor labels, enum labels and help when the pack is pseudo;
  - `ZeeSDR.Shell.csproj`: an embed glob `Help\help.*.json`;
  - `app/src/ZeeSDR.App/CommandLine.cs`: `--ui-language`, `--text-scale`, `--high-contrast-test`, `--culture`, `--self-test-steps` (P9; Tasks 7 and 9 consume theirs);
  - `app/src/ZeeSDR.App/Composition/ShellComposition.cs`: `HelpPack.Current` set from `--ui-language` or `CurrentUICulture`, and `TextTemplate.Strict` in Debug self-test runs;
  - `app/tests/ZeeSDR.Shell.Tests/HelpPackTests.cs`, `app/tests/ZeeSDR.App.Tests/CommandLineTests.cs`.

**Interfaces:**
- Produces: the `HelpPack`, `TextTemplate` and `PseudoLocale` members of the Shared contracts.
  - Fallback chain: the exact tag, then the neutral parent, then `en-US`.
  - An unknown tag gives `en-US` and one log line.
  - `qps-ploc` is `en-US` passed through `Pseudo()`.

- [ ] **Step 1: Write the failing tests:**
  - `HelpPack.ForCultureFallsBackToEnglish`: `de-AT` with no German pack → identical to `Embedded`.
  - `HelpPack.LocalisedPackFallsBackPerKey`: a test pack (parsed from a string) with one key overrides that key only; every other key returns the English text, never empty.
  - `HelpPack.PlaceholdersMatchAcrossLocales`: a test pack whose template drops `{n}` is refused with a message naming the key.
  - `TextTemplate.FillsTokens`: `Fill("Found {n} so far", ("n","3"))` = "Found 3 so far".
  - `TextTemplate.MissingTokenThrowsInStrictMode` and `…UnusedTokenThrowsInStrictMode`; with `Strict` false, a missing token leaves `{n}` visible.
  - `TextTemplate.ValueContainingBracesNotReexpanded`.
  - `PseudoLocale.WrapsPadsAndAccents`: `Transform("Find signals")` starts with `［`, ends with `］`, has length ≥ ceil(12 × 1.4) + 2, contains `í`, and contains no ASCII `i` except inside tokens.
  - `PseudoLocale.KeepsTokensUrlsAndBrand`: `"Open {folder} on https://x.y/z with ZeeSDR"` keeps `{folder}`, the URL and `ZeeSDR` byte-identical.
  - `HelpPack.PseudoCoversEverySection`: every toolbar, tip, text, line and value-hint string of `Embedded.Pseudo()` is one pseudo segment.
  - `HelpResolver.PseudoAppliesToDescriptorHelp`: a fixture descriptor's label and `help.short` come back pseudo.
  - `CommandLine.TestingSwitchesParsed`: each P9 switch with good and bad values (bad: `--text-scale 3` → the exact error "--text-scale must be a number from 1.0 to 2.25, not \"3\".").
- [ ] **Step 2: Run** `scripts/test-app.ps1 -Configuration Debug -Filter "FullyQualifiedName~HelpPack|FullyQualifiedName~TextTemplate|FullyQualifiedName~PseudoLocale|FullyQualifiedName~HelpResolver|FullyQualifiedName~CommandLine"` → FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the filter → PASS; then the full Shell suite.
- [ ] **Step 5: Commit:** `feat(shell): culture-aware help packs, text templates and the qps-ploc pseudo-locale`

### Task 6: [app] Every literal into the pack: `{loc:S}`, templates for joined sentences, lint tests

**Files:**
- Create: `app/src/ZeeSDR.App/Localization/S.cs` (`[MarkupExtensionReturnType(ReturnType = typeof(string))] public sealed partial class S : MarkupExtension { public string Key { get; set; } }`, which returns `HelpPack.Current.Text(Key)`, or `⟦key⟧` plus a log line when the key is missing), `app/tests/ZeeSDR.Shell.Tests/LocalisationLintTests.cs`, `app/tests/ZeeSDR.Shell.Tests/Fixtures/l10n-allowlist.txt`
- Modify:
  - every `app/src/ZeeSDR.App/**/*.xaml` and code-built view with literals. From the audit: `MainWindow.xaml(.cs)`, `Views/{AboutDialog,BookmarksSection,BookmarkEditDialog,BookmarkListsDialog,CommandPalette,DecodersSection,DriverDialog,DriverSetupView,FindStationsDialog,FirstRunWizard,ImportDialog,SidePanel,StarterListsDialog,StartupErrorPage,StatusBar}`, `Controls/{SettingTemplates.xaml,WaterfallView.xaml}`;
  - Shell view-models that produce user-visible English: `MainViewModel`, `ImportViewModel`, `PresetApplier`, `ImportApplier`, `BookmarkFiles`, `LocalFilePath`, `FirstRunWizardViewModel`, `PresetPickerViewModel`, `SettingViewModel`, `SettingBackends`. The implementer greps for the rest;
  - `Help/help.en-US.json` and `Help/HelpKeys.cs` (new keys grouped by area: `toolbar.*`, `about.*`, `bookmarks.*`, `import.*`, `driver.*`, `statusBar.*`, `startupError.*`, `palette.*`, `settings.*`).

**Interfaces:**
- Consumes: Task 5.
- Produces: no English literal reaches the UI outside the pack. The existing `" · "` joins (`FindStationsDialog`, the status bar, the recorder status) become templates (`finder.checkingFound`, …).
- Error messages from `LocalFilePath`, `BookmarkFiles` and the importer that reach the UI become pack keys. Log-only messages stay English and are passed to `FileLog` only.

- [ ] **Step 1: Write the failing tests:**
  - `LocalisationLint.XamlHasNoLiteralText`: scan `app/src/ZeeSDR.App/**/*.xaml` (found through `TestPaths.RepoRoot`). Check the attributes `Text`, `Content`, `Header`, `PlaceholderText`, `Description`, `Title`, `ToolTipService.ToolTip`, `AutomationProperties.Name`, `AutomationProperties.HelpText`, `PrimaryButtonText`, `SecondaryButtonText`, `CloseButtonText`, `OnContent`, `OffContent` and `AccessKey` for a value containing a letter that doesn't start with `{`. The allowlist file lists `file:attribute:value` triples. The test fails listing each hit as `file(line): attr="value"`.
  - `LocalisationLint.CodeHasNoLiteralUiText`: scan `app/src/ZeeSDR.App/**/*.cs` with regexes for:
    - `\.(Text|Content|Header|PlaceholderText|Title|Description|PrimaryButtonText|SecondaryButtonText|CloseButtonText)\s*=\s*\$?"[^"]*[A-Za-z]`;
    - `SetName\([^,]+,\s*\$?"[^"]*[A-Za-z]`;
    - `ToolTipService\.SetToolTip\([^,]+,\s*\$?"[^"]*[A-Za-z]`.

    The same allowlist applies.
  - `LocalisationLint.XamlKeysExist`: every `{loc:S Key=…}` and every `HelpKeys` constant exists in `help.en-US.json`. Every `text` key in the pack is referenced by a `HelpKeys` constant (no dead keys).
  - `LocalisationLint.PackTemplatesUseKnownTokens`: each template's tokens are a subset of a per-key list in `HelpKeys` (`HelpKeys.Tokens(key)`), so callers and pack agree.
- [ ] **Step 2: Run** `-Filter "FullyQualifiedName~LocalisationLint"` → FAIL, listing roughly 100 hits.
- [ ] **Step 3: Move every hit into the pack.** XAML uses `{loc:S Key=…}`, and code uses `HelpPack.Text` or `TextTemplate.Fill`. The English text stays the same except where two pieces became one template; the existing UI tests that match text then keep passing.
- [ ] **Step 4: Run** the lint filter → PASS; run the full Shell suite and the App suite (batch point, because many views changed).
- [ ] **Step 5: Commit:** `refactor(app): every user-visible string comes from the help pack; lint tests keep it so`

### Task 7: [shell] Culture-safe numbers: `UiFormat`, frequency and value display, number boxes, CA rules

**Files:**
- Create: `app/src/ZeeSDR.Shell/Text/{UiFormat.cs,UiNumber.cs}`, `app/tests/ZeeSDR.Shell.Tests/{CultureSafetyTests.cs,UiNumberTests.cs}`
- Modify:
  - `Text/FrequencyText.cs` (`IFormatProvider` overloads) and `Text/ValueText.cs` (display uses `UiFormat`);
  - the display call sites (toolbar frequency, setting rows, status bar, recordings sizes, decoder meters, Find stations, bookmarks list, signals rows later);
  - `app/src/ZeeSDR.App/Controls/HzNumberFormatter.cs` (format via the culture overload);
  - a new `app/src/ZeeSDR.App/Controls/CultureNumberFormatter.cs` (`INumberFormatter2`, `INumberParser` over `UiNumber`), set on every setting-row `NumberBox` in `SettingTemplates.xaml(.cs)`;
  - `app/.editorconfig`: CA1304, CA1305, CA1307, CA1309, CA1310 and CA1311 at `error`, then the resulting fixes;
  - `ShellComposition.cs`: `--culture` → `CultureInfo.CurrentCulture`, then `UiFormat.Culture`;
  - `app/tests/ZeeSDR.Shell.Tests/FrequencyTextTests.cs`.

**Interfaces:**
- Consumes: Task 5 (`--culture`).
- Produces: `UiFormat` and `UiNumber` of the Shared contracts, and the P7 rules.

- [ ] **Step 1: Write the failing tests:**
  - `FrequencyText.CommaCultureRoundTrip`: `Toolbar(100.3e6, de-DE)` = `"100,300 000 MHz"`, and `TryParse` of that gives 100.3e6. `Short(12500, de-DE)` = `"12,5 kHz"`. The invariant overloads are unchanged (`"100.300 000 MHz"`).
  - `FrequencyText.OddSeparatorCultureFallsBackToDot`: a culture whose separator is `٫` displays `.`.
  - `UiNumber.ParsesBothSeparators`: under de-DE and en-NZ, `"0,5"` and `"0.5"` give 0.5; `"1.234,5"` gives 1234.5; `"1,234.5"` gives 1234.5; `"1,2,3"` is refused.
  - `UiNumber.FormatUsesCulture`: `Format(0.5, 1)` is `"0,5"` under fr-FR and `"0.5"` under en-NZ.
  - `CultureSafety.FilesRoundTripUnderEveryCulture`: under each of de-DE, fr-FR, tr-TR and ar-SA, `AppSettingsStore` save then load, `BookmarkStore` save then load, a CSV export, and a preset parse round-trip. The bytes are identical to those produced under the invariant culture.
  - `CultureSafety.TurkishCasingNeverUsed`: under tr-TR, `RadioModes`, `SectionMapper` and the `FrequencyText` suffixes (`"100.3MHZ"`, `"7.1mhz"`) behave as under invariant.
  - `CultureSafety.EngineValuesInvariant`: under de-DE, the JSON the shell sends for a float setting (`SettingBackends`) contains `.` and no `,`.
- [ ] **Step 2: Run** `-Filter "FullyQualifiedName~CultureSafety|FullyQualifiedName~UiNumber|FullyQualifiedName~FrequencyText"` → FAIL. Building with the CA rules also fails, listing the call sites.
- [ ] **Step 3: Implement**, and fix every CA hit by stating the culture explicitly: invariant for data, `UiFormat.Culture` for display.
- [ ] **Step 4: Run** the filter and the full Shell suite → PASS.
- [ ] **Step 5: Commit:** `feat(shell): numbers shown in the user's culture, saved invariant; culture analysers as errors`

### Task 8: [app] Accessibility I: names, landmarks, headings, F6, access keys, waterfall peer, dialogs; UIA audits; pseudo audit

**Files:**
- Create:
  - `app/src/ZeeSDR.App/Accessibility/RegionNavigator.cs`: F6 and Shift+F6 over the five regions; the output pane is skipped while hidden;
  - `Accessibility/WaterfallAutomationPeer.cs`;
  - `Accessibility/Announcer.cs` (`void Announce(string text)`, which raises `RaiseNotificationEvent(Other, ImportantMostRecent, …)` on the waterfall peer, UI thread, guarded by `UiLifetime`);
  - `SelfTest/{A11yAudit.cs,PseudoAudit.cs}`;
  - `app/tests/ZeeSDR.App.Tests/{UiAccessibilityTests.cs,UiLocalisationTests.cs}`;
  - `app/tests/ZeeSDR.Shell.Tests/Fixtures/pseudo-audit-allowlist.txt`.
- Modify:
  - `MainWindow.xaml(.cs)`: landmarks, access keys from the pack, the F6 accelerators, restoring focus after dialogs;
  - every view with an unnamed focusable control (the audit lists them; expected: icon buttons in `BookmarksSection`, `SidePanel`, `DecoderOutputPane` tabs, `ConnectionsSection` and `RecordingsSection` cards, `DecoderViews`, `FrequencyBox` parts);
  - section headers (`HeadingLevel`);
  - `Controls/WaterfallView.xaml.cs` (`OnCreateAutomationPeer`);
  - `SelfTest/SelfTestRunner.cs`: the steps `a11y-audit` (always) and `pseudo-audit` (only with `qps-ploc`), plus `--self-test-steps` filtering;
  - `AutomationIds.cs`: `RegionToolbar`, `RegionSidePanel`, `RegionOutputPane`;
  - `help.en-US.json` and `HelpKeys.cs`: `accessKeys.*`, `waterfall.a11yName`, `waterfall.a11yKeys`, `regions.*`.

**Interfaces:**
- Consumes: Tasks 6 and 7.
- Produces: P8's names, landmarks, headings, keyboard, peer and dialog rules; `Announcer` (used by Task 11).
- `A11yAudit.Run(UIElement root) → IReadOnlyList<string>` returns offender lines (`"<automation id or type path>: <rule>"`). It walks the visual tree and checks every enabled, visible `Control` with `IsTabStop` for:
  - a non-empty peer name (`FrameworkElementAutomationPeer.CreatePeerForElement(c).GetName()`) that differs from its automation id and its type name;
  - `UseSystemFocusVisuals`.

  It also flags `Border` or `Grid` elements with a `Tapped` handler and no focusable ancestor or child. Code-built views register those through `A11yAudit.MarkClickable` so it can see them.

- [ ] **Step 1: Write the failing tests:**
  - `UiAccessibility.EveryFocusableElementHasAName`:
    - launch with File, the Advanced tier and every side-panel section expanded (helper `UiSession.ExpandAllSections`);
    - walk the UIA tree. For each element with `IsKeyboardFocusable` and a control type in {Button, CheckBox, ComboBox, Edit, Hyperlink, ListItem, MenuItem, RadioButton, Slider, Spinner, Tab, TabItem, Custom}, check that `Name` isn't empty, doesn't equal its AutomationId, and doesn't start with `Microsoft.` or `ZeeSDR.`;
    - the failure lists every offender with its AutomationId, control type and parent chain;
    - the same check runs with the decoder output pane open (pager turned on with the notice pre-accepted through the self-test seam), the About dialog, the Import dialog and the bookmark editor.
  - `UiAccessibility.TabReachesRequiredControls`: from the frequency box, press Tab up to 400 times, recording the focused AutomationIds. The record contains StartButton, SourcePicker, FrequencyBox, ModePicker, PresetPicker, TierToggle, PaletteButton, SidePanelToggle, WaterfallView, BookmarkAdd and at least one SettingControl, and focus comes back to the frequency box (no trap). The same check runs at the compact toolbar width via `UiToolbar`, where ToolbarOverflow replaces the hidden ones.
  - `UiAccessibility.F6CyclesRegions`: F6 focuses something inside RegionToolbar, then SidePanel, then WaterfallView, then the StatusBar region, then RegionToolbar again (the output pane is skipped while closed). Shift+F6 goes in reverse. With the output pane open it joins after the waterfall.
  - `UiAccessibility.DialogsCloseWithEscapeAndReturnFocus`: About (from the palette), Import, and the bookmark editor each close on Esc, and focus returns to the opener's AutomationId.
  - `UiAccessibility.LandmarksAndHeadings`: the five regions report their landmark types; the Bookmarks section header has heading level 2.
  - `UiAccessibility.WaterfallPeerNamed`: WaterfallView's Name starts with the `waterfall.a11yName` text with the frequencies filled in, and HelpText isn't empty.
  - `UiLocalisation.PseudoAuditPasses`: run `--self-test 120 --self-test-steps a11y-audit,pseudo-audit --ui-language qps-ploc` with File; exit 0, and the output contains `pseudo-audit PASS`.
  - `UiLocalisation.PseudoTextVisible`: launched with `qps-ploc`, the Start button's Name starts with `［`.
  - `SelfTest.PassesWithFileSource` now includes `a11y-audit`.
- [ ] **Step 2: Run** `-Filter "FullyQualifiedName~UiAccessibility|FullyQualifiedName~UiLocalisation|FullyQualifiedName~SelfTest"` → FAIL with the offender lists.
- [ ] **Step 3: Fix every offender.** Each fix gives a name from the pack, makes clickable surfaces Buttons, or adds a heading or landmark. The pseudo allowlist gets only P6 surfaces and user-data ids, each with a one-line reason in the file.
- [ ] **Step 4: Run** the filter → PASS (twice, for the keyboard flakes); then the full App suite (batch point) and record the self-test duration.
- [ ] **Step 5: Commit:** `feat(app): Narrator names everywhere, landmarks and headings, F6 regions, access keys, waterfall peer; UIA and pseudo-locale audits`

### Task 9: [app] Accessibility II: high contrast, 200% text, focus visuals, reduced motion; layout audit

**Files:**
- Create:
  - `app/src/ZeeSDR.Shell/Waterfall/HighContrastDisplay.cs`: `static DisplaySettings Apply(DisplaySettings user, HcColors c, int grayscalePaletteIndex)`. `HcColors(string Window, string WindowText, string Highlight, string HotTrack)` are `#RRGGBB` values. The function also gives `ChipColor(bool active)`;
  - `app/src/ZeeSDR.App/Services/{ContrastWatcher.cs,TextScale.cs}`;
  - `SelfTest/LayoutAudit.cs`;
  - `app/tests/ZeeSDR.Shell.Tests/{HighContrastDisplayTests.cs,BrandThemeTests.cs}`, `app/tests/ZeeSDR.App.Tests/UiHighContrastTests.cs`.
- Modify:
  - `Themes/Brand.xaml`: brand brushes defined per theme dictionary; the HighContrast dictionary filled with `SystemColor*` references; `Zs*FontSize` resources;
  - XAML `StaticResource` → `ThemeResource` for themed brushes;
  - `Views/AboutDialog.xaml(.cs)`: wordmark in high contrast, `MaxWidth`;
  - fixed widths found by the layout audit;
  - `App.xaml.cs`: `FocusVisualKind`; `TextScale.Apply(factor)` before the window is created;
  - `MainWindow.xaml.cs` and the display push: `ContrastWatcher` → `HighContrastDisplay.Apply`, re-applied on `AccessibilitySettings.HighContrastChanged`; the bookmark and signal chip colours;
  - `UISettings.AnimationsEnabled` → the `animate` flag on shell view requests;
  - `SelfTestRunner.cs`: the steps `layout-audit` (with `--text-scale` greater than 1 or `qps-ploc`) and `high-contrast` (with `--high-contrast-test`).

**Interfaces:**
- Consumes: Task 8 (the audit harness and `--self-test-steps`) and Task 5 (the switches).
- Produces: P3's high-contrast mapping and P8's high-contrast, text, focus and motion rules. `HighContrastDisplay.ChipColor` is used by Task 10.

- [ ] **Step 1: Write the failing tests:**
  - `HighContrastDisplay.MapsToReadableDisplay`:
    - a black Window colour → `Theme` DARK; a white one → LIGHT;
    - `Palette` is the Grayscale index;
    - the features lose GLOW, BLOOM, VIGNETTE, FILL and PERSISTENCE and keep the user's BAND_STRIP, BOOKMARKS and CROSSHAIR;
    - auto-levels and dB limits stay the user's;
    - `Apply` never changes the stored user settings (it returns a new record).
  - `HighContrastDisplay.ChipColorsFromSystem`: active is Highlight; inactive is HotTrack.
  - `BrandTheme.HighContrastDefinesEveryThemedKey`: parse `Brand.xaml` as XML. The key sets of Default, Light and HighContrast are equal. Every HighContrast value is a `{ThemeResource SystemColor…}` reference.
  - `BrandTheme.NoHardCodedColoursOutsideBrand`: scan app XAML and `.cs` for `#[0-9A-Fa-f]{6,8}` and `Color.FromArgb(` outside `Brand.xaml`, `HelpIllustrations.cs` and the allowlist (the About wordmark's light and dark tagline colours, used only when not in high contrast).
  - `UiHighContrast.SelfTestStepPasses`: `--self-test-steps high-contrast --high-contrast-test` exits 0. The step reads the renderer's current display back through `RendererHost` and checks the Grayscale palette and that GLOW is off.
  - `UiHighContrast.TextScale200LayoutAuditPasses`: `--self-test-steps layout-audit --text-scale 2` with the Advanced tier and every section expanded exits 0.
  - `UiHighContrast.PseudoLayoutAuditPasses`: the same with `--ui-language qps-ploc`.
  - `UiHighContrast.FocusVisualShownOnTab`: after a Tab, the focused StartButton's `HasKeyboardFocus` is true and the self-test seam reports `FocusVisualKind` HighVisibility.
  - `MainViewModel.ReducedMotionSendsNoAnimation`: with a fake `AnimationsEnabled` false, a "zoom to band" view request reaches the fake waterfall with `animate` false.
- [ ] **Step 2: Run** `-Filter "FullyQualifiedName~HighContrast|FullyQualifiedName~BrandTheme|FullyQualifiedName~ReducedMotion"` → FAIL.
- [ ] **Step 3: Implement**, and fix every layout-audit offender: wrap text, replace widths with `MaxWidth`, and add tooltips where trimming is right (paths, long list names).
- [ ] **Step 4: Run** the filter → PASS; then the full App suite (batch point).
- [ ] **Step 5: Commit:** `feat(app): high contrast, 200% text, high-visibility focus and reduced motion; layout audit`

### Task 10: [shell] Signals: protocol, client, view-model, mode guess, chips, snap, palette

**Files:**
- Create:
  - `app/src/ZeeSDR.Shell/Signals/{SignalModels.cs,SignalProtocol.cs,SignalFinderClient.cs,ModeGuess.cs}`;
  - `ViewModels/{SignalsViewModel.cs,SignalItemViewModel.cs}`;
  - `Settings/AppSignalsSchema.cs` (`app.signals/snapClicks`, `app.signals/showOnWaterfall`, both bool, default true, advanced, full help);
  - `app/tests/ZeeSDR.Shell.Tests/{SignalProtocolTests.cs,ModeGuessTests.cs,SignalsViewModelTests.cs}`.
- Modify:
  - `ViewModels/MainViewModel.cs` (owns `Signals`; merges `Signals.Chips(...)` into the bookmark push);
  - `Palette/PaletteProvider.cs` (the four P16 items);
  - `Settings/SectionMapper.cs` (the `app.signals` group under the Signals section);
  - `app/src/ZeeSDR.Native/Render/RendererHost.cs` (`public Func<double, double>? SnapTune { get; set; }`, applied to `ZsrConst.ReqTune` before `TuneVfoAsync`; a throwing or non-finite result falls back to the clicked Hz);
  - `Help/help.en-US.json` and `HelpKeys.cs` (`signals.*` including `signals.row`, `signals.announce`, `signals.announceNamed`, `signals.count`, `signals.noneAbove`, `signals.noneBelow`, `signals.strength.{weak,medium,strong}`, `signals.guess.*`, `signals.chipHint`, `signals.offExplain`, `signals.emptyExplain`, the section ⓘ text, and the palette titles);
  - `app/tests/ZeeSDR.Shell.Tests/Fakes/FakeEngine.cs` (a scriptable Signal Finder: `signals` replies, a `seq` doorbell, enable state).

**Interfaces:**
- Consumes: the Signal Finder contract; Task 7 (`FrequencyText.Short` with the culture); Task 9 (`HighContrastDisplay.ChipColor`); the 3a `StationMatcher` and `BandPlanCatalog`; the 4a `DecoderOutputClient` pattern (copy the round and ring-again logic, without changing that class).
- Produces: the Signals members of the Shared contracts. `SignalFinderClient` fetches `signals` on each non-null `seq` change, on SOURCE_STARTED and SOURCE_STOPPED, on MODULES_CHANGED, and on a 2 s backstop while enabled. It logs counts only.

- [ ] **Step 1: Write the failing tests:**
  - `SignalProtocol.ParsesContractExample`: the Shared contracts' JSON gives one signal with every field.
  - `SignalProtocol.DropsBadSignals`: NaN `hz`, `hz` 0, `hz` 2e12, negative bandwidth, 65 signals (the 65th dropped), a missing `id` → each dropped and counted; the rest kept. Non-object JSON → `false`.
  - `ModeGuess.Table`: one case per P16 rule plus boundaries: 100 MHz/180 kHz → wfm; 120 MHz/8 kHz → airband; 162 MHz/12 kHz → nfm; 14.2 MHz/2.7 kHz → ssb; 7 MHz/300 Hz → carrier; 433 MHz/50 kHz → data; 50 MHz/500 kHz → null.
  - `SignalsViewModel.ItemsFromSnapshot`: rows are sorted nearest the tuned frequency first. The text follows `signals.row` with strength words at 11.9 / 12 / 24.9 / 25 dB. A signal on a bookmark takes its name.
  - `SignalsViewModel.TuneMovesSelectedVfoOnly`: `TuneCommand` calls `TuneVfoAsync(selected, hz)` once; no mode or bandwidth call is made.
  - `SignalsViewModel.NextAndPreviousSkipNearby`: VFO at 100.0 MHz, signals at 99.5, 100.0005 and 100.8 MHz → Next goes to 100.8 (100.0005 is within 1 kHz); Previous goes to 99.5. At the end of the list `Announce` gets `signals.noneAbove` and no tune happens.
  - `SignalsViewModel.SnapWithinHalfBandwidth`: a signal at 100.2 MHz, 175 kHz wide → `SnapHz(100.25e6)` = 100.2e6; `SnapHz(100.3e6)` = 100.3e6. A 300 Hz carrier → a snap window of 1 kHz. With `snapClicks` off → identity.
  - `SignalsViewModel.ChipsSkipBookmarkedSignals`: a shown bookmark at 100.2 MHz (WFM tolerance 50 kHz) → no chip for that signal; others get chips with the P16 name, colour, priority and hint. With `showOnWaterfall` off → no chips, but Items are still filled.
  - `SignalsViewModel.InactiveChipFaded`: `active:false` → colour `#F472B680` and priority 1.
  - `SignalsViewModel.TogglesThroughEnableInstance`: `ToggleCommand` → `EnableInstanceAsync("Signal Finder", true)`. Loading the view-model sends nothing (the "never send" rule).
  - `SignalFinderClient.CoalescesDoorbells`, `…NullSeqIgnored`, `…NeverLogsFrequenciesPerSignal` (the log has counts only).
  - `SignalsViewModel.AnnouncementUsesTemplate`: Next to a bookmarked signal → `Announce` gets the filled `signals.announceNamed` text.
  - `RendererHostSnap.TuneRequestUsesSnap` (Native test): with `SnapTune = hz => 123` set, a synthetic `ReqTune` reaches `TuneVfoAsync` with 123; a throwing `SnapTune` → the original Hz.
  - `AppSignalsSchema` lint is covered by the existing `SchemaLint` and `HelpCoverage` tests (add the schema to their sources).
- [ ] **Step 2: Run** `-Filter "FullyQualifiedName~Signal|FullyQualifiedName~ModeGuess|FullyQualifiedName~RendererHostSnap|FullyQualifiedName~SchemaLint|FullyQualifiedName~HelpCoverage"` → FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the filter and the full Shell suite → PASS. `UiSettings.SimpleShowsAboutTenControls` still passes, because the new settings are advanced.
- [ ] **Step 5: Commit:** `feat(shell): signals client, list, mode guess, waterfall chips, click snapping and next/previous`

### Task 11: [app] Signals UI: toggle, Signals section, shortcuts, announcements, self-test step

**Files:**
- Create: `app/src/ZeeSDR.App/Views/SignalsSection.cs` (code-built like `RecordingsSection`), `app/tests/ZeeSDR.App.Tests/UiSignalsTests.cs`
- Modify:
  - `Controls/WaterfallView.xaml(.cs)`: the corner `SignalsToggle` (a ToggleButton with name, tooltip and access key from the pack); the peer's `ItemStatus`;
  - `Views/SidePanel.xaml(.cs)`: the Signals section after Bookmarks;
  - `MainWindow.xaml(.cs)`: Ctrl+Shift+F, Ctrl+] and Ctrl+[ accelerators; `Announcer` wired to `Signals.Announce`;
  - `Composition/ShellComposition.cs`: `RendererHost.SnapTune = Main.Signals.SnapHz`;
  - `AutomationIds.cs`: `SignalsToggle`, `SignalsSection`, `SignalsList`, `SignalTune(id)`, `SignalBookmark(id)`, `SignalsNext`, `SignalsPrevious`, `SignalsCount`;
  - `SelfTest/SelfTestRunner.cs`: the step `signals-find`.

**Interfaces:**
- Consumes: Task 10, Task 8 (`Announcer`, the audits) and M1 (the real module).
- Produces: P16's UI. The self-test step `signals-find` does the following:
  - it records the finder's enabled state and turns it on;
  - it waits up to 8 s for a list row within 2 kHz of 100.2 MHz (the self-test WAV's carrier);
  - it invokes that row's Tune and checks the toolbar shows 100.2 MHz within 1 kHz;
  - it turns the finder off and checks `state` is `off` and, when `_test` exists, zero threads;
  - it restores the enabled state and the frequency.

- [ ] **Step 1: Write the failing tests:**
  - `UiSignals.ToggleShowsCarrierAndTunes`: File source; click SignalsToggle; within 10 s a row appears whose Name contains "100.200"; invoke its Tune button → the FrequencyBox shows 100.200. Turn it off → the list shows the off text.
  - `UiSignals.KeyboardNextSignalAnnounces`: tune to 99.9 MHz with the keyboard (Ctrl+L, type, Enter); Ctrl+Shift+F; wait for a row; Ctrl+] → the FrequencyBox shows 100.200. A UIA notification event with the announce text is received (FlaUI's `RegisterNotificationEvent` on the window).
  - `UiSignals.ClickSnapsToCentre`: with the finder on and the waterfall at a known view, reset the view (the full 1.024 MHz band around 100 MHz fills the width), then click the waterfall at x = (100.23 MHz − 99.488 MHz) / 1.024 MHz × width, 30 kHz above the carrier (a new helper `UiSession.ClickWaterfallAtHz`) → the frequency is 100.200 (snapped). With `snapClicks` off through the settings row → 100.230.
  - `UiSignals.SectionNamedAndReachable`: the Signals section header, the toggle, Next and Previous have names. Tab from the section header reaches the first row's Tune.
  - `UiSignals.SimpleCountUnchanged`: `SimpleShowsAboutTenControls` is still 10 with the Signals section present.
  - `SelfTest.PassesWithFileSource` includes `signals-find`.
- [ ] **Step 2: Run** `-Filter "FullyQualifiedName~UiSignals|FullyQualifiedName~SelfTest"` → FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the filter → PASS; run `UiAccessibility` again with the finder on (the audit covers the new rows). Then run the full App suite (batch point) and record the self-test duration. If headroom against the `--self-test` deadline drops below 50%, raise `package.ps1`'s `SelfTestSeconds` (a Lane N file: note it for the controller).
- [ ] **Step 5: Commit:** `feat(app): Find signals — waterfall marks, Signals section, keyboard next/previous and Narrator announcements`

### Task 12: [shell+app] About box v2, crash-safe logging, session marker

**Files:**
- Create: `app/src/ZeeSDR.Shell/AppVersion.cs`, `app/src/ZeeSDR.Shell/Storage/SessionMarker.cs`, `app/tests/ZeeSDR.Shell.Tests/{AppVersionTests.cs,SessionMarkerTests.cs}`, `app/tests/ZeeSDR.App.Tests/{UiAboutTests.cs,AppLoggingTests.cs}`
- Modify:
  - `Storage/FileLog.cs` (P13);
  - `app/tests/ZeeSDR.Shell.Tests/FileLogTests.cs`;
  - `App.xaml.cs` and `Program.cs`: the AppDomain and TaskScheduler hooks;
  - `Composition/ShellComposition.cs`: begin the marker at startup, end it at the end of `ShutdownAsync`; the startup line `ZeeSDR {semver}+{commit} starting on Windows {build} {arch}`; the unclean-exit notification;
  - `Views/AboutDialog.xaml(.cs)`: P14's links and buttons, with every string from the pack (`about.*`);
  - `AutomationIds.cs`: `AboutLicences`, `AboutSource`, `AboutLogFolder`, `AboutCopyDetails`, `AboutVersion`;
  - `help.en-US.json` and `HelpKeys.cs`: `about.*`, `log.uncleanExit`, `log.openFolder`;
  - `CommandLine.cs`: a testing switch `--test-crash <ui|threadpool|task>` (accepted only together with `--config-root`).

**Interfaces:**
- Consumes: Task 6 (the pack), M2 (the files and the version format).
- Produces: `AppVersion`, `SessionMarker` and the new `FileLog` limits of the Shared contracts.
- The About box opens files only from `AppContext.BaseDirectory`, by fixed name, and only if they are regular files (not reparse points). They open with `ShellExecute` verb `open`. The log folder opens through `explorer.exe` with an argument list (3a rule).

- [ ] **Step 1: Write the failing tests:**
  - `AppVersion.ParsesCommit`: `"0.5.0+1a2b3c4d5e6f"` → ("0.5.0", "1a2b3c4d5e6f"); `"0.5.0"` → commit null; `"0.5.0-rc.1+abc"` → commit null (it isn't 12 hex digits).
  - `FileLog.RollsToNewPartAtSizeLimit`: `MaxBytesPerPart` 1 KiB; writing 3 KiB of INFO gives `zeesdr-20261120.log`, `-2` and `-3`.
  - `FileLog.ErrorsWrittenPastInfoCap`: after 4 parts fill, INFO is dropped, ERROR lines still land (up to `ReserveBytes`), then the one closing line.
  - `FileLog.PrunesToTotalBudget`: 10 days of 2 parts with `MaxTotalBytes` 5 KiB → the oldest are deleted first, the newest 7 days at most remain, and the open file is never deleted.
  - `FileLog.MidnightStartsNewDay` (with `FakeTimeProvider`).
  - `FileLog.ReadOnlyFolderNeverThrows`: the folder made read-only (ACL deny write for the current user in a test temp dir) → no exception, and logging resumes when it is writable again.
  - `SessionMarker.UncleanExitDetectedOnce`: Begin, don't End, Begin again with `isRunning` false → `PreviousEndedUnexpectedly` true. After `EndCleanly` and a new Begin → false. A marker whose PID is running (a second instance with another config root) → false.
  - `SessionMarker.CorruptMarkerIgnored`.
  - `App.UnhandledThreadPoolExceptionLogged` (App test): `--config-root <tmp> --test-crash threadpool` → the process exits non-zero, the log contains `unhandled exception` and the test message, and the marker remains. The next launch with `--self-test-steps startup` shows the `log.uncleanExit` notification (found by its text in NotificationArea) and exits 0.
  - `App.UnobservedTaskLoggedNotFatal`: `--test-crash task` → the log has `unobserved task exception` and the app keeps running (the test then closes it, exit 0).
  - `UiAbout.ShowsVersionAndLinks`: the About dialog has AboutVersion text starting with the pack's version template filled with `AboutDialog.Version()` (a dev build shows "development build"), and the four buttons are named and focusable. AboutCopyDetails puts text on the clipboard that contains `Engine ABI 3`, `Renderer ABI 2` and the Windows build, and doesn't contain `Environment.UserName`.
  - `UiAbout.LicencesFileOpensWhenPresent`: with a `THIRD-PARTY-NOTICES.txt` placed beside the test exe (copied to the output by the App test project), the button is enabled. When it is absent, the button is disabled with the tooltip `about.licencesMissing`.
  - The packaged check after M2: `package.ps1 -Version 0.5.0-dev -NoInstaller` → the published app's self-test passes. Then run `ZeeSDR.exe --config-root <tmp> --self-test-steps startup` from the stage; its log's startup line contains the same 12-hex commit as `SOURCE.txt`.
- [ ] **Step 2: Run** `-Filter "FullyQualifiedName~AppVersion|FullyQualifiedName~FileLog|FullyQualifiedName~SessionMarker|FullyQualifiedName~UiAbout|FullyQualifiedName~AppLogging"` → FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the filter → PASS; run the packaged check.
- [ ] **Step 5: Commit:** `feat(app): About box with build, licences, source and Copy details; crash-safe log rotation and unclean-exit notice`

### Task 13: [all] Docs, handoff, roadmap, final verification

**Files:**
- Create: `docs/superpowers/phase5a-handoff.md`, `docs/superpowers/phase5a/*.png`
- Modify:
  - `README.md`: status; an "Accessibility" paragraph (Narrator, keyboard shortcuts incl. F6, high contrast); "Find signals"; a "Getting the source code" paragraph (the zips beside the installer); the SmartScreen note unchanged;
  - `docs/INSTALL.md`: the log folder and its limits; the unclean-exit notice; where `SOURCE.txt` and `THIRD-PARTY-NOTICES.txt` are;
  - `docs/superpowers/plans/ROADMAP.md`: 5a → Done with links; 5b next.

- [ ] **Step 1: Final merge:** merge `phase5a-native` into `phase5a-shell`, then build both configurations.
- [ ] **Step 2: Full verification, Debug and Release:**
  - `cmake --build build/all-x64-<cfg> -j 6` and `ctest --test-dir build/all-x64-<cfg> -j 2 --output-on-failure`. Only the earlier phases' expected skips (plus `Bench65536Bins` in Debug) are allowed.
  - `scripts/build-app.ps1` and `scripts/test-app.ps1`.
  - `scripts/package.ps1 -Version 0.5.0`:
    - the self-test passes from the packaged folder;
    - `modules\signal_finder.dll`, `SOURCE.txt` and `THIRD-PARTY-NOTICES.txt` are present;
    - the source zips and the `.sha256` files sit beside the installer;
    - the silent-install check of Task 4 passes when elevated.
  - Record the totals.
- [ ] **Step 3: Screenshots** with `--screenshot`, in dark, light and `--high-contrast-test`: `signals.png` (the File carrier marked, the Signals section open), `about.png`, `pseudo.png` (`--ui-language qps-ploc`) and `textscale.png` (`--text-scale 2`). Inspect each with the Read tool: nothing clipped and brand colours, or system colours in high contrast.
- [ ] **Step 4: Write the handoff** in the 4a handoff's structure:
  - what shipped;
  - deviations;
  - known limitations: engine sentences in English (P6); the renderer's high-contrast limits (P3); no outlines or hover until a renderer ABI;
  - P1–P17 with any changes;
  - test totals;
  - the owner actions (P11: hand out the source zips) and the [HW] and manual batch below;
  - 5b notes (Hooks for 5b).
- [ ] **Step 5: Commit:** `docs: Phase 5a handoff, README accessibility and signals, roadmap`
- [ ] **Step 6:** Do not merge into `main`; the owner decides.

## Phase 5a exit criteria

- **Accessibility:**
  - Every focusable element has a real Narrator name (the UIA audit).
  - Tab reaches every required control with no trap. F6 cycles the regions. Dialogs close on Esc and return focus.
  - The waterfall has a named peer, and its keys are described.
  - High contrast maps the brand to system colours and the waterfall to a readable display.
  - At `--text-scale 2` and in the pseudo-locale nothing is clipped (the layout audit).
  - Focus is always visible, and reduced motion is honoured.
- **Localisation readiness:**
  - No literal UI string remains (lint).
  - The pseudo-locale audit passes: no hard-coded and no concatenated text.
  - Packs load by culture with per-key English fallback.
  - Numbers display in the user's culture and files are byte-identical under every tested culture.
  - The CA culture analysers are errors.
- **Signal detection:**
  - Find signals marks active signals on the waterfall (chips and spectrum lines) within a second of turning on.
  - The Signals section lists them with strength, width and a guessed mode.
  - Tune, Next and Previous work from the mouse, the keyboard and the palette, and are announced to Narrator.
  - A click near a signal tunes to its centre.
  - The finder is off by default and costs nothing while off.
- **Release hygiene:**
  - Every package carries `SOURCE.txt` and `THIRD-PARTY-NOTICES.txt` covering every shipped binary (coverage check).
  - Source zips and SHA-256 files are built beside every installer, and the installer shows the source offer.
  - The About box shows version and build, and opens the licences, the source offer and the log folder.
  - Copy details works.
  - Logs rotate by size and day within 64 MiB and 7 days, keep crash lines past the cap, and report an unclean exit once.
- **Beginner rules:** every new setting has full help and is advanced. The Simple view still has exactly 10 setting rows.
- **ABIs:** engine 3 and renderer 2, unchanged.
- **Build and tests:** all CTest and `dotnet test` suites pass locally in Debug and Release (local totals recorded).

## Risks

- **String moving touches nearly every view** (Task 6). Existing UI tests match English text, so the English stays word-for-word except where joins became templates. The App suite runs at that batch point.
- **WinUI `MarkupExtension` quirks** (designer, x:Bind interplay): `{loc:S}` is used only on plain string properties. If it fails somewhere, that element gets its text from code-behind, and the lint allowlist doesn't grow.
- **Automation can't switch real high contrast or text size.** The testing switches approximate them, and the owner's manual batch checks the real settings.
- **UIA keyboard tests are flaky on a shared desktop** (3a). The window is brought to the front, focus is retried once, and known flakes are recorded, never "fixed" by sleeps.
- **The detector's threshold and confirm counts** are guesses until real bands are seen ([HW] item 6). They are settings, and the tests pin behaviour, not the default's quality.
- **The third-party source zip size** (vcpkg downloads, possibly hundreds of MB). It is built only by `package.ps1`, and `-NoSourceZip` exists for quick local runs.
- **Legal wording** of `SOURCE.txt` and the notices is the planner's reading of GPLv3 §6. The owner reviews it ([HW]/manual item 9). It isn't legal advice.
- **Two lanes on one machine:** the CPU-throttle notes above.

## Owner [HW] and manual batch (needs you, the RTL-SDR, an antenna and an unlocked desktop)

From the `phase5a-shell` worktree after `. scripts/devshell.ps1`, `cmake --build build/all-x64-release -j 6` and `scripts/build-app.ps1 -Configuration Release`. Run `app\src\ZeeSDR.App\bin\x64\Release\net10.0-windows10.0.26100.0\win-x64\ZeeSDR.exe`.

1. **Narrator:** turn Narrator on (Ctrl+Win+Enter). Tab through the toolbar, the side panel, the Signals section and a dialog. Every control is read with a sensible name. F6 moves between regions. Note anything read as "button" with no name, or read twice.
2. **Keyboard only:** unplug the mouse for ten minutes. Start, tune, change preset, bookmark a station, record, turn on Find signals, go to the next signal (Ctrl+]), open About and close it. Note anything you couldn't reach.
3. **High contrast:** Settings → Accessibility → Contrast themes. Try Aquatic and Desert. The app follows; text and buttons are readable; the waterfall is grey-scale and readable. Note anything invisible.
4. **Text size 200%:** Settings → Accessibility → Text size → 200%. Restart ZeeSDR. Note anything cut off or overlapping. Put it back afterwards.
5. **A German region:** Settings → Time & language → Language & region → Regional format → German (Germany). Restart ZeeSDR. The frequency shows `100,300 000 MHz`. Typing `100,3` and `100.3` both tune to 100.3 MHz. Bookmarks and settings are unchanged after switching back to English (New Zealand).
6. **Find signals on real bands:** with the FM preset, turn on Find signals. Are the stations marked, and anything marked that isn't a station? Note the count. Then airband (118–137 MHz) near an airport, marine VHF and UHF CB. Do the guesses ("likely aircraft voice") fit? If too much or too little is marked, try Signal finder → Threshold 6 and 12 and say which is better.
7. **A pager channel** (4a P1 frequency): bursts come and go. Marks appear and fade without flickering.
8. **CPU:** in Task Manager, note ZeeSDR's CPU with Find signals off and on.
9. **Release files:** run the installer from `out\`. The information page shows the source offer; read it — is it clear? After installing, open About → Open source licences and Get the source code. Check both zip files sit next to the installer in `out\`. **From now on, give the two source zips to anyone you give the installer to.**
10. **Unclean exit:** end ZeeSDR from Task Manager, start it again: one notice says it closed unexpectedly, with Open log folder. Close it normally, start again: no notice.
11. **Copy details:** About → Copy details, paste into Notepad: nothing personal (no user name or paths with your name).
12. **Still pending:** the 1d, 1e, 3a, 3b and 4a [HW] batches (owner-trial-2026-11-20.md).
