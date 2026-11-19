<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# ZeeSDR Phase 3a: Listening Tools Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Give the beginner the tools they reach for once they can hear a station. First and most important, a **frequency and station list** that names stations without RDS: bookmark lists you can edit, import (SDR++ `frequency_manager` JSON, CSV) and export, starter lists, a New Zealand band plan with plain-language band hints, a "Find FM stations" sweep that builds a named list for you, station names on the waterfall and beside the frequency. Then a **recorder** (the sound you hear as WAV, or the raw radio signal as IQ WAV) with a findable recordings folder and a clear status, a **scanner** (over a bookmark list or a band range, stopping on activity), and **more than one receiver** at a time.

**Architecture:** Two lanes that run in parallel git worktrees and meet at three merge points.
- **Lane N (native, C++):** engine ABI v3 (`zse_call` module methods, `zse_select_vfo`, a `folder` setting type), the SDR++ `recorder` and `scanner` misc modules ported to descriptors, multi-receiver hardening, and renderer ABI v2 (bookmark label priority, colour and hover card; a "select this VFO" request).
- **Lane S (shell C# + app WinUI):** the bookmark store v2, list file formats, starter lists and band hints, the station matcher and label, the bookmarks UI; then the recorder, scanner and receiver view-models and their UI against the Lane N contracts written below.

The SDR++ `frequency_manager` module is **not** ported: bookmarks stay shell-owned (`BookmarkStore`, since 1c), and SDR++'s file format becomes an import and export format (P2).

**Tech Stack:** Unchanged from 1d: .NET SDK 10.0.404, Windows App SDK 1.8 (`Microsoft.WindowsAppSDK.WinUI` 1.8.260803003), CommunityToolkit.Mvvm 8.4.2, System.Text.Json (source-generated), MSTest 4.5.3, FlaUI.UIA3 4.0.0; C++20, CMake, vcpkg. No new NuGet package and no new vcpkg port. ABIs: `zeesdr_core.dll` goes to ABI **3** (Task 3), `zeesdr_render.dll` to ABI **2** (Task 5); both are additive (P6, P7).

**Spec:** `docs/superpowers/specs/2026-11-15-zeesdr-design.md`. Binding sections:
- §8 (Misc row: recorder, frequency manager, scanner, band plans; Core row: multiple VFOs), §9 item 3 (Tools)
- §5.3 (layout: Recorder and Bookmarks sections, command palette searches bookmarks and bands, SDR++ import of bookmarks and band plans)
- §7.3 (bookmark chips, band-plan strip with hover hint and "Tune here", distinct VFO accent colours)
- §6.1–§6.4 (descriptors with full help; Simple shows bookmarks and record), §6.3 (`table` view: scanner hits, frequency lists), §6.5 (presets; the security note on `File` settings)
- §1 (product rules), §3 (constraints), §12 (testing)

Inputs:
- `docs/superpowers/phase1d-handoff.md` and `phase1e-handoff.md` (what shipped, known limitations, deferred minors), `phase1c-handoff.md` ("Notes for later phases", "CI lessons learned")
- the 1d plan `docs/superpowers/plans/2026-11-19-phase1d-beginner-ux.md` (conventions; its Global Constraints are the base of this plan's)
- `docs/module-porting.md` (the porting rules every engine task follows)
- `engine/zeesdr/abi/zeesdr_engine.h`, `render/include/zeesdr_render.h`
- `engine/sdrpp/misc_modules/{recorder,scanner,frequency_manager}/src/*` (upstream, unported)
- `app/src/ZeeSDR.Shell/Storage/BookmarkStore.cs`, `ViewModels/BookmarksViewModel.cs`, `Import/SdrppImporter.cs` (`ReadBookmarks`), `Palette/PaletteProvider.cs` (`BandPlanCatalog`), `ViewModels/MainViewModel.cs` (`StationName`, commit 22ffd2f1)

**Owner decisions applied (2026-11-20):** the owner has an RTL-SDR only, so Phase 2 is deferred and the order is 3 → 4 → 5. The frequency/station list is the highest-value item and lands first. Beginner rules carry through (help for every setting, presets where useful, no unexplained jargon, a versioned backward-compatible ABI). Discord presence is deferred to Phase 5 (P13). Phase 3 is split into 3a (this plan) and 3b (connectivity, outlined in ROADMAP.md).

## Global Constraints

- Every new source file starts with an SPDX line: `// SPDX-License-Identifier: GPL-3.0-or-later` (C#, C++), `<!-- … -->` (XAML, csproj, Markdown), `# …` (CMake, PowerShell, YAML). JSON data files (station lists, band plans, fixtures) can't carry comments.
- **Platform, projects, packages:** as 1d. Windows 10 1809+, x64. Package versions live only in `app/Directory.Packages.props`. **No new NuGet package and no new vcpkg port.**
- **ABIs (P6, P7):**
  - `zse_abi_version() == 3` after Task 3, `zsr_abi_version() == 2` after Task 5. The app's startup check stays an exact match (`ShellComposition.EngineAbi`/`RendererAbi`), bumped in the same commit as the DLL, so no tree ever has a mismatched pair.
  - Additive only: no existing `zse_*`/`zsr_*` signature, struct layout, event payload field or error meaning changes. New functions, new event payload fields, new schema fields and new optional JSON fields are documented in the headers with "since ABI v3" / "since ABI v2". `ZSE_FFT_VERSION` stays 1.
  - Only Task 3 touches `engine/zeesdr/abi/zeesdr_engine.h`, and only Task 5 touches `render/include/zeesdr_render.h`.
- **Lanes and file ownership (P1):** Lane N owns `engine/**`, `render/**` and, in Tasks 3 and 5 only, the ABI touch-points in `app/src/ZeeSDR.Native/Interop/{ZseApi.cs,ZsrApi.cs,NativeVersions.cs}` and `app/src/ZeeSDR.App/Composition/ShellComposition.cs` (the two constants). Lane S owns everything else under `app/**`, `stationlists/**`, `bandplans/**` and `presets/**`. A task that must touch the other lane's files says so in its Files list.
- **Threading (1c/1d rules, unchanged):** every `zse_*` call runs on the `EngineWorker`; view-models are UI-thread-affine; timers post to the UI thread; file enumeration (recordings, list imports, starter lists) runs on the thread pool, never on the UI thread or the engine worker. Engine modules: setting handlers and `zse_call` methods return within 100 ms (they signal a worker; they never wait for DSP).
- **No XAML work after `Window.Close`** (the 0xC000027B class): every new timer, dispatcher callback, dialog continuation and file-picker continuation returns at once when `UiLifetime.IsClosed`, joins `QueueUiWorkForClose`, and every test that closes the app asserts exit code 0.
- **Controls never send a value the user didn't pick:** loading the bookmarks section, the recorder or scanner sections, a dialog, the station label or a starter-list offer sends nothing to the engine or any store. Starter lists are offered, never added on their own. The 1c `settings-untouched` self-test step must still pass with the new sections expanded.
- **Untrusted input:** imported list files, starter lists, band plans, CSV, the recordings folder's contents and WAV headers are untrusted.
  - Import files: at most 4 MiB, JSON `MaxDepth` 32, finite numbers only, frequencies in (0, 1e12] Hz, at most 256 lists and 16 384 bookmarks (the store's caps), names at most 200 UTF-16 units with control and bidi-override characters (U+0000–U+001F, U+007F, U+200E/F, U+202A–U+202E, U+2066–U+2069) removed. A bad entry is skipped and counted; a bad file is refused with one plain sentence.
  - Export: CSV cells that start with `=`, `+`, `-`, `@`, tab or CR get a leading `'` (spreadsheet formula injection, P12).
  - Reparse points are skipped in every folder ZeeSDR enumerates. ZeeSDR only "opens" (`ShellExecute` verb `open`) a `.wav` file it listed itself from the recordings folder, and opens folders only through `explorer.exe` with an argument list.
- **Security (§6.5):** a preset, a starter list, an SDR++ import or a list import never carries a `File` or `Folder` setting. The recorder's folder changes only when the user picks it (folder picker or typed path in its row). SDR++'s recorder `recPath` is not imported (test in Task 11).
- **Product rules (§1):**
  - Every new descriptor has `help.short`; every non-readOnly one also has `detail`, `effect` and `whenToChange` in plain language (engine `Lint.*`, shell `SchemaLint`, `HelpCoverage.EveryRowSettingHasFullHelp`). Shell copy lives in the help pack under keys pinned in `HelpKeys` (1d P2); no English string is composed outside the pack except numbers and names.
  - **The Simple setting count stays exactly 10** (`UiSettings.SimpleShowsAboutTenControls`, File selected). Every new engine descriptor (`Recorder`, `Scanner`) and every new `app.*` setting is advanced-tier. Simple users get the toolbar Record button, the bookmarks list, the Recordings list and the scanner's Start control, which are section UI, not setting rows.
  - Jargon is explained where it first appears: "IQ" is always "the raw radio signal (IQ)", "squelch" is "the level that mutes noise", "dBFS" never appears without "signal level".
- **Tests:**
  - Every test method has `[Timeout(ms, CooperativeCancellation = true)]` and passes `TestContext.CancellationToken` to every `Bounded` wait. Real I/O waits use `Bounded.Io` (25 s) with test timeouts of at least 45 000; pure Shell tests at most 10 000; Native at most 60 000; App at most 180 000.
  - Waits use real conditions, never fixed sleeps; every timeout message carries diagnostics. Budget tests assert lower and upper bounds (≤ budget + 10 s); "fast" means ≤ 5 s (1d R14).
  - Engine module tests run in `zeesdr_module_tests` on the default `module_env` config; a test that changes the selected source, VFOs, the recorder folder or scanner state restores them. Recordings go under the test's config root, never the user profile.
  - Native and App test assemblies stay `[assembly: DoNotParallelize]`. Tests never play sound (`--mute`, the None sink).
  - UI tests: `UiSession.RequireDesktop()` first, 1024 DIP width (`UiSession.TestWidthDip`), the compact toolbar reached through `UiToolbar`; `--skip-onboarding` unless the test asks for onboarding.
  - Self-test steps that change state (bookmark import, recording, scanning, receivers) run after every step that assumes the defaults and restore what they changed; each has its own timeout. Record the self-test duration after Tasks 8, 12, 14 and 17; if headroom against the `--self-test` deadline drops below 50 %, raise the deadline (1d R14).
  - A test named in this plan without listed assertions still needs at least one assertion that fails if the named behaviour is removed.
  - Tests never need hardware, a GPU (WARP), elevation, the network or audio devices. Hardware checks are **[HW]** items for the owner.
- **Build** (from `. scripts/devshell.ps1`, PowerShell 5.1, no `&&`):
  - Native: `cmake --build build/all-x64-<cfg> -j 6`; tests `ctest --test-dir build/all-x64-<cfg> -j 2 --output-on-failure [-R <regex>]`.
  - App: `scripts/build-app.ps1 -Configuration <cfg>` (defaults to 6 jobs; `$env:ZEESDR_JOBS` overrides) and `scripts/test-app.ps1 -Configuration <cfg> [-Filter <expr>]` (`MaxCpuCount` 2 in `app/tests/zeesdr.runsettings`; keep it).
  - C#: `TreatWarningsAsErrors`, nullable, `latest-recommended`, source-generated JSON only.

### CPU-throttle and workspace notes for implementers (read before every task)
- This machine is shared and both lanes build on it. Native builds: `-j 6`. When both lanes run a native build at the same time, set `$env:ZEESDR_JOBS = 3` in each shell. CTest: `-j 2`. `dotnet test`: `MaxCpuCount` 2 (runsettings). Never run two full app test runs at once; run the filtered tests for your task, and the full suite only at the batch points below.
- **Never search the whole disk.** Search and read only inside your worktree (`G:\ZeeSDR-wt\phase3a-native` or `G:\ZeeSDR-wt\phase3a-shell`), with Grep/Glob rooted there. Never scan `C:\`, `G:\` or the user profile, and never enumerate the real `%USERPROFILE%` from tests.
- Commits are signed with the owner's key.
- Push only at the batch points (Lane S after Tasks 8, 12, 14, 17; Lane N after Tasks 5, 10, 15), because a push cancels the CI run in progress. If GitHub Actions is still blocked by billing (1d handoff), record the local totals instead.

## Review Focus

1. **A hostile or odd list file.** Cases: a 40 MB CSV, a CSV whose names start with `=HYPERLINK(…)`, semicolon-separated CSV from a European Excel, a UTF-16 file, an SDR++ JSON with mode 99 or a frequency of `1e300`, two lists with the same name, a name full of bidi overrides, 20 000 bookmarks. Expected: oversized files are refused with a plain message, bad rows are skipped and counted ("12 rows had no usable frequency"), duplicates merge, nothing crashes, and an exported CSV never carries a live formula. Tests: Task 2 `BookmarkFiles.CsvRefusesOversizedFile`, `BookmarkFiles.CsvSemicolonAndQuotes`, `BookmarkFiles.CsvExportNeutralisesFormulas`, `BookmarkFiles.SdrppBadModeAndFrequencySkipped`, `BookmarkFiles.NamesLoseControlAndBidiCharacters`.
2. **A recording that can't finish normally.** Cases: the disk fills, the folder is on a USB stick that is pulled, the folder is read-only, the source stops or the dongle is unplugged mid-recording, the sample rate or decimation changes mid-recording, a baseband recording passes 4 GiB, the app is closed while recording. Expected: the recording stops (or rolls to a new part) with every file's WAV header valid and playable, and one plain sentence says what happened and where the file is. Tests: Task 9 `Recorder.DiskFullStopsAndKeepsValidFile`, `Recorder.SourceStopEndsRecording`, `Recorder.RateChangeStartsNewPart`, `Recorder.RollsOverBeforeWavLimit`, `Recorder.ShutdownFinalisesFile`; Task 12 self-test `record-close`.
3. **A scan that never stops, or never starts.** Cases: every channel is above the level (a noisy band), the level is so high nothing stops, list channels outside the RTL-SDR's range or outside a fixed-centre recording, channels megahertz apart (a retune per channel), the user tunes by hand during a scan, the source stops, the VFO being scanned is removed. Expected: after a full pass with every channel busy the scanner says "Every channel is busy — raise the level", out-of-range channels are skipped and counted, a manual tune or a stopped source stops the scan with a reason, and the UI never freezes. Tests: Task 10 `Scanner.AllBusyPassReportsNotice`, `Scanner.OutOfBandChannelsSkippedAndCounted`, `Scanner.ManualTuneStopsScan`, `Scanner.SourceStopStopsScan`; Task 15 `Receivers.RemovingScannedVfoStopsScanner`.
4. **The wrong name beside the frequency.** Cases: tuned between two stations, two lists with a bookmark on the same frequency, a bookmark with a 200 kHz bandwidth next to one without, RDS sending a different name, a bookmark deleted or renamed while it is shown, a hidden list. Expected: the nearest bookmark within its tolerance wins (shown lists before hidden ones, then list order), RDS wins over a bookmark and the bookmark name moves to the tooltip, and the label follows every store change at once. Tests: Task 4 `StationMatcher.NearestWithinTolerance`, `StationMatcher.ShownListsWinTies`, `StationMatcher.NothingBetweenStations`, `MainViewModel.StationLabelPrefersRdsAndKeepsBookmarkInTooltip`, `MainViewModel.StationLabelFollowsBookmarkRename`.
5. **Removing a receiver that something depends on.** Cases: removing the selected receiver, removing the receiver the recorder is recording or the scanner is scanning, removing the last receiver, a fifth "Add receiver" click. Expected: selection moves to a remaining receiver, the recorder stops with its file kept and says why, the scanner stops with a reason, the last receiver can't be removed, and "Add receiver" is disabled at 4 with a tooltip saying why. Tests: Task 15 `Receivers.RemovingRecordedVfoStopsRecorder`, `Receivers.RemovingScannedVfoStopsScanner`, `Receivers.SelectionMovesOnRemove`; Task 16 `ReceiversViewModel.LastCannotBeRemoved`, `ReceiversViewModel.AddDisabledAtFour`.

## Planner's calls (decisions made without asking; cost if wrong in brackets)

- **P1 Split, lanes and merge points.** Phase 3 is split into 3a (listening tools, this plan) and 3b (connectivity: rigctl server/client, IQ exporter, network audio sink, `zeesdr-server`, plus anything that slides out of 3a). 3a runs in two worktrees from `phase3`: `G:\ZeeSDR-wt\phase3a-native` (branch `phase3a-native`, Lane N) and `G:\ZeeSDR-wt\phase3a-shell` (branch `phase3a-shell`, Lane S). Merge points, each a merge of `phase3a-native` into `phase3a-shell` (Lane N never merges Lane S):
  - **M1** after Task 3 (ABI v3), before Task 11.
  - **M2** after Tasks 9 and 10 (recorder, scanner), before the integration steps of Tasks 12 and 14.
  - **M3** after Tasks 5 and 15 (renderer v2, receivers), before Task 17.

  At the end Lane S's branch, which then contains everything, merges into `phase3`. This deviates from spec §3 ("strictly sequential … nothing assumes parallel workstreams") on the owner's 2026-11-20 instruction; recorded as a spec issue. [A merge conflict at M1–M3: the ownership rule above keeps them to the files each task lists.]
- **P2 Bookmarks stay in the shell; SDR++ `frequency_manager` is not ported.** Bookmarks have lived in `BookmarkStore` (`bookmarks.json`) since 1c, the renderer draws them from the shell, and nothing in the engine needs them. Porting the module would create a second store. Its features are rebuilt in the shell: lists, show-on-waterfall per list, tune, add, edit, delete, import and export. SDR++'s `frequency_manager_config.json` layout is an import **and** export format, so a list can go back to SDR++. [If 3b's `zeesdr-server` must serve bookmarks to SDR++ clients, it reads them through a new shell→engine call then; SDR++'s server protocol doesn't carry bookmarks today.]
- **P3 The station label.** `MainViewModel.StationLabel` is what the toolbar shows beside the frequency (it replaces the direct binding to `StationName`, which stays as the RDS value):
  - RDS wins: when `StationName` (rdsPS) is non-null it is the label, and a matching bookmark's name goes in the tooltip ("In your list ‘FM stations’: Radio Hauraki").
  - Otherwise the nearest bookmark within tolerance names the station, shown at once on tune (no 6 s hold; a bookmark is not a stale broadcast).
  - Tolerance: the bookmark's `BandwidthHz / 2` when set, capped at 100 kHz; else by the bookmark's mode, or the radio's mode when the bookmark has none: WFM 50 kHz, NFM 6.25 kHz, AM 5 kHz, DSB 2.5 kHz, USB/LSB 1.5 kHz, CW 500 Hz, RAW 0 (exact within 1 Hz).
  - Ties: nearest first, then shown lists before hidden lists, then list order, then bookmark order.
  - The advanced display setting `app.display/stationNames` (default on, "Name stations from your lists") turns the bookmark fallback off.

  [Tolerance per mode is a heuristic: a US FM station at 200 kHz spacing still has 50 kHz either side to itself.]
- **P4 Starter lists, a New Zealand band plan and band hints.**
  - **Starter lists** are ZeeSDR list files (`zeesdr-bookmarks/1`, Task 2) in repo `stationlists/`, copied to `<exe>\stationlists\`. They are **offered, never installed on their own**: the empty Bookmarks section and Bookmarks → "Add a starter list…" show them, the ones tagged with the PC's region (`RegionInfo.CurrentRegion`) first. Adding one copies it into the store as a normal, editable list. Content and sources are fixed in Task 6; every entry is a published channel plan, never a guess.
  - **No shipped FM station names.** FM stations differ by city and change; a wrong shipped list would teach the beginner to distrust the label. "Find FM stations" (P5) builds the owner's real list instead.
  - **New Zealand band plan:** SDR++ ships none, and the owner is in NZ. `bandplans/new-zealand.json` (ZeeSDR-owned folder, copied beside SDR++'s plans into `bandplans\`), and `RegionBandPlan.Map["NZ"] = "New Zealand"`.
  - **Band hints:** the 1b renderer already shows a band's `hint` with "Tune here", but no shipped plan has hints (1c note). An embedded `band-hints.en-US.json` maps a band's `type` (lower-cased, trailing digits and anything after the first `.` dropped: `amateur1` → `amateur`, `mobile.mno.vodafone` → `mobile`) to a plain hint, plus a short list of exact band-name overrides. `BandPlanCatalog` adds the hint to bands that have none. A plan's own hint always wins.

  [Starter-list accuracy: Task 6 pins anchor values in tests and [HW] item 3 asks the owner to check the NZ ones.]
- **P5 "Find FM stations".** One action (Bookmarks section, FM preset card, palette) sweeps the FM band once with the scanner's range mode in WFM with RDS on, lingers on each station up to 6 s to catch its RDS name, and shows a preview: "Found 23 stations; 17 sent their name." Stations without RDS are named "100.4 MHz FM" and can be renamed in the preview. Saving creates (or, after a confirmation, replaces) the list "FM stations", shown on the waterfall, colour Signal cyan. The band and step come from the `fm-broadcast` preset for the region (P6 of 1d). [About 3 minutes per sweep; it shows progress and can be cancelled.]
- **P6 Engine ABI v3** (Task 3), additive:
  - `zse_call(owner, method, params_json, buf, cap, needed)`: a JSON method on a settings owner, for structured data that isn't a setting (the scanner's channel list, the recorder's station label; 3b's network tools). It runs once: when the result doesn't fit, it returns `ZSE_ERR_BUFFER_TOO_SMALL` **after** running, and the caller fetches the kept result with `zse_last_call_result(buf, cap, needed)` (thread-local, valid until the next `zse_call` on that thread). The C# worker always calls on one thread.
  - `zse_select_vfo(vfo)`: makes a VFO the selected one (the existing `selected` flag of `zse_list_vfos`), emits `ZSE_EVT_VFO_CHANGED` for the old and new VFO, and saves `selectedVfo` in `config.json`, restored at `zse_init`.
  - Schema type `"folder"`: a string holding an absolute folder path (drive-letter or UNC, at most 1024 bytes, no NUL, no `..` segment), validated by the registry like `file`. The shell renders a folder picker.
  - Policy: the version number goes up whenever the header gains anything; nothing is removed or changed; the app keeps its exact-match check (1a–1d practice). [A third-party host would need a range check; none exists.]
- **P7 Renderer ABI v2** (Task 5), additive:
  - Bookmark objects gain optional `"priority"` (int 0–9, default 0), `"hint"` (≤ 512 bytes) and keep `"color"`. Chips are placed by priority (highest first), then by x; a chip that would overlap is hidden, as today, so the tuned station (priority 9) and the shown lists (priority by list order, max 5) win the two rows. Hovering a chip shows a card with its name, hint and "Tune here" (the band card's style and button).
  - `ZSR_REQ_SELECT_VFO = 8`: a click (press and release within the drag threshold) on a VFO's chip or passband that isn't the selected one asks the host to select it; a drag still moves it, as today. The host calls `zse_select_vfo`.
  - Unknown bookmark keys are ignored (check `host_data.cpp`; Task 5 makes it so if it isn't), so Lane S can write the new fields before M3. [None.]
- **P8 Recorder** (Tasks 9, 11, 12):
  - The upstream module is ported in place as owner **`Recorder`** (bundled instance name "Recorder", added to `kBundledModules` so `ensureBundledModules` gives existing configs one).
  - Modes: **audio** ("The sound you hear", default) and **baseband** ("The raw radio signal (IQ)"). Audio records the selected receiver's stream (setting `audioStream`, default follows the selected VFO), 16-bit stereo WAV at the stream's rate. Baseband records the IQ stream at the **effective** rate (after decimation), 16-bit by default, and its file name always contains `<Hz>Hz`, so ZeeSDR's File source plays it back at the right frequency.
  - Default folder: **`%USERPROFILE%\ZeeSDR Recordings`** (`SHGetKnownFolderPath(FOLDERID_Profile)` + `ZeeSDR Recordings`), created on first start. Not Documents or Music, because OneDrive's folder backup can redirect those and a baseband hour is about 35 GB. The shell warns once per session when a baseband recording starts in a folder under OneDrive (P9).
  - File names: template `$t_$y-$M-$d_$h-$m-$s_$f_$n` (upstream tokens plus `$n`, the station label the shell passes with `zse_call("Recorder","setLabel",{"text":…})`, sanitised to `[A-Za-z0-9 ._-]`, at most 40 characters; an empty `$n` drops its separator). Example: `audio_2026-11-20_14-03-22_100300000Hz_Radio Hauraki.wav`. A template without `$f` gets `_$f` appended in baseband mode.
  - Limits: a part rolls over to `…_part2.wav` before the WAV 4 GiB limit (data at `0xF0000000` bytes). A sample-rate change (source rate or decimation, or the audio stream's rate) ends the part and starts the next at the new rate. Recording stops, keeping a valid file, when free space falls under 200 MB (checked every 2 s with `GetDiskFreeSpaceExW`), when a write fails, when the source stops or is lost, when the recorded receiver is removed, and at engine shutdown.
  - Start is refused (with `rejectReason`, so `zse_invoke_action` returns `ZSE_ERR_REJECTED` with the sentence) while the source is stopped, when the folder can't be created or written, or with under 200 MB free.
  - UI: a **Record** toggle on the toolbar (red dot, `Ctrl+R`), a status-bar indicator ("● Recording 02:13 · 18 MB", click to stop), and a **Recordings** section (newest 20 files, size, length, Open folder, Play in Windows, Play in ZeeSDR for IQ files). All recorder settings are advanced, so the Simple count stays 10.
  - [`skipSilence` (upstream "ignore silence") is kept as an advanced setting; the WAV writer only pauses writing.]
- **P9 Privacy and the recordings folder.** Recordings never leave the PC; nothing uploads. The OneDrive warning tests the folder against `%OneDrive%`, `%OneDriveConsumer%` and `%OneDriveCommercial%` (full-segment prefix, case-insensitive). The status bar and the Recordings section always show the full folder path, and "Open folder" is one click.
- **P10 Scanner** (Tasks 10, 13, 14), engine-side so timing never waits on the UI:
  - Owner **`Scanner`** (bundled instance "Scanner"). Targets: **list** (channels sent by the shell with `zse_call("Scanner","setChannels",…)`, at most 4096, each `{hz, bandwidthHz?, mode?}`) and **range** (`startHz`–`stopHz` with `stepHz`, upstream's FFT search ported to read the engine's FFT ring instead of the GUI waterfall).
  - The scanned receiver is setting `vfo` (enum of radio instances, default `""` = the selected VFO).
  - "Squelch-based": `levelMode` **auto** (default: the FFT noise floor (20th percentile of the bins in view) + `marginDb`, default 10 dB), **squelch** (the scanned radio's `squelchLevel`, used only while its squelch is on, else auto), **manual** (`level` dBFS). A channel is active when the VFO's `signalDbfs` (list) or the FFT peak in its passband (range) reaches the level.
  - Timing: `dwellMs` (settle after a retune, default 250), `lingerMs` (stay after activity ends, default 2000). Actions: `start`, `stop`, `skip` (move on now), `lockout` (skip this frequency until the scan stops).
  - A full pass with every channel active posts the notice "Every channel is busy — raise the level" and keeps scanning. Channels the source can't reach (outside the band of a fixed-centre recording, outside 0–1e12) are skipped and counted in the notice. A manual tune of the scanned VFO, the source stopping and the VFO's removal stop the scan with a reason.
  - Telemetry: `state` (`idle`/`scanning`/`listening`), `currentHz`, `hit` (`{seq, hz, dbfs, index}`, a new `seq` per hit), `passes`, `notice`.
  - Shell: a Scanner section with "What to scan" (a bookmark list, the band of a preset, or a custom range), Start/Stop, Skip, Lock out, and a hits table (newest 50: time, frequency, name from the station matcher, peak level; click to tune, button to bookmark). It is the §6.3 `table` view, built by the shell.

  [Auto level can stop on strong adjacent FM stations; the margin is an advanced setting and [HW] item 10 tunes the default.]
- **P11 More than one receiver** (Tasks 15–17). The engine supports more radio instances already (`zse_create_instance("radio", …)`); 3a adds selection, persistence and the UI. Receivers are named "Radio", "Radio 2" … "Radio 4" (at most 4: CPU, and the renderer's colours stay distinct). Each has its own audio stream, volume and mute; the Radio section shows the selected receiver's settings; clicking a VFO selects it. **Feasibility gate:** if Task 15 shows two audio streams can't play at once through the RtAudio/WASAPI sink, Tasks 16–17 move to 3b and Task 15 lands only the selection parts; the handoff records it. [Two receivers must sit inside one sample-rate band; the UI says so when "Add receiver" would place it.]
- **P12 CSV.** Header row required, case-insensitive columns: `name` (required), one of `frequency_hz`, `frequency_khz`, `frequency_mhz` or `frequency` (the last parsed with `FrequencyText.TryParse`, so `100.3`, `100.3M` and `100300k` work), optional `mode`, `bandwidth_hz`/`bandwidth_khz`, `list`, `notes`. Delimiter: comma, or semicolon when the header has more semicolons than commas. RFC 4180 quotes. UTF-8 with or without BOM; UTF-16 refused with "Save the file as UTF-8 CSV and try again." Export writes UTF-8 with BOM (Excel opens it correctly), `frequency_mhz` with 6 decimals, the formula guard of the Global Constraints. [None.]
- **P13 Rulings on the rest of the §8 Misc row.** **Discord presence is deferred to Phase 5** as an opt-in setting that is off by default; it publishes what you listen to, which is a privacy choice, and it adds a third-party SDK for little value (owner, 2026-11-20). **Scheduler:** not ported in 3a; upstream's module is unfinished (`misc_modules/scheduler`, task and action headers only); 3b re-checks it. The demo module is never ported.
- **P14 The `folder` setting in the shell.** `SettingType.Folder` and `ControlKind.FolderPath`: a path box, **Browse…** (WinUI `FolderPicker` with the window handle), and **Open** (explorer). Typed paths go through `LocalFilePath` rules (1a: UNC allowed when the user types or picks it). `PresetCatalog`, `SdrppImporter` and list imports never map to a `Folder` setting (tests in Tasks 11).
- **P15 `shell.json` additions** (all clamped by `Sanitize`): `StarterListsOffered` (bool, default false; set when the user dismisses the empty-state offer), `ScanTargetLast` (`{kind: "list"|"preset"|"range", id?, startHz?, stopHz?, stepHz?}` or null), `OneDriveWarned` is per session (not persisted).
- **P16 Beginner copy and presets.** Every new section has an ⓘ explanation in the help pack (`bookmarks.*`, `stationLists.*`, `recorder.*`, `recordings.*`, `scanner.*`, `receivers.*`), a TeachingTip is **not** added (the six 1d tips are enough; a new tip would compete). The scanner's "What to scan" offers the presets' bands (FM broadcast, airband, marine, PMR446/FRS, ham 2 m/70 cm) as ready targets with the preset's mode, bandwidth and step, so no beginner types a range.

## Spec issues found (for the owner)

- §3 "strictly sequential; nothing assumes parallel workstreams": 3a runs two lanes in parallel worktrees on the owner's instruction (P1).
- §8 "frequency manager": rebuilt in the shell; SDR++'s module is not ported, its file format is supported both ways (P2).
- §8 "Discord presence": Phase 5, opt-in, off by default (P13). "Scheduler (if present upstream)": upstream's is unfinished; re-checked in 3b.
- §9 item 3 "Tools" is split into 3a and 3b; rigctl, the IQ exporter, the network sink and server mode are 3b.
- §6.3 `table` view: the scanner's hits table and the bookmark list are shell views. Engine-fed generic custom views stay Phase 4.
- §5.3 "+ Add tool" in the side panel: 3a adds the Recorder, Recordings and Scanner sections directly (collapsed by default, reorderable as every section); a tool picker waits until there are tools to pick (Phase 4 decoders).
- §6.5 security note covers `File` settings; 3a extends it to the new `Folder` type (P14).

## Hooks for 3b

- `zse_call` is the channel for 3b's network modules (rigctl server status, IQ exporter clients, server sessions).
- Bookmarks are shell-owned; a rigctl "go to memory" or a server-side list would need a shell→engine method (P2).
- The scanner's `setChannels` takes a list from anywhere, so a rigctl client or a remote UI can drive it.
- `zse_select_vfo` gives `zeesdr-server` a way to follow the client's VFO.

---

## Shared contracts (written now so both lanes can code against them)

Tasks implement these exactly; bodies are the implementer's.

### Engine ABI v3 (Task 3; C)

```c
/* ABI v3: calls method on a settings owner (module instance or "core"). params_json: JSON text or NULL (= null).
 * Limits: 1 MiB, depth 32, valid UTF-8 (ZSE_ERR_INVALID_ARG). ZSE_ERR_NOT_FOUND: unknown owner or method.
 * Other errors are the method's (ZSE_ERR_REJECTED with a sentence in zse_last_error, ZSE_ERR_OUT_OF_RANGE, ...).
 * The method runs exactly once per call. ZSE_ERR_BUFFER_TOO_SMALL means it ran and its result was kept:
 * fetch it with zse_last_call_result. */
ZSE_API zse_status zse_call(const char* owner, const char* method, const char* params_json,
                            char* buf, size_t cap, size_t* needed);
/* ABI v3: the result of this thread's last zse_call (JSON, "null" when none); same buffer protocol. */
ZSE_API zse_status zse_last_call_result(char* buf, size_t cap, size_t* needed);
/* ABI v3: makes vfo the selected VFO (see zse_list_vfos "selected"); ZSE_EVT_VFO_CHANGED for the old and the new one;
 * saved as "selectedVfo" in config.json and restored by zse_init when that VFO exists. ZSE_ERR_NOT_FOUND: no such VFO.
 * Selecting the selected VFO is ZSE_OK and emits nothing. */
ZSE_API zse_status zse_select_vfo(const char* vfo);
#define ZSE_ABI_VERSION 3u
```

C++ (`engine/zeesdr/methods/method_registry.h`, namespace `zeesdr`, exported with `ZEESDR_API`):

```cpp
using MethodHandler = std::function<zse_status(const nlohmann::json& params, nlohmann::json& result)>;
class MethodRegistry {
public:
    bool registerMethod(const std::string& owner, const std::string& method, MethodHandler h); // false if taken
    void unregisterOwner(const std::string& owner);                                           // all its methods
    zse_status call(const std::string& owner, const std::string& method, const nlohmann::json& params,
                    nlohmann::json& result);   // NOT_FOUND when unknown; catches exceptions -> ZSE_ERR_INTERNAL
    static void rejectReason(std::string message);  // as SettingsRegistry::rejectReason, for ZSE_ERR_REJECTED
};
ZEESDR_API MethodRegistry& methods();
```

### Module contracts (Tasks 9, 10; read by Tasks 11–14)

**Owner `Recorder`** (all `Tier::Advanced`, group `"Recorder"`):

| key | type | values / range | default | notes |
|---|---|---|---|---|
| `mode` | enum | `audio` "The sound you hear", `baseband` "The raw radio signal (IQ)" | `audio` | rejected while recording |
| `folder` | folder | | `%USERPROFILE%\ZeeSDR Recordings` | rejected while recording |
| `audioStream` | enum | `""` "The selected receiver", then each radio instance | `""` | `visibleWhen` `mode=='audio'` |
| `stereo` | bool | | true | audio only |
| `sampleType` | enum | `int16`, `int32`, `float32`, `uint8` (baseband only) | `int16` | |
| `skipSilence` | bool | | false | audio only |
| `nameTemplate` | string | ≤ 200 chars; no `\ / : * ? " < > |` | `$t_$y-$M-$d_$h-$m-$s_$f_$n` | |
| `timezone` | enum | `local`, `utc` | `local` | |
| `start`, `stop` | action | | | refusal sentences below |
| `recording` | bool | readOnly | | telemetry |
| `elapsedSec`, `fileBytes`, `freeBytes` | float/int | readOnly | | telemetry, ≤ 2 per second |
| `filePath` | string | readOnly | | the current part, UTF-8 |
| `levelDb` | float | readOnly | | audio peak, dBFS |
| `lastStop` | string | readOnly | | why the last recording ended (`""` after a user stop) |

Methods: `setLabel {"text": string}` → `null`; `estimate {}` → `{"bytesPerSecond": n}` for the current mode and rate.

Refusal and stop copy (exact; `{folder}`, `{file}` substituted):
- Source stopped: "Press Start first: there's nothing to record while the radio is stopped."
- Folder: "ZeeSDR can't save recordings in “{folder}”. Pick another folder in the Recorder settings."
- Space at start: "There's less than 200 MB free on the drive with “{folder}”. Free up space or pick another folder."
- `lastStop` disk full: "Recording stopped: the drive is almost full. What was recorded is saved in {file}."
- `lastStop` write failed: "Recording stopped: ZeeSDR couldn't write to {file}. Was the drive removed?"
- `lastStop` source: "Recording stopped because the radio stopped. What was recorded is saved in {file}."
- `lastStop` receiver removed: "Recording stopped because its receiver was removed. What was recorded is saved in {file}."

**Owner `Scanner`** (all `Tier::Advanced`, group `"Scanner"`):

| key | type | values / range | default |
|---|---|---|---|
| `target` | enum | `list` "Channels from a list", `range` "A frequency range" | `list` |
| `startHz`, `stopHz` | frequency | 0–1e12, start < stop | 88e6, 108e6 |
| `stepHz` | float | 1 Hz – 10 MHz | 100 000 |
| `vfo` | enum | `""` "The selected receiver", then each radio instance | `""` |
| `levelMode` | enum | `auto`, `squelch`, `manual` | `auto` |
| `marginDb` | float | 3–30 | 10 |
| `level` | float | −150–0 (dBFS), `visibleWhen` `levelMode=='manual'` | −50 |
| `dwellMs` | int | 50–2000 | 250 |
| `lingerMs` | int | 0–10 000 | 2000 |
| `passbandRatio` | float | 1–100 (%) | 10 |
| `start`, `stop`, `skip`, `lockout` | action | | |
| `state`, `currentHz`, `hit`, `passes`, `notice` | readOnly | see P10 | |

Methods: `setChannels {"channels": [{"hz", "bandwidthHz"?, "mode"?}]}` → `{"accepted": n, "rejected": n}` (rejected: non-finite, ≤ 0, > 1e12, unknown mode; at most 4096 kept); `clearLockouts {}` → `null`. Start with target `list` and no channels is refused: "Choose what to scan first: a bookmark list or a band."

### Shell (C#; Tasks 1–2, 4, 11, 13, 16)

```csharp
namespace ZeeSDR.Shell.Waterfall;
public sealed record Bookmark(string Name, double FrequencyHz, double? BandwidthHz, string? Mode, string List, string? Notes = null);

namespace ZeeSDR.Shell.Storage;
public sealed record BookmarkList(string Name, bool Shown, IReadOnlyList<Bookmark> Bookmarks, string? Color = null);
// BookmarkStore gains (each returns false and changes nothing when invalid, missing, a duplicate or over a cap):
//   bool CreateList(string name, string? color); bool RenameList(string from, string to); bool DeleteList(string name);
//   bool SetListShown(string name, bool shown); bool SetListColor(string name, string? color);
//   bool Update(Bookmark existing, Bookmark updated);  // may move it to another list
//   int  AddList(BookmarkList list, bool replaceExisting); // starter lists, finder; returns bookmarks added
//   BookmarkList? GetList(string name);

namespace ZeeSDR.Shell.Bookmarks;
public enum BookmarkFileFormat { ZeeSdr, SdrppFrequencyManager, Csv }
public sealed record BookmarkImport(IReadOnlyList<BookmarkList> Lists, IReadOnlyList<string> Warnings, int Skipped);
public sealed class BookmarkFileException(string message) : Exception(message);
public static class BookmarkFiles
{
    public const long MaxFileBytes = 4L << 20;
    public static BookmarkFileFormat? Detect(string fileName, ReadOnlySpan<byte> head);
    public static BookmarkImport Read(string path, string fallbackListName);            // BookmarkFileException
    public static BookmarkImport Parse(string text, BookmarkFileFormat format, string fallbackListName);
    public static string Write(IReadOnlyList<BookmarkList> lists, BookmarkFileFormat format);
}
public static class RadioModes { public static IReadOnlySet<string> All { get; } /* WFM NFM AM DSB USB LSB CW RAW */ }
public sealed record StarterList(string Id, string Title, string Description, IReadOnlyList<string> Regions, BookmarkList List);
public sealed class StarterListCatalog { public static Task<StarterListCatalog> LoadAsync(string dir, Action<string> log);
    public IReadOnlyList<StarterList> For(string region); }   // region-tagged first, then the rest, by title
public enum StationSource { None, Rds, Bookmark }
public sealed record StationMatch(Bookmark Bookmark, double DistanceHz);
public sealed class StationMatcher
{
    public StationMatcher(IReadOnlyList<BookmarkList> lists);                 // snapshot; rebuild on store Changed
    public StationMatch? Match(double tunedHz, string? radioMode);
    public static double ToleranceHz(Bookmark b, string? radioMode);         // P3 table
}

namespace ZeeSDR.Shell.Engine;   // IEngineClient gains (Task 11; FakeEngine implements them)
//   Task<EngineResult<string>> CallAsync(string owner, string method, string? paramsJson);
//   Task<EngineResult> SelectVfoAsync(string vfo);
//   Task<EngineResult> CreateInstanceAsync(string module, string instance);
//   Task<EngineResult> DeleteInstanceAsync(string instance);

namespace ZeeSDR.Shell.Recording;
public sealed record RecordingFile(string Path, string Name, RecordingKind Kind, double? FrequencyHz, DateTimeOffset When,
    long Bytes, TimeSpan? Length, bool Readable);
public enum RecordingKind { Audio, Baseband, Unknown }
public static class RecordingsCatalog { public static IReadOnlyList<RecordingFile> List(string folder, int max, Action<string> log); }
public static class WavHeader { public static (int Rate, int Channels, int Bits, long DataBytes)? Read(Stream s); }
public static class OneDrive { public static bool Contains(string folder, Func<string, string?> env); }

namespace ZeeSDR.Shell.Scanning;
public enum ScanTargetKind { List, Preset, Range }
public sealed record ScanTarget(ScanTargetKind Kind, string? Id, double StartHz, double StopHz, double StepHz, string? Mode, double? BandwidthHz);
public sealed record ScanHit(DateTimeOffset When, double Hz, double Dbfs, string? Name);
public sealed record FoundStation(double Hz, string Name, bool FromRds, double PeakDbfs);
```

## File Structure

```
Lane N
engine/zeesdr/abi/{zeesdr_engine.h,engine_abi.cpp}                                    MODIFY (T3)
engine/zeesdr/methods/{method_registry.h,method_registry.cpp}                         CREATE (T3)
engine/zeesdr/settings/{descriptor.h,registry.cpp,lint.cpp}                           MODIFY (T3: Folder)
engine/zeesdr/{engine.cpp,engine_vfo.cpp,engine_internal.h,CMakeLists.txt}            MODIFY (T3 select/persist; T9–T10 bundled modules; T15)
engine/sdrpp/misc_modules/recorder/src/{main.cpp,recorder_logic.h}                    MODIFY/CREATE (T9)
engine/sdrpp/misc_modules/scanner/src/{main.cpp,scan_logic.h}                         MODIFY/CREATE (T10)
engine/CMakeLists.txt  engine/tests/CMakeLists.txt  docs/upstream-sync.md             MODIFY (T3, T9, T10)
engine/tests/{test_abi_v3.cpp,test_recorder_logic.cpp,test_recorder.cpp,
              test_scan_logic.cpp,test_scanner.cpp,test_receivers.cpp}                CREATE (T3, T9, T10, T15)
engine/tests/{abi_c_compile.c,test_registry.cpp,test_lint.cpp}                        MODIFY (T3)
render/include/zeesdr_render.h  render/src/abi/render_abi.cpp                         MODIFY (T5)
render/src/core/{host_data.h,host_data.cpp,interaction.h,interaction.cpp,layout.h}    MODIFY (T5)
render/src/gpu/{text_layer.cpp,renderer.cpp}  render/tests/{test_host_data.cpp,test_interaction.cpp,test_overlays.cpp,golden/*}  MODIFY (T5)
app/src/ZeeSDR.Native/Interop/{ZseApi.cs,ZsrApi.cs,NativeVersions.cs}                 MODIFY (T3, T5: ABI touch only)
app/src/ZeeSDR.App/Composition/ShellComposition.cs                                    MODIFY (T3, T5: constants only)

Lane S
app/src/ZeeSDR.Shell/
   Waterfall/Bookmark.cs (T1)  Storage/BookmarkStore.cs (T1)  Storage/AppSettings.cs (T7, T13)
   Bookmarks/  BookmarkFiles.cs CsvCodec.cs SdrppFrequencyManagerFormat.cs ZeeSdrListFormat.cs RadioModes.cs NameSanitizer.cs (T2)
               StarterListCatalog.cs (T6)  StationMatcher.cs (T4)
   Import/SdrppImporter.cs (T2: uses SdrppFrequencyManagerFormat)  Import/SdrppMaps.cs (T2: DemodIndex)
   Palette/PaletteProvider.cs (T6 hints; T7 palette actions)  Presets/RegionBandPlan.cs (T6)
   Waterfall/band-hints.en-US.json BandHints.cs (T6)
   Settings/AppDisplaySchema.cs (T4 stationNames)  Settings/SchemaParser.cs SettingDescriptor.cs ControlKindMapper.cs (T11 Folder)
   Settings/SectionMapper.cs (T11, T13, T16)
   Engine/IEngineClient.cs (T11)  Help/help.en-US.json HelpKeys.cs (T4, T6, T7, T11, T13, T16)
   Recording/  RecordingFile.cs RecordingsCatalog.cs WavHeader.cs OneDrive.cs (T11)
   Scanning/   ScanTarget.cs ScanTargets.cs FmStationFinder.cs (T13)
   ViewModels/ BookmarksViewModel.cs (T7) BookmarkEditorViewModel.cs BookmarkListsViewModel.cs (T7)
               RecorderViewModel.cs (T11) ScannerViewModel.cs (T13) ReceiversViewModel.cs (T16) MainViewModel.cs (T4, T11, T16)
app/src/ZeeSDR.Native/Engine/EngineHost.cs (T11)  Render/RendererHost.cs (T4 bookmark fields; T17 SELECT_VFO)
app/src/ZeeSDR.App/
   Views/  BookmarksSection.xaml(.cs) BookmarkEditDialog.xaml(.cs) BookmarkListsDialog.xaml(.cs) StarterListsDialog.xaml(.cs) (T8)
           RecordingsSection.xaml(.cs) (T12)  ScannerSection.xaml(.cs) FindStationsDialog.xaml(.cs) (T14)  ReceiversBar.xaml(.cs) (T17)
           SidePanel.xaml(.cs) (T8, T12, T14)
   Controls/ SettingRow.xaml(.cs) FolderPathControl.xaml(.cs) (T12)
   MainWindow.xaml(.cs) AutomationIds.cs Composition/ShellComposition.cs SelfTest/SelfTestRunner.cs (T8, T12, T14, T17)
   ZeeSDR.App.csproj NativeBinaries.targets (T6: stationlists\, bandplans\new-zealand.json)
stationlists/*.json (T6)   bandplans/new-zealand.json (T6)   scripts/package.ps1 (T6: copy both folders, required-file list)
app/tests/ZeeSDR.Shell.Tests/  BookmarkStoreTests.cs (T1) BookmarkFilesTests.cs (T2) StationMatcherTests.cs (T4)
   StarterListCatalogTests.cs BandHintsTests.cs (T6) BookmarksViewModelTests.cs BookmarkEditorViewModelTests.cs (T7)
   RecordingsCatalogTests.cs RecorderViewModelTests.cs (T11) ScannerViewModelTests.cs FmStationFinderTests.cs (T13)
   ReceiversViewModelTests.cs (T16) MainViewModelTests.cs (T4, T16) Fakes/FakeEngine.cs (T11)
   Fixtures/lists/** (T2)  Fixtures/schema-v3.json (T11 regen)  Fixtures/recordings/** (T11)
app/tests/ZeeSDR.App.Tests/  UiBookmarksTests.cs (T8) UiRecorderTests.cs (T12) UiScannerTests.cs (T14) UiReceiversTests.cs (T17)
   SelfTestTests.cs UiSession.cs (modify)
README.md  docs/superpowers/phase3a-handoff.md  docs/superpowers/plans/ROADMAP.md  docs/INSTALL.md (T18)
```

---

## Run order and lanes

`[engine]` and `[renderer]` tasks are Lane N (C++, worktree `phase3a-native`). `[shell]` (C#, no WinUI) and `[app]` (WinUI) tasks are Lane S (worktree `phase3a-shell`). Within a lane, run tasks in the order listed. "After M*n*" means merge `phase3a-native` into `phase3a-shell` first (P1).

| # | Lane | Task | Depends on |
|---|---|---|---|
| 1 | S [shell] | Bookmark store v2: list operations, colour, notes | — |
| 2 | S [shell] | List files: SDR++ JSON, ZeeSDR JSON, CSV import and export | 1 |
| 3 | N [engine] | Engine ABI v3: `zse_call`, `zse_select_vfo`, `folder` type | — |
| 4 | S [shell] | Station matcher, station label, waterfall label data | 1 |
| 5 | N [renderer] | Renderer ABI v2: label priority and hover card, select-VFO request | — (after 3 in the lane) |
| 6 | S [shell] | Starter lists, New Zealand band plan, band hints | 2 |
| 7 | S [shell] | Bookmarks view-models v2 and palette actions | 1, 2, 4, 6 |
| 8 | S [app] | Bookmarks UI v2, dialogs, import/export, toolbar station label | 7 (**station list complete**) |
| 9 | N [engine] | Recorder module on descriptors | 3 |
| 10 | N [engine] | Scanner module on descriptors | 3 |
| 11 | S [shell] | Engine client v3, `Folder` settings, recorder view-model, recordings catalog | M1 (3) |
| 12 | S [app] | Recorder UI: toolbar, status bar, Recordings section, folder control | 11; M2 (9) for its integration steps |
| 13 | S [shell] | Scanner view-model, scan targets, FM station finder | 7, 11 |
| 14 | S [app] | Scanner UI and Find FM stations dialog | 13; M2 (10) for its integration steps |
| 15 | N [engine] | Receivers: selection persistence, stream and enum upkeep, removal rules | 3, 9, 10 |
| 16 | S [shell] | Receivers view-model, Radio section follows the selected receiver | 11 |
| 17 | S [app] | Receivers UI, chip click selects, per-receiver audio | 16; M3 (5, 15) |
| 18 | S [all] | Docs, handoff, final verification | all; final merge |

Lane N runs 3 → 5 → 9 → 10 → 15 while Lane S runs 1 → 2 → 4 → 6 → 7 → 8 → 11 → 12 → 13 → 14 → 16 → 17 → 18. If Lane N finishes first it reviews Lane S's open batch; if Lane S reaches Task 12's integration steps before M2, it does Tasks 13's shell work first and returns.

---

### Task 1: [shell] Bookmark store v2 — list operations, colour, notes

**Files:**
- Modify: `app/src/ZeeSDR.Shell/Waterfall/Bookmark.cs`, `app/src/ZeeSDR.Shell/Storage/BookmarkStore.cs`
- Test: `app/tests/ZeeSDR.Shell.Tests/BookmarkStoreTests.cs`

**Interfaces:**
- Produces: `Bookmark.Notes`, `BookmarkList.Color` and the `BookmarkStore` methods of the Shared contracts. File format version 2: each list may carry `"color"` (`#RRGGBB`), each bookmark `"notes"` (≤ 500 characters). Version 1 files load unchanged; a file with `version` > 2 is read for what it understands and backed up before the first save (the existing "lossy" path).
- Rules: list names compare case-insensitively (as now); `RenameList` to a name another list has is refused (no implicit merge); `DeleteList` removes the list and its bookmarks; `Update` keeps the bookmark's position and refuses an update that would duplicate another bookmark (same name, within 1 Hz) in the target list; `AddList(list, replaceExisting: false)` merges like `MergeImported`, `true` replaces that list's bookmarks and keeps its position. Every method raises `Changed` once per effective change and saves through the existing write chain.

- [ ] **Step 1: Write the failing tests:**
  - `BookmarkStore.CreateRenameDeleteList`: create "Marine" (colour `#F59E0B`) → `Lists` has it shown with that colour; rename to "Boats" → old name gone; rename to an existing name → false; delete → its bookmarks are gone and `Shown` drops them.
  - `BookmarkStore.SetListShownHidesFromShown`: a hidden list's bookmarks leave `Shown` but stay in `Lists`; the setting survives a reload.
  - `BookmarkStore.UpdateKeepsPositionAndMovesLists`: update the 2nd of 3 bookmarks (new name, frequency, notes) → still 2nd; update with `List` "Other" → moved to the end of "Other" (created); an update colliding with an existing bookmark → false, nothing changed.
  - `BookmarkStore.AddListReplaceKeepsPosition`: lists A, B, C; `AddList(B', true)` → order A, B, C with B's bookmarks replaced; `AddList(D, false)` → appended.
  - `BookmarkStore.Version2RoundTrips` and `BookmarkStore.Version1StillLoads` (a 1c fixture string) and `BookmarkStore.NewerVersionBacksUpBeforeSave`.
  - `BookmarkStore.InvalidColourRefused`: `SetListColor("A", "red")` → false; `null` clears.
  - `BookmarkStore.ChangedRaisedOncePerEffectiveChange`: a no-op `SetListShown` raises nothing.
- [ ] **Step 2: Run** `scripts/test-app.ps1 -Filter "FullyQualifiedName~BookmarkStore"` → FAIL.
- [ ] **Step 3: Implement.** `MutableList` gets settable `Shown` and `Color`; colours are validated by a `^#[0-9A-Fa-f]{6}$` check; notes are cleaned and clipped like names (same `Clean`/`Clip`, 500 characters).
- [ ] **Step 4: Run** the filter → PASS; then `-Filter "FullyQualifiedName~Bookmark"` (view-model and import tests still pass).
- [ ] **Step 5: Commit:** `feat(bookmarks): list create/rename/delete/show/colour, edit in place, notes (bookmarks.json v2)`

### Task 2: [shell] List files — SDR++ JSON, ZeeSDR JSON, CSV import and export

**Files:**
- Create: `app/src/ZeeSDR.Shell/Bookmarks/{BookmarkFiles.cs,CsvCodec.cs,SdrppFrequencyManagerFormat.cs,ZeeSdrListFormat.cs,RadioModes.cs,NameSanitizer.cs}`, `app/tests/ZeeSDR.Shell.Tests/BookmarkFilesTests.cs`, `app/tests/ZeeSDR.Shell.Tests/Fixtures/lists/{sdrpp-fm.json,zeesdr-two-lists.json,excel-semicolon.csv,utf16.csv,formulas.csv,huge-names.json}`
- Modify: `app/src/ZeeSDR.Shell/Import/SdrppImporter.cs` (`ReadBookmarks` calls `SdrppFrequencyManagerFormat.Parse`), `app/src/ZeeSDR.Shell/Import/SdrppMaps.cs` (`DemodIndex(string mode)`), `app/tests/ZeeSDR.Shell.Tests/SdrppImporterTests.cs` (unchanged expectations)

**Interfaces:**
- Consumes: Task 1 types.
- Produces: `BookmarkFiles` (Shared contracts), with:
  - **ZeeSDR list format** `zeesdr-bookmarks/1`: `{"schema": "zeesdr-bookmarks/1", "lists": [{"name", "color"?, "description"?, "regions"? [ISO-2], "bookmarks": [{"name", "frequency" (Hz), "bandwidth"? (Hz), "mode"?, "notes"?}]}]}`. Unknown fields are ignored on read. `Write` emits only these fields.
  - **SDR++ frequency manager** (`frequency_manager_config.json`): read as today (lists object → `bookmarks` object keyed by name; `frequency`, `bandwidth`, `mode` index via `SdrppMaps.DemodName`; `showOnWaterfall`). Write: `{"lists": {"<list>": {"showOnWaterfall": bool, "bookmarks": {"<name>": {"frequency", "bandwidth", "mode"}}}}, "selectedList": "<first list>", "bookmarkDisplayMode": 1}`. A bookmark without a mode is written as NFM's index with bandwidth 12 500 only when it has no bandwidth either (SDR++ needs both); duplicate names in one list become `Name (2)`, `Name (3)`. `bandwidth` defaults to the mode's default (WFM 150 000, NFM 12 500, AM 10 000, DSB 4 600, USB/LSB 2 800, CW 200, RAW 0) when missing.
  - **CSV** as P12.
  - `Detect`: by extension (`.csv` → Csv) and, for `.json`, `"schema": "zeesdr-bookmarks/1"` → ZeeSdr, a top-level `"lists"` object → SdrppFrequencyManager; anything else null ("This file isn't a bookmark list ZeeSDR knows. It reads ZeeSDR lists, SDR++ frequency manager files and CSV files.").
  - Every name and notes value passes `NameSanitizer.Clean` (control and bidi characters removed, unpaired surrogates → U+FFFD, trimmed, clipped). Modes outside `RadioModes.All` become null with one warning per file.

- [ ] **Step 1: Write the failing tests** (`BookmarkFilesTests`):
  - `BookmarkFiles.SdrppRoundTrip`: `sdrpp-fm.json` (3 lists, modes WFM/NFM/AM) → parse → write SDR++ → parse again → same names, frequencies (±0), modes, shown flags.
  - `BookmarkFiles.SdrppDuplicateNamesDisambiguatedOnWrite`: two "Base" in one list → `Base`, `Base (2)`.
  - `BookmarkFiles.SdrppBadModeAndFrequencySkipped`: mode 99 → mode null + warning; frequency `1e300`, `-5`, `"x"` → skipped, `Skipped == 3`.
  - `BookmarkFiles.ZeeSdrRoundTrip` (colour, notes, regions read; `Write` → identical lists).
  - `BookmarkFiles.CsvColumnsAndUnits`: `frequency_mhz` `100.3` → 100 300 000; `frequency_khz` `7100` → 7 100 000; `frequency` `100.3M` and `100300k` → 100 300 000; `bandwidth_khz` 200 → 200 000; missing `list` column → fallback list name.
  - `BookmarkFiles.CsvSemicolonAndQuotes`: `excel-semicolon.csv` (`;`, `"Hauraki; Auckland"`, a doubled `""` quote, BOM) → 3 rows, names exact.
  - `BookmarkFiles.CsvRefusesUtf16` (`utf16.csv` → `BookmarkFileException` with "UTF-8") and `BookmarkFiles.CsvRefusesOversizedFile` (a 4 MiB + 1 byte file → exception "too large", nothing read).
  - `BookmarkFiles.CsvExportNeutralisesFormulas`: names `=HYPERLINK("x")`, `+1`, `-2`, `@a` → each cell starts `'`; a plain name is unchanged; re-importing the export strips nothing else.
  - `BookmarkFiles.NamesLoseControlAndBidiCharacters`: `huge-names.json` with U+202E, U+0007 and a 300-character name → cleaned and clipped to 200.
  - `BookmarkFiles.DetectFormats` (each fixture, plus a random JSON object → null).
  - `BookmarkFiles.CapsAt16384`: 20 000 rows → 16 384 kept, one warning naming the cap.
  - Existing `SdrppImporterTests` pass unchanged (the importer now delegates).
- [ ] **Step 2: Run** `-Filter "FullyQualifiedName~BookmarkFiles|FullyQualifiedName~SdrppImporter"` → FAIL.
- [ ] **Step 3: Implement.** `Read` checks the size before reading (`FileInfo.Length`, then a bounded read via `AtomicFile.ReadAllTextBounded`), refuses UTF-16/32 BOMs, and never throws anything but `BookmarkFileException`.
- [ ] **Step 4: Run** the filter → PASS.
- [ ] **Step 5: Commit:** `feat(bookmarks): import and export lists as ZeeSDR JSON, SDR++ frequency manager JSON and CSV`

### Task 3: [engine] Engine ABI v3 — `zse_call`, `zse_select_vfo`, `folder` type

**Files:**
- Create: `engine/zeesdr/methods/{method_registry.h,method_registry.cpp}`, `engine/tests/test_abi_v3.cpp`
- Modify: `engine/zeesdr/abi/{zeesdr_engine.h,engine_abi.cpp}`, `engine/zeesdr/settings/{descriptor.h,registry.cpp,lint.cpp}`, `engine/zeesdr/{engine.cpp,engine_vfo.cpp,engine_internal.h,CMakeLists.txt}`, `engine/tests/{CMakeLists.txt,abi_c_compile.c,test_registry.cpp,test_lint.cpp}`, any test pinning the ABI number (Grep `ZSE_ABI_VERSION\|abi_version() == 2` under `engine/tests` and `engine/tests/install_consumer`)
- Modify (cross-lane ABI touch, P1): `app/src/ZeeSDR.Native/Interop/ZseApi.cs` (three `LibraryImport`s), `app/src/ZeeSDR.Native/Interop/NativeVersions.cs` (doc "3"), `app/src/ZeeSDR.App/Composition/ShellComposition.cs` (`EngineAbi = 3`), and any app test pinning `2` (Grep `EngineAbi` under `app/tests`)

**Interfaces:**
- Produces: the ABI v3 block and `MethodRegistry` of the Shared contracts; `SettingType::Folder` (schema `"folder"`); `"selectedVfo"` in `config.json`.
- `Folder` validation in `SettingsRegistry::set`: a JSON string, ≤ 1024 bytes, valid UTF-8, no NUL, absolute (`^[A-Za-z]:\\` or `^\\\\[^\\]+\\[^\\]+`), no `..` path segment; otherwise `ZSE_ERR_OUT_OF_RANGE`. Lint: a `Folder` setting may not be `readOnly` and has no `fileExtensions`.
- Owners' methods are unregistered with the owner (module destructors call `methods().unregisterOwner(name)` next to `settings().unregisterOwner`); `docs/module-porting.md` gains a "Module methods (ABI v3)" section (when to use a method instead of a setting: structured data, no persistence of its own, no panel row).

- [ ] **Step 1: Write the failing tests** (`test_abi_v3.cpp` in `zeesdr_module_tests`, plus pure cases in `test_registry.cpp`):
  - `AbiV3.VersionIsThree`: `zse_abi_version() == 3`.
  - `AbiV3.CallUnknownOwnerOrMethodNotFound`; `AbiV3.CallBadJsonInvalidArg` (`"{"`, depth 33, 1 MiB + 1, invalid UTF-8).
  - `AbiV3.CallRunsOnceAndKeepsResultWhenBufferTooSmall`: a test-registered method that counts calls and returns a 300-byte string; `zse_call` with `cap` 16 → `BUFFER_TOO_SMALL`, `needed` 303; `zse_last_call_result` with a big buffer → the string; the counter is 1.
  - `AbiV3.CallRejectReasonReachesLastError`: a method that calls `rejectReason("Nope.")` and returns `ZSE_ERR_REJECTED` → `zse_last_error()` == "Nope.".
  - `AbiV3.CallMethodThrowingIsInternal` (the engine survives).
  - `AbiV3.SelectVfoEmitsAndPersists`: create a second radio instance "Radio 2" (the test deletes it afterwards); `zse_select_vfo("Radio 2")` → `VFO_CHANGED` for both with the flags swapped; `config.json` has `selectedVfo == "Radio 2"`; selecting it again emits nothing; `zse_select_vfo("nope")` → `NOT_FOUND`.
  - `AbiV3.SelectedVfoRestoredAtInit`: pure, in `zeesdr_tests` (the restore helper takes the loaded config and the VFO list; an absent VFO leaves the default).
  - `Registry.FolderValidation` (pure): accepts `C:\Rec`, `\\nas\share\rec`; refuses `rec`, `C:\a\..\b`, an embedded NUL, 1025 bytes, a number.
  - `Lint.FolderRules`.
  - `AbiCCompile` still compiles the header as C11 (`abi_c_compile.c` calls the three new functions).
- [ ] **Step 2: Run** `ctest --test-dir build/all-x64-debug -j 2 -R "AbiV3|Registry|Lint|AbiCCompile"` → FAIL.
- [ ] **Step 3: Implement.** `zse_call` and `zse_last_call_result` take the API mutex like other calls; the kept result is a `thread_local std::string`. `zse_select_vfo` goes through `vfos().select` and the config save path `vfoOffsets` already uses. The app-side imports are declared but not yet called (Task 11 calls them); the app builds and its tests pass with the new constant.
- [ ] **Step 4: Run** the whole CTest suite (`-j 2`) → PASS; `scripts/build-app.ps1 -Configuration Debug` and `scripts/test-app.ps1 -Filter "FullyQualifiedName~SelfTest|FullyQualifiedName~EngineHost"` → PASS (the startup ABI check accepts 3).
- [ ] **Step 5: Commit:** `feat(engine): ABI v3 — zse_call module methods, zse_select_vfo, folder settings`

### Task 4: [shell] Station matcher, station label, waterfall label data

**Files:**
- Create: `app/src/ZeeSDR.Shell/Bookmarks/StationMatcher.cs`, `app/tests/ZeeSDR.Shell.Tests/StationMatcherTests.cs`
- Modify: `app/src/ZeeSDR.Shell/ViewModels/MainViewModel.cs` (`StationLabel`, `StationLabelSource`, `StationLabelTooltip`; push bookmark priority/colour/hint), `app/src/ZeeSDR.Shell/Waterfall/IWaterfall.cs` (`SetBookmarks(IReadOnlyList<WaterfallBookmark>)`), `app/src/ZeeSDR.Shell/Waterfall/DeferredWaterfall.cs`, `app/src/ZeeSDR.Native/Render/RendererHost.cs` (writes `color`, `priority`, `hint`), `app/src/ZeeSDR.Shell/Settings/AppDisplaySchema.cs` (`stationNames`), `app/src/ZeeSDR.Shell/Help/{help.en-US.json,HelpKeys.cs}` (`station` toolbar text covers both sources), `app/tests/ZeeSDR.Shell.Tests/{MainViewModelTests.cs,AppDisplaySchemaTests.cs,Fakes/FakeWaterfall.cs}`

**Interfaces:**
- Consumes: Task 1 (`BookmarkList.Color`, `Notes`).
- Produces:
  - `StationMatcher` (Shared contracts), P3 rules, O(log n) per `Match` over a frequency-sorted array.
  - `public sealed record WaterfallBookmark(string Name, double FrequencyHz, string? Color, int Priority, string? Hint);` in `Waterfall`. `MainViewModel` builds it from `BookmarkStore.Shown`: colour = list colour (default Signal cyan `#22D3EE`), priority = 9 for the bookmark `StationMatcher` matched, else `max(0, 5 − listIndexAmongShown)`, hint = notes, else "In your list ‘{list}’" (help-pack template `stationLists.chipHint`).
  - `MainViewModel.StationLabel` (string?), `StationLabelSource` (`StationSource`), `StationLabelTooltip` (string?): recomputed on tune, mode change, store `Changed`, RDS change and `app.display/stationNames` change; RDS first (P3).
  - `app.display/stationNames`: bool, advanced, group "Labels", default true, full help.

- [ ] **Step 1: Write the failing tests:**
  - `StationMatcher.NearestWithinTolerance`: bookmarks 100.0 MHz WFM and 100.4 MHz WFM; tuned 100.03 → 100.0; tuned 100.38 → 100.4; tuned 100.2 → null (`StationMatcher.NothingBetweenStations`).
  - `StationMatcher.ToleranceTable`: the P3 values per mode, bandwidth halving and the 100 kHz cap, RAW exact within 1 Hz.
  - `StationMatcher.ShownListsWinTies`: same frequency in hidden list A (first) and shown list B → B.
  - `StationMatcher.ManyBookmarksFast`: 16 384 bookmarks, 10 000 matches < 1 s.
  - `MainViewModel.StationLabelFromBookmarkWithoutRds`: running, WFM, no rdsPS, tuned onto a bookmark → label = name, source Bookmark, at once (no hold).
  - `MainViewModel.StationLabelPrefersRdsAndKeepsBookmarkInTooltip`: rdsPS "HAURAKI" arrives → label "HAURAKI", source Rds, tooltip contains the bookmark's name and list.
  - `MainViewModel.StationLabelFollowsBookmarkRename` and `…FollowsBookmarkDelete`.
  - `MainViewModel.StationLabelOffWhenSettingOff`.
  - `MainViewModel.WaterfallBookmarksCarryPriorityColourHint`: `FakeWaterfall` receives priority 9 for the matched one, list colours, and the notes hint.
  - `MainViewModel.StationLabelWhileStopped`: stopped → label still names a bookmark at the tuned frequency (it's your list, not a broadcast); RDS cleared as today.
- [ ] **Step 2: Run** `-Filter "FullyQualifiedName~StationMatcher|FullyQualifiedName~MainViewModel|FullyQualifiedName~AppDisplaySchema"` → FAIL.
- [ ] **Step 3: Implement.** The matcher is rebuilt on `BookmarkStore.Changed` (UI thread; the list is at most 16 384). `RendererHost` writes the three optional fields; until M3 the v1 renderer ignores or rejects them — check `render/src/core/host_data.cpp` `parseBookmarks`: if it rejects unknown keys, write them only when `NativeVersions.RendererAbi() >= 2` and say so in the commit.
- [ ] **Step 4: Run** the filter → PASS; `-Filter "FullyQualifiedName~RendererHost"` (Native) → PASS.
- [ ] **Step 5: Commit:** `feat(stations): name the tuned station from your lists when there is no RDS; label data for the waterfall`

### Task 5: [renderer] Renderer ABI v2 — label priority and hover card, select-VFO request

**Files:**
- Modify: `render/include/zeesdr_render.h` (`ZSR_ABI_VERSION 2u`, `ZSR_REQ_SELECT_VFO = 8`, bookmark JSON doc), `render/src/abi/render_abi.cpp`, `render/src/core/{host_data.h,host_data.cpp,interaction.h,interaction.cpp,layout.h}`, `render/src/gpu/{text_layer.cpp,renderer.cpp}`, `render/tests/{test_host_data.cpp,test_interaction.cpp,test_overlays.cpp,test_abi_basics.cpp,abi_c_compile.c}`, `render/tests/golden/*` (only the images the commit lists)
- Modify (cross-lane ABI touch, P1): `app/src/ZeeSDR.Native/Interop/ZsrApi.cs` (the request-kind constant), `app/src/ZeeSDR.App/Composition/ShellComposition.cs` (`RendererAbi = 2`), any app test pinning 1

**Interfaces:**
- Produces (P7): bookmark objects `{"name", "frequency", "color"?, "priority"? (int 0–9; out of range → `ZSR_ERR_PARSE`), "hint"? (≤ 512 bytes, cut at a UTF-8 boundary)}`; unknown keys ignored. Placement: in-view chips sorted by priority descending, then x; each takes the first of the 2 rows where it overlaps no chip placed before it; the rest hide. Hovering a chip ≥ 400 ms shows the hover card (name, hint, "Tune here"); "Tune here" sends `ZSR_REQ_TUNE` with the chip's frequency (the chip click already does; the card button is the keyboard-free path). `ZSR_REQ_SELECT_VFO` with `vfo` = the name, sent on press+release within the existing drag threshold over a non-selected VFO's chip or passband; no request for the selected one.
- The host handler in the app ignores kind 8 until Task 17.

- [ ] **Step 1: Write the failing tests:**
  - `HostData.BookmarkPriorityAndHintParsed`, `HostData.BookmarkPriorityOutOfRangeRefused`, `HostData.BookmarkUnknownKeysIgnored`.
  - `Layout.HigherPriorityChipWinsOverlap`: two chips 5 px apart, priorities 0 and 9, one free row → only the priority-9 chip is placed, whichever x is lower.
  - `Interaction.ChipHoverShowsCardWithTuneHere` (the card's button sends TUNE with the chip's Hz).
  - `Interaction.ClickOnOtherVfoSendsSelect`: two VFOs, the second not selected; press+release on its passband → exactly one `SELECT_VFO` "Radio 2", no `VFO_OFFSET`. A drag beyond the threshold → `VFO_OFFSET` only. A click on the selected VFO → nothing.
  - `Overlays.ChipColoursAndPriorityGolden` (new golden: three coloured chips, the priority one placed).
  - `AbiBasics.VersionIsTwo`.
- [ ] **Step 2: Run** `ctest -j 2 -R "HostData|Layout|Interaction|Overlays|AbiBasics"` → FAIL.
- [ ] **Step 3: Implement.** The chip card reuses the band hover card's layout and button hit-testing.
- [ ] **Step 4: Run** the whole render suite → PASS (goldens change only where listed); build the app and run `-Filter "FullyQualifiedName~Renderer"` → PASS.
- [ ] **Step 5: Commit:** `feat(render): ABI v2 — bookmark label priority, colour and hover card; click selects a VFO`

### Task 6: [shell] Starter lists, New Zealand band plan, band hints

**Files:**
- Create: `stationlists/{marine-vhf.json,uhf-cb-nz-au.json,pmr446.json,frs-gmrs-us.json,cb-27mhz.json,noaa-weather-us.json,time-signals.json,aviation-emergency.json,aprs-and-iss.json}`, `bandplans/new-zealand.json`, `app/src/ZeeSDR.Shell/Bookmarks/StarterListCatalog.cs`, `app/src/ZeeSDR.Shell/Waterfall/{BandHints.cs,band-hints.en-US.json}` (embedded resource), `app/tests/ZeeSDR.Shell.Tests/{StarterListCatalogTests.cs,BandHintsTests.cs}`
- Modify: `app/src/ZeeSDR.Shell/Palette/PaletteProvider.cs` (`BandPlanCatalog` applies `BandHints` to bands without a hint), `app/src/ZeeSDR.Shell/Presets/RegionBandPlan.cs` (`"NZ" → "New Zealand"`), `app/src/ZeeSDR.Shell/ZeeSDR.Shell.csproj` (embedded hints), `app/NativeBinaries.targets` (copy `stationlists\*.json` and `bandplans\*.json` from the repo root folders), `app/src/ZeeSDR.Shell/Storage/AppPaths.cs` (`StationListsDir` beside the exe is passed in, not a user folder), `scripts/package.ps1` (copy both, add them to the required-file list), `app/tests/ZeeSDR.Shell.Tests/{BandPlanCatalogTests.cs,PresetApplierTests.cs}` (`RegionBandPlan.EveryMappedNameExists` covers NZ)

**Interfaces:**
- Consumes: Task 2 (`ZeeSdrListFormat`), the existing `BandPlanCatalog`.
- Produces: `StarterListCatalog` (Shared contracts; reads with the Task 2 limits, at most 32 files, skips reparse points); `BandHints.For(string? type, string name)` → hint or null.
- **Starter list contents** (each list carries `description`, `regions`, `color`, and every bookmark a mode and bandwidth; values computed from the formula and pinned by tests at the anchors):

  | File | Title | Regions | Content (source) | Anchors pinned |
  |---|---|---|---|---|
  | `marine-vhf.json` | Marine VHF channels | all | International channels 1–28 and 60–88 that exist in ITU-R RR Appendix 18: ship frequency 156.000 + 0.050·n MHz (1–28), 156.025 + 0.050·(n−60) MHz (60–88); duplex channels note the coast frequency (+4.6 MHz) in `notes`; NFM 12.5 kHz | ch 16 = 156.800 "Distress and calling", ch 70 = 156.525 "Digital calling (DSC) — data, not voice", ch 6 = 156.300 |
  | `uhf-cb-nz-au.json` | UHF CB (NZ and Australia) | NZ, AU | 80 channels: 1–40 = 476.425 + 0.025·(n−1) MHz, 41–80 = 476.4375 + 0.025·(n−41) MHz; NFM 12.5 kHz; ch 5/35 emergency, 31–38/71–78 repeater inputs (notes) (Radio Spectrum Management NZ / ACMA) | ch 1 = 476.425, ch 40 = 477.400, ch 41 = 476.4375 |
  | `pmr446.json` | PMR446 walkie-talkies | EU, UK and the CEPT regions | 16 channels 446.00625 + 0.0125·(n−1) MHz, NFM 12.5 kHz (ETSI) | ch 1 = 446.00625, ch 16 = 446.19375 |
  | `frs-gmrs-us.json` | FRS/GMRS walkie-talkies | US, CA | 22 channels: 1–7 = 462.5625 + 0.025·(n−1), 8–14 = 467.5625 + 0.025·(n−8), 15–22 = 462.550 + 0.025·(n−15) MHz (FCC 47 CFR 95) | ch 1 = 462.5625, ch 8 = 467.5625, ch 22 = 462.725 |
  | `cb-27mhz.json` | CB radio (27 MHz) | all | The 40 channels of FCC 47 CFR 95.963 / CEPT (26.965–27.405 MHz, including the 3/4, 7/8, 11/12, 15/16, 19/20 gaps), AM 10 kHz | ch 1 = 26.965, ch 9 = 27.065 "Emergency", ch 19 = 27.185, ch 40 = 27.405 |
  | `noaa-weather-us.json` | NOAA Weather Radio | US, CA | 162.400, 162.425 … 162.550 MHz (7), NFM 12.5 kHz | 7 entries, 162.550 last |
  | `time-signals.json` | Time signal stations (shortwave) | all | WWV 2.5/5/10/15/20/25 MHz, WWVH 2.5/5/10/15 MHz, CHU 3.330/7.850/14.670 MHz; AM; notes name the station and that HF reception depends on time of day | WWV 10 MHz, CHU 7.850 |
  | `aviation-emergency.json` | Aviation emergency | all | 121.500 MHz (civil emergency, AM), 243.000 MHz (military emergency, AM; note: above the RTL-SDR's lowest range only with a good antenna) | 121.500 |
  | `aprs-and-iss.json` | APRS and the space station | all | APRS 144.390 (Americas; regions US CA MX), 144.800 (Europe, Africa), 144.575 (NZ), 145.175 (AU); ISS voice 145.800 and APRS 145.825; NFM | 144.575 tagged NZ, 145.800 |

  A value the implementer cannot confirm from the cited plan is left out, never guessed; the commit lists any omission.
- **`bandplans/new-zealand.json`** (SDR++ band-plan schema with `"name": "New Zealand"`, `"country_name": "New Zealand"`, `"country_code": "NZ"`, author "ZeeSDR"): at least Medium Wave broadcast 526 500–1 606 500, FM broadcast 88 000 000–108 000 000, aviation (navigation 108–117.975 MHz, voice 118–137 MHz), marine VHF 156–162.025 MHz, UHF CB 476.4125–477.4125 MHz, the amateur bands from 160 m to 70 cm as in the current NZART band plan (2 m 144–148, 70 cm 430–440 MHz), the 137 MHz weather-satellite band, and the 433.05–434.79 MHz ISM band. Types use the SDR++ vocabulary (`broadcast`, `aviation`, `marine`, `amateur`, `satellite`, `ism`, `utility`).
- **Band hints** (`band-hints.en-US.json`, `{"schema": "zeesdr-band-hints/1", "types": {…}, "names": {…}}`): one or two plain sentences per type, ending with what to try, for example `broadcast` → "Radio stations. FM broadcast needs WFM; medium and shortwave stations need AM.", `aviation` → "Aircraft and airports. Listen with AM; conversations are short, so let the scanner wait for them.", `marine` → "Ships and harbours. Use NFM with 12.5 kHz; channel 16 is for calling and distress.", `amateur` → "Licensed radio amateurs. Voice is NFM on VHF/UHF and USB or LSB on shortwave.", `satellite`, `utility`, `military`, `comms`, `cellular` ("Mobile phone networks. Digital and encrypted: there is nothing to listen to."), `mobile`, `fixed`, `pmr` ("Licence-free walkie-talkies. Use NFM 12.5 kHz."), `ism`, `navigation`, `radiolocation`, `astronomy`, `railway`, `government`, `other`. Every type appearing in a shipped plan has a hint (test).

- [ ] **Step 1: Write the failing tests:**
  - `StarterListCatalog.LoadsShippedListsWithAnchors`: loads `stationlists/` from the repo; each anchor in the table above is present with the right mode; every bookmark has a mode in `RadioModes.All` and a bandwidth.
  - `StarterListCatalog.RegionFirst`: `For("NZ")` starts with the NZ-tagged lists (`uhf-cb-nz-au`, then by title), then the rest.
  - `StarterListCatalog.SkipsBadFilesAndReparsePoints` (hostile fixtures; the reparse case is Inconclusive without the symlink privilege, as 1d).
  - `BandPlan.NewZealandParsesAndHasAnchors` (through `BandPlanCatalog` on the repo folder: FM 88–108 MHz and marine present).
  - `RegionBandPlan.EveryMappedNameExists` (now including NZ).
  - `BandHints.TypeNormalisation`: `amateur1` → amateur's hint, `mobile.mno.vodafone` → mobile's, unknown → null.
  - `BandHints.EveryShippedTypeHasAHint`: every `type` in `engine/sdrpp/root/res/bandplans/*.json` and `bandplans/*.json`, normalised, has a hint.
  - `BandPlanCatalog.AddsHintsOnlyWhereMissing`: a band with its own hint keeps it.
  - `AppOutput.ShipsStationListsAndNzPlan` (App test: the build output has `stationlists\marine-vhf.json` and `bandplans\new-zealand.json`).
- [ ] **Step 2: Run** `-Filter "FullyQualifiedName~StarterList|FullyQualifiedName~BandHints|FullyQualifiedName~BandPlan|FullyQualifiedName~RegionBandPlan|FullyQualifiedName~AppOutput"` → FAIL.
- [ ] **Step 3: Implement** the data files and the two classes; generate the formula lists with a throwaway script outside the repo (or by hand) and commit only the JSON.
- [ ] **Step 4: Run** the filter → PASS.
- [ ] **Step 5: Commit:** `feat(stations): starter channel lists, a New Zealand band plan and plain-language band hints`

### Task 7: [shell] Bookmarks view-models v2 and palette actions

**Files:**
- Create: `app/src/ZeeSDR.Shell/ViewModels/{BookmarkEditorViewModel.cs,BookmarkListsViewModel.cs}`, `app/tests/ZeeSDR.Shell.Tests/BookmarkEditorViewModelTests.cs`
- Modify: `app/src/ZeeSDR.Shell/ViewModels/BookmarksViewModel.cs`, `app/src/ZeeSDR.Shell/Palette/PaletteProvider.cs`, `app/src/ZeeSDR.Shell/Storage/AppSettings.cs` (`StarterListsOffered`), `app/src/ZeeSDR.Shell/Help/{help.en-US.json,HelpKeys.cs}` (`bookmarks.*`, `stationLists.*`), `app/tests/ZeeSDR.Shell.Tests/{BookmarksViewModelTests.cs,PaletteProviderTests.cs,HelpPackTests.cs,AppSettingsStoreTests.cs}`

**Interfaces:**
- Consumes: Tasks 1, 2, 4, 6.
- Produces:
  - `BookmarksViewModel`: `Lists` (`ObservableCollection<BookmarkListItem>`: name, shown, colour, count), `SelectedList` (null = all lists), `Items` filtered by it, `SearchText` (filters by name or frequency text), commands `Tune`, `AddCurrent`, `Edit(Bookmark)` (raises `EditRequested(BookmarkEditorViewModel)`), `Remove`, `ToggleShown(list)`, `ImportFile(string path)` → `Task<ImportSummary>` (runs `BookmarkFiles.Read` on the thread pool, merges with `MergeImported`, summary text from the help pack: "Added 42 bookmarks to 2 lists. 3 rows were skipped."), `ExportFile(string path, BookmarkFileFormat, string? list)` → `Task<EngineResult>`-style result with a plain failure sentence, `AddStarter(StarterList)`, `ShowStarterOffer` (true while the store is empty and `StarterListsOffered` is false), `DismissStarterOffer`.
  - `AddCurrent` names the bookmark after `StationLabel` when the label comes from RDS (`"HAURAKI"`), else `FrequencyText.Short + mode` as today, and puts it in `SelectedList` (or "General").
  - `BookmarkEditorViewModel(Bookmark? existing, IReadOnlyList<string> listNames, string defaultList)`: `Name`, `FrequencyText` (parsed with `FrequencyText.TryParse`), `Mode` (`""` = keep the radio's), `BandwidthText`, `List` (editable combo: a new name creates the list), `Notes`, `Error` (help-pack sentences: empty name, bad frequency, duplicate), `CanSave`, `Save()` → `Bookmark` or null.
  - `BookmarkListsViewModel`: rename, delete (with the bookmark count in the confirmation text), colour from the brand palette (cyan, violet, magenta, amber `#F59E0B`, green `#22C55E`, white), show/hide.
  - Palette: "Import a bookmark list…", "Export bookmarks…", "Add a starter list…", "Find FM stations" (wired in Task 13; until then hidden), and each list as "Show/Hide list ‘X’ on the waterfall".

- [ ] **Step 1: Write the failing tests:**
  - `BookmarksViewModel.FilterBySelectedListAndSearch`.
  - `BookmarksViewModel.AddCurrentUsesRdsName` and `…UsesFrequencyWithoutRds`.
  - `BookmarksViewModel.ImportSummaryCountsAndSkips` (fixture file; the store has the lists; summary text exact from the pack).
  - `BookmarksViewModel.ImportRefusedFileShowsReason` (`utf16.csv` → the exception's sentence, nothing added).
  - `BookmarksViewModel.ExportOneListOrAll` (SDR++ and CSV written to a temp folder; re-read equals).
  - `BookmarksViewModel.StarterOfferOnlyWhenEmptyAndNotDismissed`; `…AddStarterCopiesListAndHidesOffer`; loading the view-model sends nothing to the store (`BookmarksViewModel.LoadingChangesNothing`).
  - `BookmarkEditor.ValidatesAndSaves` (bad frequency → error and `CanSave` false; a duplicate → error; a new list name → `Save` returns it in that list).
  - `BookmarkLists.DeleteConfirmationNamesCount`.
  - `PaletteProvider.ListsAndBookmarkActionsSearchable`.
  - `HelpPack.EveryKeyResolves` covers the new keys.
- [ ] **Step 2: Run** `-Filter "FullyQualifiedName~Bookmark|FullyQualifiedName~PaletteProvider|FullyQualifiedName~HelpPack|FullyQualifiedName~AppSettingsStore"` → FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the filter → PASS.
- [ ] **Step 5: Commit:** `feat(bookmarks): list picker, search, edit, list management, file import/export, starter lists`

### Task 8: [app] Bookmarks UI v2, dialogs, import/export, toolbar station label

**Files:**
- Create: `app/src/ZeeSDR.App/Views/{BookmarkEditDialog.xaml(.cs),BookmarkListsDialog.xaml(.cs),StarterListsDialog.xaml(.cs)}`, `app/tests/ZeeSDR.App.Tests/UiBookmarksTests.cs` (extend)
- Modify: `app/src/ZeeSDR.App/Views/BookmarksSection.xaml(.cs)`, `app/src/ZeeSDR.App/MainWindow.xaml(.cs)` (the station label binds `StationLabel`/`StationLabelTooltip`; a small list glyph when the source is a bookmark, a broadcast glyph for RDS), `app/src/ZeeSDR.App/AutomationIds.cs`, `app/src/ZeeSDR.App/SelfTest/SelfTestRunner.cs`, `app/tests/ZeeSDR.App.Tests/SelfTestTests.cs`

**Interfaces:**
- Consumes: Task 7 view-models; the 1d `DialogGate` (every `ContentDialog` goes through it).
- Produces (AutomationIds): `BookmarkListPicker`, `BookmarkSearch`, `BookmarkImport`, `BookmarkExport`, `BookmarkManageLists`, `BookmarkStarterOffer`, `BookmarkEditDialog` with `BookmarkEditName`/`BookmarkEditFrequency`/`BookmarkEditSave`, `StarterListsDialog`, `StationName` (unchanged id, now bound to `StationLabel`).
- Section layout (top to bottom): list picker (All lists + each list with its colour dot and an eye toggle), search box, the rows (name; frequency · mode · list; the row's colour dot; context menu Edit / Remove / Show list), the starter offer card when shown ("Add a ready-made channel list" with the region's first three titles and "More…"), and the buttons Add this frequency · Import… · Export… · ⋯ (Manage lists, Add a starter list). Import/export use `FileOpenPicker`/`FileSavePicker` with the window handle (`.json`, `.csv`), on the UI thread, and every continuation checks `UiLifetime.IsClosed`.
- Self-test steps (late, restoring): `bookmarks-import` (imports a fixture SDR++ file from the app's test folder, checks the list appears and the chips reach the renderer host, deletes the list), `station-label` (adds a bookmark at the tuned frequency, checks `StationName` text, removes it).

- [ ] **Step 1: Write the failing UI tests:**
  - `UiBookmarks.EditRenamesAndLabelFollows`: add this frequency → Edit → name "Test station" → Save → the row and the toolbar `StationName` show it.
  - `UiBookmarks.ListPickerFiltersAndEyeHides`.
  - `UiBookmarks.StarterOfferAddsList` (fresh config root: the offer shows; add Marine VHF; 50+ rows appear; the offer is gone after a restart).
  - `UiBookmarks.KeyboardOnlyEdit` (Tab to a row, Shift+F10 → Edit, type, Enter).
  - `SelfTest.PassesWithFileSource` includes `bookmarks-import` and `station-label`.
  - `UiSettings.SimpleShowsAboutTenControls` still exactly 10.
- [ ] **Step 2: Run** `-Filter "FullyQualifiedName~UiBookmarks|FullyQualifiedName~SelfTest|FullyQualifiedName~UiSettings"` → FAIL.
- [ ] **Step 3: Implement.** The toolbar label keeps 22ffd2f1's rule: it uses only the room the toolbar leaves over and never pushes a control off (`FitToolbar` unchanged).
- [ ] **Step 4: Run** the filter → PASS; then the full app suite once (batch point). Record the self-test duration.
- [ ] **Step 5: Commit:** `feat(app): bookmarks section v2 — lists, search, edit, import/export, starter lists; station label from your lists`
- [ ] **Step 6:** Push `phase3a-shell` (batch point); the owner can now run [HW] items 1–4.

### Task 9: [engine] Recorder module on descriptors

**Files:**
- Create: `engine/sdrpp/misc_modules/recorder/src/recorder_logic.h`, `engine/tests/{test_recorder_logic.cpp,test_recorder.cpp}`
- Modify: `engine/sdrpp/misc_modules/recorder/src/main.cpp` (in place, `// ZeeSDR:` markers), `engine/CMakeLists.txt` (`OPT_BUILD_RECORDER` ON, `zeesdr_module(recorder)`), `engine/zeesdr/engine.cpp` (`kBundledModules` += `{"recorder.dll", "recorder", "Recorder"}`), `engine/tests/CMakeLists.txt`, `docs/upstream-sync.md`

**Interfaces:**
- Consumes: Task 3 (`Folder`, `methods()`), the radio's streams (`sigpath::sinkManager`), `sigpath::iqFrontEnd`, `zeesdr::reportSourceStartFailed`-style plain messages via `rejectReason`.
- Produces: owner `Recorder` exactly as in the Shared contracts; `recorder_logic.h` (pure, namespace `zeesdr::rec`):
  - `std::string expandName(std::string_view templ, const NameFields& f)` with `struct NameFields { std::string type; double hz; std::tm when; std::string label; }`, tokens `$t $f $h $m $s $d $M $y $n`, `$f` → `<integer Hz>Hz`, empty `$n` removes one adjacent `_` or `-`; the result has no character outside `[A-Za-z0-9 ._()-]` (others → `_`), ≤ 180 characters, never empty (`recording`).
  - `std::string sanitizeLabel(std::string_view)` (P8 rule), `bool templateValid(std::string_view)`, `std::string ensureFrequencyToken(std::string templ)`.
  - `std::string partPath(const std::string& base, int part)` (`…_part2.wav`), `constexpr uint64_t kMaxWavDataBytes = 0xF0000000ull`, `constexpr uint64_t kMinFreeBytes = 200ull << 20`.
  - `uint64_t bytesPerSecond(double rate, int channels, SampleType t)`.
  - `std::filesystem::path defaultFolder()` (profile + `ZeeSDR Recordings`; tests never call it).
- Upstream's ImGui menu, folder select and meter widget go; the DSP path (volume, splitter, sinks, `wav::Writer`) stays. `start()`/`stop()` become the actions; the recorder subscribes to source stop/loss, sample-rate changes (`core` sample-rate handler and the stream's rate change), VFO/instance removal, and runs a 2 s free-space poll on its own timer thread (joined in `stop` and the destructor). Baseband binds the IQ stream that carries the **effective** rate; the test below pins header rate = stream rate.

- [ ] **Step 1: Write the failing tests:**
  - Pure (`test_recorder_logic.cpp`): `RecorderLogic.ExpandsTokens` (fixed `tm`, 100 300 000 Hz, label "Radio Hauraki" → `audio_2026-11-20_14-03-22_100300000Hz_Radio Hauraki`), `RecorderLogic.EmptyLabelDropsSeparator`, `RecorderLogic.SanitisesPathCharacters` (`a/b:c*?` → `a_b_c__`), `RecorderLogic.EnsuresFrequencyToken`, `RecorderLogic.PartNames`, `RecorderLogic.BytesPerSecond` (2.4 MS/s int16 stereo → 9 600 000).
  - Live (`test_recorder.cpp`, File source playing a synthetic 1 kHz-tone WAV from `support/iq_wav.h`, recorder folder set to `<config root>/rec`; each test restores mode and folder):
    - `Recorder.SchemaAdvancedWithHelp` (every key advanced; non-readOnly ones have full help; lint clean).
    - `Recorder.StartRefusedWhileStopped` (exact sentence in `zse_last_error`).
    - `Recorder.AudioRecordsPlayableWav`: start → 3 s → stop → one `.wav` whose header says 2 channels, 16-bit, the stream rate, data length matching `elapsedSec` ±0.5 s; a Goertzel check finds the 1 kHz tone; `recording` telemetry went true then false; `filePath` named it.
    - `Recorder.BasebandRateMatchesEffectiveRate`: decimation 2 → header rate = effective rate; the name contains `<centre>Hz`; selecting the file in the File source plays (`zse_start` OK) at that frequency.
    - `Recorder.RateChangeStartsNewPart`: change decimation during a baseband recording → `_part2.wav` exists with the new rate; both headers valid.
    - `Recorder.RollsOverBeforeWavLimit`: with a test hook lowering the limit to 1 MiB → part 2 appears; part 1's data ≤ 1 MiB.
    - `Recorder.DiskFullStopsAndKeepsValidFile`: a test hook replacing the free-space probe with 100 MB → recording stops within 5 s; `lastStop` is the disk-full sentence; the file's header is finalised.
    - `Recorder.SourceStopEndsRecording` (`zse_stop` → stopped; `lastStop` sentence) and `Recorder.ShutdownFinalisesFile` (in-process: destroying the module mid-recording finalises the header; checked by reading the file).
    - `Recorder.FolderNotWritableRefused` (a path under a file, not a folder → refusal sentence).
    - `Recorder.SetLabelNamesFile` (`zse_call("Recorder","setLabel",{"text":"Test FM"})` → the file name contains `Test FM`).
    - `Recorder.SettingsPersist` (mode and folder survive a config reload through the module's `ConfigManager`).
    - `Lint.AllOwnersClean` and `ModuleSchemas.*` include `Recorder`.
- [ ] **Step 2: Run** `ctest -j 2 -R "RecorderLogic|Recorder\.|Lint|ModuleSchemas"` → FAIL.
- [ ] **Step 3: Implement** per `docs/module-porting.md`; the test hooks (WAV limit, free-space probe) are functions in `recorder_logic.h` that the tests replace through a `ZEESDR_TESTING` setter compiled into the module, documented as test-only.
- [ ] **Step 4: Run** the filter, then the whole suite (`-j 2`), then `scripts/check-no-imgui.ps1` → PASS and exit 0.
- [ ] **Step 5: Commit:** `feat(recorder): the SDR++ recorder on descriptors — audio and IQ WAV, safe stops, part rollover`

### Task 10: [engine] Scanner module on descriptors

**Files:**
- Create: `engine/sdrpp/misc_modules/scanner/src/scan_logic.h`, `engine/tests/{test_scan_logic.cpp,test_scanner.cpp}`
- Modify: `engine/sdrpp/misc_modules/scanner/src/main.cpp`, `engine/CMakeLists.txt` (`OPT_BUILD_SCANNER`), `engine/zeesdr/engine.cpp` (`kBundledModules` += `{"scanner.dll", "scanner", "Scanner"}`), `engine/tests/CMakeLists.txt`, `docs/upstream-sync.md`

**Interfaces:**
- Consumes: Task 3 (`methods()`), the in-process FFT ring reader (`engine/zeesdr/fft/fft_ring.h`, `FftRing::readFrom`), `Engine::tuneVfo`, the VFO registry's change signal, the engine meter's `signalDbfs` for a VFO, the radio's `squelchEnabled`/`squelchLevel` values (read with `settings().get`, never set from inside a handler).
- Produces: owner `Scanner` as in the Shared contracts; `scan_logic.h` (pure, namespace `zeesdr::scan`):
  - `float noiseFloor(std::span<const float> bins)` (20th percentile), `float peakIn(std::span<const float> bins, double binHz, double startHz, double fromHz, double toHz)`.
  - `std::optional<double> findSignal(const Frame& f, double fromHz, double stopHz, double stepHz, double widthHz, float level, bool up)` (upstream's `findSignal`, pure).
  - `class ChannelCursor { next(); skip(); lockout(hz); bool passCompleted(); }` over a channel list or a range, wrapping, skipping lockouts and unreachable channels and counting them.
  - `float effectiveLevel(LevelMode, float floorDb, float marginDb, std::optional<float> squelchDb, float manualDb)`.
- Behaviour: one worker thread per scan (started by `start`, joined by `stop` and the destructor), a state machine `scanning → (settle dwellMs) → measure → listening (while active) → linger → scanning`. List channels with a `mode`/`bandwidthHz` set them on the scanned radio before the retune (from the worker thread). A VFO change the scanner didn't cause (offset differs from its last request by > 1 Hz) stops with `notice` "Scan stopped because you tuned by hand." Source stop → "Scan stopped because the radio stopped." VFO removed → "Scan stopped because its receiver was removed."

- [ ] **Step 1: Write the failing tests:**
  - Pure: `ScanLogic.NoiseFloorPercentile`, `ScanLogic.FindSignalUpAndDown` (synthetic frame with peaks at known bins), `ScanLogic.CursorWrapsSkipsLockoutsAndCountsUnreachable`, `ScanLogic.EffectiveLevelModes` (auto = floor + margin; squelch falls back to auto when the squelch is off; manual).
  - Live (`test_scanner.cpp`, File source with a synthetic 1.024 MS/s WAV carrying carriers at +100 kHz and +300 kHz from the centre and noise elsewhere; fixed centre, so every channel is inside the band; restores state):
    - `Scanner.SchemaAdvancedWithHelp`.
    - `Scanner.ListStopsOnActiveChannel`: channels at +50, +100, +200 kHz (absolute Hz) → `state` reaches `listening` with `currentHz` = +100 kHz within 5 s; a `hit` telemetry with that Hz and a new `seq`.
    - `Scanner.SkipMovesOnAndLockoutSticks`: `skip` → next channel; `lockout` on +100 kHz → a whole pass never stops there again; `clearLockouts` → it does.
    - `Scanner.RangeFindsCarriers` (range across the band, step 10 kHz → hits at +100 and +300 kHz within one pass; `passes` increments at the wrap).
    - `Scanner.AllBusyPassReportsNotice` (manual level −200 → every channel active → after a pass the busy notice).
    - `Scanner.OutOfBandChannelsSkippedAndCounted` (a channel 10 MHz away with the fixed-centre File source → never tuned; notice counts 1).
    - `Scanner.ManualTuneStopsScan` (`zse_tune_vfo` from the test while scanning → `state` idle, notice exact).
    - `Scanner.SourceStopStopsScan`, `Scanner.StartWithoutChannelsRefused`.
    - `Scanner.SetChannelsValidates` (non-finite, 0, 2e12, mode "XYZ" → rejected counts; 5000 → 4096 accepted).
    - `Scanner.SetsModePerChannel` (a channel with `mode: "AM"` → the radio's mode is AM while listening there).
- [ ] **Step 2: Run** `ctest -j 2 -R "ScanLogic|Scanner\.|Lint|ModuleSchemas"` → FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the filter 5 times (`--repeat until-fail:5`), then the whole suite, then `check-no-imgui.ps1` → PASS.
- [ ] **Step 5: Commit:** `feat(scanner): list and range scanning in the engine, with lockouts, auto level and clear stop reasons`
- [ ] **Step 6:** Push `phase3a-native` (batch point). **M2** is available to Lane S.

### Task 11: [shell] Engine client v3, `Folder` settings, recorder view-model, recordings catalog

**Prerequisite:** M1 (merge `phase3a-native` with Task 3 into `phase3a-shell`).

**Files:**
- Create: `app/src/ZeeSDR.Shell/Recording/{RecordingFile.cs,RecordingsCatalog.cs,WavHeader.cs,OneDrive.cs}`, `app/src/ZeeSDR.Shell/ViewModels/RecorderViewModel.cs`, `app/tests/ZeeSDR.Shell.Tests/{RecordingsCatalogTests.cs,RecorderViewModelTests.cs}`, `app/tests/ZeeSDR.Shell.Tests/Fixtures/recordings/**` (valid, truncated and lying WAV headers)
- Modify: `app/src/ZeeSDR.Shell/Engine/IEngineClient.cs`, `app/src/ZeeSDR.Native/Engine/EngineHost.cs` (the four calls, on the worker; `CallAsync` uses `zse_call` then `zse_last_call_result` on `BUFFER_TOO_SMALL`), `app/src/ZeeSDR.Shell/Settings/{SchemaParser.cs,SettingDescriptor.cs,ControlKindMapper.cs,SectionMapper.cs}` (`folder` → `SettingType.Folder`/`ControlKind.FolderPath`; owner `Recorder` → section `recorder`, `Scanner` → `scanner`), `app/src/ZeeSDR.Shell/Presets/PresetCatalog.cs` and `Import/SdrppImporter.cs` (assert no Folder mapping; tests), `app/src/ZeeSDR.Shell/ViewModels/MainViewModel.cs` (`Recorder` property; passes `StationLabel` with `setLabel` before start), `app/src/ZeeSDR.Shell/Help/{help.en-US.json,HelpKeys.cs}` (`recorder.*`, `recordings.*`, toolbar `record`), `app/tests/ZeeSDR.Shell.Tests/{Fakes/FakeEngine.cs,SchemaParserTests.cs,SectionMapperTests.cs,SdrppImporterTests.cs,PresetCatalogTests.cs}`, `app/tests/ZeeSDR.Shell.Tests/Fixtures/schema-v3.json` (regenerated from the engine; `schema-v2.json` deleted with its references), `app/tests/ZeeSDR.Native.Tests/EngineHostTests.cs`

**Interfaces:**
- Consumes: Task 3 ABI, the `Recorder` contract (via `FakeEngine` until M2).
- Produces:
  - `RecorderViewModel`: `IsRecording`, `CanToggle` (false while the source is stopped, with `ToggleTooltip` from the pack: "Press Start first…"), `ToggleCommand` (start: `CallAsync("Recorder","setLabel",…)` then `InvokeActionAsync("Recorder","start")`; refusals post the engine's sentence to the status bar at Warning for 8 s), `StatusText` ("● Recording 02:13 · 18 MB", updated from telemetry, at most 2 per second), `Folder`, `Mode`, `EstimateText` for baseband ("about 35 GB per hour at this sample rate", from `estimate`), `LastStopMessage` (non-empty `lastStop` → a keyed notification `recording-stopped` with "Open folder"), `OneDriveWarning` (once per session, P9), `Recent` (`ObservableCollection<RecordingFile>`, refreshed on the thread pool when recording stops and when the section expands), `OpenFolderCommand`, `PlayCommand(RecordingFile)` (only `.wav` from `Recent`), `PlayInZeeSdrCommand(RecordingFile)` (Baseband only: selects the File source, sets its path, does not start).
  - `RecordingsCatalog.List(folder, 20, log)`: top-level `*.wav`, newest first by last-write time, reparse points skipped, at most 500 stats, each header read with `WavHeader.Read` bounded to 64 KiB; kind and frequency from the name (`audio_`/`baseband_` prefix, `(\d+)Hz`); unreadable headers → `Readable = false`.
- Help copy names: `recorder.toggle`, `recorder.stoppedSource`, `recordings.empty` ("Nothing recorded yet. Press Record (or Ctrl+R) while you listen."), `recordings.oneDrive` ("This folder is backed up by OneDrive. Radio-signal recordings are large (about 35 GB an hour), so pick a folder outside OneDrive in the Recorder settings."), `recordings.openFailed`.

- [ ] **Step 1: Write the failing tests:**
  - `EngineHost.CallRoundTripsAndFetchesLargeResult` (Native, real engine: a `Recorder` `estimate` call; and a result above the first buffer goes through `zse_last_call_result`) — runs after M2; before M2 it is the `FakeEngine` contract test `FakeEngine.CallContract` and the Native test is added in Task 12's integration step.
  - `SchemaParser.ParsesFolder`, `SectionMapper.RecorderAndScannerSections`.
  - `SdrppImporter.NeverImportsRecorderFolder` (a fixture `recorder_config.json` with `recPath` → no setting in the plan), `PresetCatalog.FolderFieldRefused`.
  - `RecordingsCatalog.NewestFirstAndCapped`, `…ReadsHeadersAndNames`, `…TruncatedHeaderUnreadable`, `…SkipsReparsePoints`, `…MissingFolderEmpty`.
  - `WavHeader.LyingSizesClamped` (a header claiming 4 GiB in a 1 KiB file → `DataBytes` clamped to the file).
  - `OneDrive.PrefixMatchesWholeSegments` (`C:\Users\a\OneDrive` contains `C:\Users\a\OneDrive\Rec`, not `C:\Users\a\OneDriveX`).
  - `RecorderViewModel.ToggleStartsWithLabelAndStops` (FakeEngine sees `setLabel` with `StationLabel`, then `start`; telemetry `recording` true → `IsRecording`; toggle → `stop`).
  - `RecorderViewModel.RefusalShowsEngineSentence`, `…CannotToggleWhileStopped`, `…StatusTextFormats` (0:05 · 1.2 MB; 1:02:03 · 2.1 GB), `…LastStopRaisesNotificationWithOpenFolder`, `…OneDriveWarnsOncePerSession`, `…LoadingSendsNothing`.
- [ ] **Step 2: Run** `-Filter "FullyQualifiedName~Recorder|FullyQualifiedName~Recordings|FullyQualifiedName~WavHeader|FullyQualifiedName~OneDrive|FullyQualifiedName~SchemaParser|FullyQualifiedName~SectionMapper|FullyQualifiedName~SdrppImporter|FullyQualifiedName~PresetCatalog|FullyQualifiedName~FakeEngine"` → FAIL.
- [ ] **Step 3: Implement.** `FakeEngine` gains the four calls, a scriptable method table and the `Recorder`/`Scanner` telemetry helpers the next tasks use.
- [ ] **Step 4: Run** the filter → PASS; then all Shell tests.
- [ ] **Step 5: Commit:** `feat(shell): engine client v3, folder settings, recorder view-model and recordings list`

### Task 12: [app] Recorder UI — toolbar, status bar, Recordings section, folder control

**Files:**
- Create: `app/src/ZeeSDR.App/Views/RecordingsSection.xaml(.cs)`, `app/src/ZeeSDR.App/Controls/FolderPathControl.xaml(.cs)`, `app/tests/ZeeSDR.App.Tests/UiRecorderTests.cs`
- Modify: `app/src/ZeeSDR.App/MainWindow.xaml(.cs)` (Record toggle between the mode picker and the preset slot, joins `FitToolbar`/`ToolbarParts` and the "More" menu at narrow widths; `Ctrl+R`), `app/src/ZeeSDR.App/Controls/SettingRow.xaml(.cs)` (`FolderPath` template), `app/src/ZeeSDR.App/Views/SidePanel.xaml(.cs)` (the Recorder section: Recordings list on top, the generated advanced rows below), the status bar view (REC indicator, `StatusRecording`), `app/src/ZeeSDR.App/AutomationIds.cs`, `app/src/ZeeSDR.App/SelfTest/SelfTestRunner.cs`, `app/tests/ZeeSDR.App.Tests/{SelfTestTests.cs,UiShellTests.cs}`

**Interfaces:**
- Consumes: Task 11 (`RecorderViewModel`, `ControlKind.FolderPath`); after **M2**, the real `Recorder` module.
- Produces (AutomationIds): `RecordButton`, `StatusRecording`, `RecordingsList`, `RecordingsOpenFolder`, `RecordingPlay`, `RecordingPlayInZeeSdr`, `FolderPathBox`, `FolderBrowse`, `FolderOpen`.
- Folder control: path box (commits on Enter/blur through `LocalFilePath` validation), **Browse…** (`FolderPicker`, `InitializeWithWindow`), **Open** (explorer with an argument list). The control is used for every `Folder` setting.
- Self-test steps (after M2; late, restoring): `record-audio` (sets the recorder folder under the config root, starts the File source, toggles Record, waits for `recording` true and `fileBytes` > 0, stops, checks the file appears in `RecordingsList`, restores the folder), `record-close` (starts a recording and triggers the close path; the next self-test run's catalog shows the file readable; `SelfTestTests` asserts exit 0 and a finalised header).

- [ ] **Step 1: Write the failing tests:**
  - `UiRecorder.RecordButtonDisabledUntilStart` (tooltip text from the pack).
  - `UiRecorder.RecordsAndListsFile` (File source, Record 3 s, stop → a row with "audio", the frequency and a length ≥ 2 s; status indicator showed "Recording").
  - `UiRecorder.FolderBrowseAndOpenPresent` (Advanced: the folder row has the three parts; typing a relative path shows the row error).
  - `UiShell.ToolbarNarrowKeepsRecordInMoreMenu` (800 DIP: Record is in "More"; `toolbar-narrow` passes).
  - `EngineHost.CallRoundTripsAndFetchesLargeResult` (Native, from Task 11).
  - `SelfTest.PassesWithFileSource` includes `record-audio` and `record-close`; `UiSettings.SimpleShowsAboutTenControls` exactly 10.
- [ ] **Step 2: Run** `-Filter "FullyQualifiedName~UiRecorder|FullyQualifiedName~UiShell|FullyQualifiedName~SelfTest|FullyQualifiedName~EngineHost|FullyQualifiedName~UiSettings"` → FAIL.
- [ ] **Step 3: Implement.** "Play in Windows" uses `ShellExecuteEx` verb `open` on a path taken from `Recent` only; a failure posts `recordings.openFailed`.
- [ ] **Step 4: Run** the filter → PASS; full app suite (batch point); record the self-test duration.
- [ ] **Step 5: Commit:** `feat(app): Record on the toolbar, a recording indicator, the Recordings section and a folder picker`
- [ ] **Step 6:** Push `phase3a-shell` (batch point).

### Task 13: [shell] Scanner view-model, scan targets, FM station finder

**Files:**
- Create: `app/src/ZeeSDR.Shell/Scanning/{ScanTarget.cs,ScanTargets.cs,FmStationFinder.cs}`, `app/src/ZeeSDR.Shell/ViewModels/ScannerViewModel.cs`, `app/tests/ZeeSDR.Shell.Tests/{ScannerViewModelTests.cs,FmStationFinderTests.cs}`
- Modify: `app/src/ZeeSDR.Shell/ViewModels/{MainViewModel.cs,BookmarksViewModel.cs}` (`FindFmStationsCommand` opens the finder), `app/src/ZeeSDR.Shell/Palette/PaletteProvider.cs` ("Find FM stations", "Start scanning", "Stop scanning"), `app/src/ZeeSDR.Shell/Storage/AppSettings.cs` (`ScanTargetLast`), `app/src/ZeeSDR.Shell/Help/{help.en-US.json,HelpKeys.cs}` (`scanner.*`, `finder.*`), `app/tests/ZeeSDR.Shell.Tests/Fakes/FakeEngine.cs` (a scripted scanner)

**Interfaces:**
- Consumes: Task 7 (lists), Task 4 (`StationMatcher` for hit names), Task 11 (`CallAsync`), the 1d `PresetCatalog` (ranges, mode, bandwidth, step per region), the `Scanner` contract.
- Produces:
  - `ScanTargets.Build(PresetCatalog, BookmarkStore, string region)` → the targets "What to scan" offers: each bookmark list (List), the presets FM broadcast, Airband, Marine VHF, PMR446/FRS and Ham 2 m/70 cm (Preset: their first range for the region, mode, bandwidth, step), and Custom range.
  - `ScannerViewModel`: `Targets`, `SelectedTarget` (restored from `ScanTargetLast`, saved on user change only), `CanStart` (source running and a target), `Start` (List: `setChannels` from the list's bookmarks with their mode/bandwidth, `target=list`; Preset/Range: `startHz`/`stopHz`/`stepHz`, `target=range`, and the preset's mode/bandwidth on the scanned radio; then `start`), `Stop`, `Skip`, `Lockout`, `State` and `StateText` ("Scanning 118.250 MHz…", "Listening on 121.500 MHz — Aviation emergency"), `Notice`, `Hits` (newest 50 `ScanHit`, named by the station matcher), `TuneToHit`, `BookmarkHit` (opens the bookmark editor pre-filled).
  - `FmStationFinder(IEngineClient, MainViewModel, PresetCatalog, string region, TimeProvider)`: `RunAsync(IProgress<FinderProgress>, CancellationToken)` → `IReadOnlyList<FoundStation>`. It saves the scanner's settings and the radio's mode/RDS, applies WFM + RDS on + the FM preset's band and step with `levelMode=auto`, starts the scanner, and on each `hit` waits up to `MainViewModel.StationNameHold` (6 s) for `StationName`, records it, then sends `skip`; it ends when `passes` reaches 1, on cancel, or when the source stops; it then stops the scan and restores what it saved. Names: the RDS name trimmed, else "{freq} MHz FM" (help-pack template). Duplicates within 50 kHz keep the stronger one.
  - `SaveFoundStations(list, replace)` → `BookmarkStore.AddList(new BookmarkList("FM stations", true, …, "#22D3EE"), replace)`.

- [ ] **Step 1: Write the failing tests:**
  - `ScanTargets.FromPresetsAndLists` (region NZ: FM 88–108 MHz step 100 kHz; region US: step 200 kHz; one target per list).
  - `ScannerViewModel.StartListSendsChannelsThenStart` (call order and payload with modes/bandwidths), `…StartPresetSetsRangeAndRadioMode`, `…HitsNamedAndCapped` (60 scripted hits → 50, newest first, names from the matcher), `…NoticeShown`, `…CannotStartWhileStopped`, `…LoadingSendsNothing`, `…TargetRestoredNotSentUntilStart`.
  - `FmStationFinder.CollectsRdsNamesAndFallsBack` (FakeEngine scripts 3 hits; RDS arrives for two within 6 s → their names; the third → "100.4 MHz FM"; a `skip` after each).
  - `FmStationFinder.EndsAfterOnePassAndRestores` (scanner settings and radio mode back as before).
  - `FmStationFinder.CancelStopsScanAndRestores` (elapsed ≤ 5 s after cancel).
  - `FmStationFinder.MergesNearDuplicates`.
  - `BookmarksViewModel.SaveFoundStationsReplacesAfterConfirm` (replace false → merged; true → replaced, position kept).
- [ ] **Step 2: Run** `-Filter "FullyQualifiedName~Scan|FullyQualifiedName~FmStationFinder|FullyQualifiedName~BookmarksViewModel"` → FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the filter → PASS.
- [ ] **Step 5: Commit:** `feat(shell): scanner view-model with ready-made targets, a hits table and the FM station finder`

### Task 14: [app] Scanner UI and Find FM stations dialog

**Files:**
- Create: `app/src/ZeeSDR.App/Views/{ScannerSection.xaml(.cs),FindStationsDialog.xaml(.cs)}`, `app/tests/ZeeSDR.App.Tests/UiScannerTests.cs`
- Modify: `app/src/ZeeSDR.App/Views/{SidePanel.xaml(.cs),BookmarksSection.xaml(.cs)}` ("Find FM stations" button in the ⋯ menu and the starter offer card), `app/src/ZeeSDR.App/AutomationIds.cs`, `app/src/ZeeSDR.App/SelfTest/SelfTestRunner.cs`, `app/tests/ZeeSDR.App.Tests/SelfTestTests.cs`

**Interfaces:**
- Consumes: Task 13; after **M2**, the real `Scanner`.
- Produces (AutomationIds): `ScanTarget`, `ScanStart`, `ScanSkip`, `ScanLockout`, `ScanState`, `ScanHits`, `FindStationsDialog`, `FindStationsProgress`, `FindStationsResults`, `FindStationsSave`.
- Scanner section (above its generated advanced rows): "What to scan" combo, Start/Stop (accent), Skip, Lock out, the state line, the notice (InfoBar), the hits table (time, frequency, name, level; Enter or double-click tunes; a bookmark button per row).
- Find FM stations dialog (through `DialogGate`): one paragraph from the pack explaining what it does and how long it takes, Start, a progress bar over the band with the current frequency and "Found N", Cancel, then the results grid (editable name, frequency, "from RDS" mark, include checkbox) and Save ("FM stations"; if that list exists, a second button "Replace the list").
- Self-test steps (after M2; late, restoring): `scan-list` (a two-channel list over the File fixture's carrier → `ScanState` reaches listening; Stop), `find-stations-cancel` (opens the dialog, starts, cancels within 5 s, checks the scanner is idle and the radio mode restored).

- [ ] **Step 1: Write the failing tests:**
  - `UiScanner.ListScanStopsOnCarrier` (File fixture with a carrier; a bookmark list of two channels; Start → state "Listening on …" within 25 s; a hits row; Stop).
  - `UiScanner.StartDisabledWhileStopped`.
  - `UiScanner.FindStationsDialogRunsAndCancels`.
  - `UiScanner.KeyboardOnlyStartStop`.
  - `SelfTest.PassesWithFileSource` includes `scan-list`, `find-stations-cancel`; `UiSettings.SimpleShowsAboutTenControls` exactly 10.
- [ ] **Step 2: Run** `-Filter "FullyQualifiedName~UiScanner|FullyQualifiedName~SelfTest|FullyQualifiedName~UiSettings"` → FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the filter → PASS; full app suite (batch point); record the self-test duration.
- [ ] **Step 5: Commit:** `feat(app): the Scanner section and the Find FM stations dialog`
- [ ] **Step 6:** Push `phase3a-shell` (batch point).

### Task 15: [engine] Receivers — selection persistence, stream and enum upkeep, removal rules

**Files:**
- Create: `engine/tests/test_receivers.cpp`
- Modify: `engine/zeesdr/{engine.cpp,engine_vfo.cpp}`, `engine/sdrpp/misc_modules/recorder/src/main.cpp` and `scanner/src/main.cpp` (refresh the `audioStream`/`vfo` enum options with `replaceDescriptors` on instance changes; stop on removal), `engine/sdrpp/sink_modules/audio_sink/src/main.cpp` (only if the feasibility test fails and a fix is small), `engine/tests/CMakeLists.txt`, `docs/upstream-sync.md`

**Interfaces:**
- Consumes: Task 3 (`zse_select_vfo`), Tasks 9–10.
- Produces: the guarantees the shell relies on (P11): creating "Radio 2" adds a VFO, a stream `stream.Radio 2.*` and its sink setting; the recorder's `audioStream` and the scanner's `vfo` options list every radio instance within one `ZSE_EVT_SCHEMA_CHANGED`; deleting a radio that the recorder records or the scanner scans stops them with the P8/P10 sentences; the selection moves as the header says and `selectedVfo` is saved.
- **Feasibility gate (P11):** `Receivers.TwoStreamsPlayToCaptureSinks` proves two radios produce audio at once through the Capture provider, and `Receivers.TwoStreamsOpenAudioSink` (skipped with a reason when the machine has no audio device, as CI) proves the RtAudio sink can open two streams. If the second fails on the dev machine and the fix is not small, record it, finish the rest of this task, and move Tasks 16–17 to 3b in ROADMAP.md.

- [ ] **Step 1: Write the failing tests:**
  - `Receivers.CreateSecondRadioAddsVfoAndStream`, `Receivers.EnumsListEveryRadio`, `Receivers.SelectionMovesOnRemove`, `Receivers.SelectedVfoSurvivesRestart` (pure restore helper from Task 3 plus a config check), `Receivers.RemovingRecordedVfoStopsRecorder`, `Receivers.RemovingScannedVfoStopsScanner`, `Receivers.TwoStreamsPlayToCaptureSinks` (two radios on the File fixture's two carriers; two Capture streams; Goertzel finds each tone in its own stream), `Receivers.TwoStreamsOpenAudioSink` (skip without devices).
- [ ] **Step 2: Run** `ctest -j 2 -R "Receivers"` → FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the whole suite (`-j 2`) → PASS.
- [ ] **Step 5: Commit:** `feat(engine): more than one receiver — selection, recorder/scanner follow instance changes, safe removal`
- [ ] **Step 6:** Push `phase3a-native` (batch point). **M3** is available.

### Task 16: [shell] Receivers view-model, Radio section follows the selected receiver

**Files:**
- Create: `app/src/ZeeSDR.Shell/ViewModels/ReceiversViewModel.cs`, `app/tests/ZeeSDR.Shell.Tests/ReceiversViewModelTests.cs`
- Modify: `app/src/ZeeSDR.Shell/Settings/SectionMapper.cs` (`SectionContext` gains `SelectedRadio`; only its owner maps to the Radio section, the other radios map to no section), `app/src/ZeeSDR.Shell/ViewModels/{MainViewModel.cs,SettingsPanelViewModel.cs,VfoTracker.cs}`, `app/src/ZeeSDR.Shell/Help/{help.en-US.json,HelpKeys.cs}` (`receivers.*`), `app/tests/ZeeSDR.Shell.Tests/{SectionMapperTests.cs,MainViewModelTests.cs,SettingsPanelViewModelTests.cs,Fakes/FakeEngine.cs}`

**Interfaces:**
- Consumes: Task 11 (`CreateInstanceAsync`, `DeleteInstanceAsync`, `SelectVfoAsync`), the receiver guarantees of Task 15.
- Produces: `ReceiversViewModel`: `Items` (name, accent colour index, frequency text, mode, muted, selected), `CanAdd` (fewer than 4; `AddTooltip` says "Up to 4 receivers at once" at 4), `Add` (next free name "Radio N"; places it at the selected VFO's frequency + one channel step inside the band, else the band centre, with `TuneVfoAsync`), `Remove(name)` (refused for the last one; the confirmation names the recorder or scanner when they use it), `Select(name)`, `ToggleMute(name)` (`core/stream.<name>.muted`). `MainViewModel.SelectedVfo` follows the engine's `selected` flag; the Radio section, the mode picker, the station label and the recorder's "selected receiver" all follow it.

- [ ] **Step 1: Write the failing tests:** `ReceiversViewModel.AddNamesAndPlaces`, `…AddDisabledAtFour`, `…LastCannotBeRemoved`, `…RemoveConfirmationNamesRecorder`, `…SelectCallsEngine`, `…MuteTogglesStream`; `SectionMapper.OnlySelectedRadioInRadioSection`; `MainViewModel.SelectionChangeMovesModeAndLabel`; `SettingsPanel.RebuildsRadioSectionOnSelection` (no settings sent).
- [ ] **Step 2: Run** `-Filter "FullyQualifiedName~Receivers|FullyQualifiedName~SectionMapper|FullyQualifiedName~MainViewModel|FullyQualifiedName~SettingsPanel"` → FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the filter → PASS; all Shell tests.
- [ ] **Step 5: Commit:** `feat(shell): receivers view-model; the Radio section follows the selected receiver`

### Task 17: [app] Receivers UI, chip click selects, per-receiver audio

**Prerequisite:** M3 (Tasks 5 and 15).

**Files:**
- Create: `app/src/ZeeSDR.App/Views/ReceiversBar.xaml(.cs)`, `app/tests/ZeeSDR.App.Tests/UiReceiversTests.cs`
- Modify: `app/src/ZeeSDR.Native/Render/RendererHost.cs` (raise `VfoSelectRequested(string)` for `ZSR_REQ_SELECT_VFO`), `app/src/ZeeSDR.App/Controls/WaterfallView.xaml.cs` (forwards it to `ReceiversViewModel.Select`), `app/src/ZeeSDR.App/Views/SidePanel.xaml(.cs)` (the receivers bar at the top of the Radio section: one pill per receiver with its accent colour, mute and remove; "Add receiver"), `app/src/ZeeSDR.App/AutomationIds.cs`, `app/src/ZeeSDR.App/SelfTest/SelfTestRunner.cs`, `app/tests/ZeeSDR.App.Tests/SelfTestTests.cs`, `app/tests/ZeeSDR.Native.Tests/RendererHostTests.cs`

**Interfaces:**
- Consumes: Task 16; the renderer's select request (Task 5).
- Produces (AutomationIds): `ReceiversBar`, `ReceiverAdd`, `Receiver:<name>`, `ReceiverMute:<name>`, `ReceiverRemove:<name>`.
- Self-test step (late, restoring): `receivers` (add "Radio 2", select it through the view-model, check the Radio section's owner changed and two VFOs reach the renderer, remove it, check selection returned to "Radio").

- [ ] **Step 1: Write the failing tests:** `RendererHost.SelectRequestRaisesEvent` (Native, offscreen renderer, synthetic click); `UiReceivers.AddSelectRemove` (the Radio section's rows follow the selected receiver; the chip colours differ); `UiReceivers.AddDisabledAtFour`; `SelfTest.PassesWithFileSource` includes `receivers`; `UiSettings.SimpleShowsAboutTenControls` exactly 10 (the receivers bar is section UI).
- [ ] **Step 2: Run** `-Filter "FullyQualifiedName~Receivers|FullyQualifiedName~RendererHost|FullyQualifiedName~SelfTest|FullyQualifiedName~UiSettings"` → FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the filter → PASS; full app suite (batch point); record the self-test duration.
- [ ] **Step 5: Commit:** `feat(app): more than one receiver — add, select by clicking its VFO, mute, remove`
- [ ] **Step 6:** Push `phase3a-shell` (batch point).

### Task 18: [all] Docs, handoff, final verification

**Files:**
- Create: `docs/superpowers/phase3a-handoff.md`, `docs/superpowers/phase3a/*.png`
- Modify: `README.md` (status; "Bookmarks and station lists", "Recording", "Scanning", "More than one receiver" paragraphs; where starter lists and band plans live), `docs/INSTALL.md` (the recordings folder and its size note), `docs/superpowers/plans/ROADMAP.md` (3a → Done with links; 3b next), `docs/module-porting.md` (the methods section from Task 3 is present; add the recorder/scanner as examples of action + telemetry modules)

- [ ] **Step 1: Final merge:** merge `phase3a-native` into `phase3a-shell` (it already contains M1–M3; this brings any later Lane N fix), then build both configurations.
- [ ] **Step 2: Full verification, Debug and Release:** `cmake --build build/all-x64-<cfg> -j 6`, `ctest --test-dir build/all-x64-<cfg> -j 2 --output-on-failure` (only the 1b/1d expected skips and `Receivers.TwoStreamsOpenAudioSink` without devices), `scripts/build-app.ps1`, `scripts/test-app.ps1` (only the 1c/1d allowed non-passes), `scripts/package.ps1 -Version 0.2.0 -NoInstaller` (its self-test passes from the packaged folder, `stationlists\` and `bandplans\new-zealand.json` are in it). Record the totals.
- [ ] **Step 3: Screenshots** with `--screenshot` (dark and light): `bookmarks.png` (lists, a starter list added), `chips.png` (the FM band with named chips, one priority chip), `recordings.png`, `scanner.png` (listening, hits table), `receivers.png`. Inspect each with the Read tool: nothing clipped, brand colours, readable text. If a scene needs opening first, extend `--screenshot-scene` (1d R36) in its own commit with review.
- [ ] **Step 4: Write the handoff** in the 1d handoff's structure: what shipped, expected skips and known flakes, known limitations (starter lists are channel plans, not station names; auto level heuristics; the feasibility outcome of P11; WAV parts instead of RF64), deferred minors, the planner's calls P1–P16 with any changes, the owner [HW] batch below, and notes for 3b (the hooks above).
- [ ] **Step 5: Commit:** `docs: Phase 3a handoff, README listening-tools sections, roadmap`
- [ ] **Step 6:** Push and open a draft PR `phase3a-shell` → `phase3` (or report local totals if Actions is blocked). Do not merge (the owner decides).

## Phase 3a exit criteria

- **Station list (first deliverable, after Task 8):** bookmark lists can be created, renamed, coloured, hidden, deleted; bookmarks edited in place; lists imported from SDR++ frequency manager JSON, ZeeSDR JSON and CSV, and exported to all three; starter lists offered by region; the toolbar names the tuned station from your lists when there is no RDS and prefers RDS when there is; the waterfall labels stations in their list colour, with the tuned one always readable.
- **Band plans:** a New Zealand plan ships and is picked for NZ; every band type in every shipped plan has a plain-language hint card with "Tune here".
- **Find FM stations:** one sweep builds an editable "FM stations" list named from RDS where stations send it.
- **Recorder:** Record on the toolbar (and `Ctrl+R`) records the sound you hear or the raw radio signal into `%USERPROFILE%\ZeeSDR Recordings` (changeable); the status bar shows it; every way a recording can end leaves a valid WAV and a plain sentence; IQ recordings play back in ZeeSDR at the right frequency.
- **Scanner:** scans a bookmark list or a preset's band or a custom range, stops on activity with an automatic level, skips and locks out, shows hits, and stops with a reason when you tune by hand or the radio stops.
- **Receivers:** up to 4 receivers inside the band, selected by clicking their VFO, each with its own audio and settings (or, if P11's gate failed, selection only and Tasks 16–17 recorded as 3b).
- **Beginner rules:** every new setting has full help; Simple still shows exactly 10 setting rows; nothing is sent or added without a user action.
- **Build and tests:** ABIs zse 3 / zsr 2 with exact-match checks; all CTest and `dotnet test` suites pass locally (Debug and Release) and on CI (or local totals recorded if Actions is blocked).

## Risks

- **WAV size and OneDrive.** WAV stops at 4 GiB (about 7 minutes of 2.4 MS/s IQ); rollover parts avoid it, and the default folder avoids OneDrive's redirected folders. RF64 stays off as upstream has it.
- **Baseband rate with decimation.** Upstream reads the pre-decimation rate at start; Task 9's `BasebandRateMatchesEffectiveRate` pins the fix.
- **Scanner retune speed.** Each RTL-SDR retune plus settle costs about 250 ms; a list spread over many megahertz scans slowly. The section shows channels per second; the default dwell is an advanced setting.
- **Auto level false stops** on dense FM or noisy HF bands; the margin is adjustable and [HW] item 10 tunes the default.
- **Two audio streams** through RtAudio/WASAPI may not open on every device (P11 gate).
- **Starter-list data** must match published channel plans; tests pin anchors and the owner checks NZ ones.
- **Merge conflicts between lanes** at M1–M3, limited by the file-ownership rule; FakeEngine and `IEngineClient` are Lane S only.
- **CPU on the dev machine** with two lanes building: the throttle notes above.
- **UI tests at 1024×768** with a busier toolbar (Record, station label): the Record button joins `FitToolbar` and the "More" menu; `toolbar-narrow` must pass.

## Owner [HW] batch (needs you, the RTL-SDR, an antenna and an unlocked desktop)

From the `phase3a-shell` worktree after `. scripts/devshell.ps1`, `cmake --build build/all-x64-release -j 6` and `scripts/build-app.ps1 -Configuration Release`; run `app\src\ZeeSDR.App\bin\x64\Release\net10.0-windows10.0.26100.0\win-x64\ZeeSDR.exe`. Items that say "fresh" add `--config-root C:\ZeeSDR-trial-<n>`. Items 1–4 can run after Task 8.

1. **Your SDR++ list:** Bookmarks → ⋯ → Import…, pick your SDR++ `frequency_manager_config.json`. Your lists appear with their names; chips show on the waterfall. Export one list as SDR++ JSON and load it in SDR++: it reads.
2. **Names without RDS:** tune to a station in your list that has no RDS (or turn RDS off in the FM preset): its name shows beside the frequency at once. Tune to one with RDS: the RDS name shows and your list's name is in the tooltip. Rename a bookmark: the label follows.
3. **Starter lists and the NZ band plan:** fresh. The Bookmarks section offers UHF CB (NZ and Australia) first. Add it and Marine VHF; check channel 5, 35 and 16 notes read sensibly. Display → Band plan shows "New Zealand"; hover the FM, marine and airband strips: the hint cards make sense to a beginner. Note any channel or band edge that is wrong for NZ.
4. **Labels zoomed out:** zoom out over the whole FM band with a full FM list: the station you're tuned to always keeps its label; list colours show.
5. **Find FM stations:** Bookmarks → ⋯ → Find FM stations, Start. It takes about 3 minutes; note how many stations it found and how many had names. Rename one in the results, Save. Compare with the stations you know.
6. **Record what you hear:** tune an FM station, press Record (or Ctrl+R) for a minute, press it again. The status bar showed the time and size; the Recordings list has the file named with the station; Play in Windows plays it.
7. **Record the radio signal:** Advanced → Recorder → What to record: The raw radio signal (IQ). Record 30 s; note the size estimate. In Recordings press Play in ZeeSDR, then Start: the same station plays at the same frequency.
8. **Pull the plug:** start a recording, unplug the RTL-SDR. The recording stops with "because the radio stopped", and the file plays.
9. **A full drive (optional):** set the folder to a nearly full USB stick, record IQ: it stops with "the drive is almost full" and the file plays.
10. **Scan a list:** scan UHF CB (or Marine VHF): it stops on activity, Skip moves on, Lock out never stops there again, the hits table fills. Tune by hand during a scan: it stops and says why. Scan Airband (AM): with Automatic level, does it stop on real traffic and not on noise? If not, note the margin that works.
11. **Two receivers:** Radio section → Add receiver, place it on a second FM station in view: both are audible; mute one; click each VFO on the waterfall: the Radio section follows. Remove it.
12. **Record the second receiver:** with two receivers, record the second while listening to the first.
13. **Narrator and keyboard:** Narrator reads the bookmark editor, the starter-lists dialog, the scanner section and the finder dialog; edit a bookmark using only the keyboard.
14. **Close while busy:** close ZeeSDR while recording, while scanning and with the finder running. No "ZeeSDR stopped working", no 0xc000027b in the Application log, and the recording's file plays.
15. **Still pending:** the 1d and 1e [HW] batches and owner checks ([phase1d-handoff.md](../phase1d-handoff.md), [phase1e-handoff.md](../phase1e-handoff.md)).
