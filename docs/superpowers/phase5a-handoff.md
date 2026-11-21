<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# Phase 5a handoff (both passes: signal finder, notices, source offer, About box, crash-safe log; localisation, culture numbers, high contrast, accessibility)

Completed 2026-11-21 on `phase5a-shell` (Lane N work merged in from `phase4a-native`). The
[pre-flight rulings](plans/2026-11-20-phase5a-preflight.md) override [the plan](plans/2026-11-20-phase5a-polish.md) and
trim it. The **first pass** shipped Tasks 1 to 4, 10, 11 and 12; the **second pass** shipped Tasks 5, 6, 7, 8 and 9
(listed after the first-pass tasks under "What shipped").

## What shipped

### Task 1: signal detector library (engine, 51809889)
- `engine/zeesdr/detect/`: noise floor, peak picking, averaging and tracking, as a pure library.
- The scanner shares the noise helpers through `detect/noise.h` (ruling I9); `test_scan_logic` is unchanged.

### Task 2: Signal Finder module (engine, 364c75f2)
- A ZeeSDR-own module, **off by default**, that marks active signals from the FFT.
- `enable()` and `disable()` are idempotent. `disable()` joins the worker, clears the signals under the mutex, then
  publishes off, count 0 and seq+1 (I8). A threshold change sets an atomic reset flag the worker consumes. Source state
  comes from SOURCE_STARTED and SOURCE_STOPPED.

### Tasks 3 and 4: notices and source offer (packaging, bb834362 and e7d19809)
- **Third-party notices:** a manifest, licence texts, a generator and a coverage check. Only ZeeSDR's own DLLs
  (`ZEESDR_MODULE_TARGETS`, zeesdr_core, zeesdr_render, ZeeSDR*) are exempt; every other DLL or EXE must match a
  manifest entry (I3).
- **GPL source offer:** `scripts/package-source.ps1` builds the source zips (third-party archives picked via each port's
  SPDX file, port directories, overlay ports and the vcpkg baseline; test-only and host-only ports listed with the
  reason, B1). `SOURCE.txt` says the zips are distributed with the installer at no charge and that anyone passing
  ZeeSDR on must meet GPLv3 section 6 (I2). `.gitattributes` has `export-ignore` for `docs/superpowers/`. The version
  is commit-stamped (7 to 40 hex digits accepted, 12 shown, M5).

### Task 10: signals in the shell (fc908467)
- Signals client, list, mode guess, waterfall chips, **click snapping** and next/previous.
- Ruling B2: snapping applies only when no shown bookmark chip, signal chip or band centre lies within 1 Hz of the
  requested Hz. `SnapHz` reads an immutable snapshot swapped atomically, on the render thread, never touching `Items`.
- Chips use the invariant FrequencyText and a constant colour plus SystemColors.

### Task 11: Find signals UI (bfd7a7d3)
- Toggle, Signals section, keyboard next/previous (Ctrl+]) and Narrator announcements, and the self-test step
  `signals-find`.

### Task 12: About box v2, FileLog, SessionMarker (77e8cf3b, WIP 0c6299c0, test fixes 3d506fa3 and 348ea909)
- About box with build, licences, source and Copy details; `FileLog` with crash-safe rotation; `SessionMarker` and the
  unclean-exit notice; `--test-crash` (sets SEM_NOGPFAULTERRORBOX and WER_FAULT_REPORTING_NO_UI).
- I7: the marker holds the PID, process start time and boot time, and begins only after the single-instance check is
  won. A run counts as unclean only if that PID is not running with that start time and the session began after the
  current boot. Only the unhandled-exception line is flushed to disk. Prune matches the part files.

### Second pass

#### Task 5: localisation core (22e3b4ae)
- `TextTemplate` (single pass; `Fill` strips pseudo brackets; Strict mode), `PseudoLocale` (qps-ploc), `HelpPack.ForCulture`
  with a fallback chain, `ParseLocalised` refusing bad packs, `Pseudo()`, `HelpResolver.Label/Option/Display`.
- Embedded `help.*.json` glob (M3 kept). `CommandLine`: `--ui-language`, `--text-scale` (1.0 to 2.25),
  `--high-contrast-test`, `--culture`, `--self-test-steps`.

#### Task 6: every literal into the pack (fa240616)
- `{loc:S}` markup extension; all XAML and code-built literals moved into the pack (about 221 keys).
- `LocalisationLintTests`: XamlHasNoLiteralText, CodeHasNoLiteralUiText, XamlKeysExist, PackTemplatesUseKnownTokens,
  NoTappedHandlersOnPanels (the I6 source lint). `l10n-allowlist.txt` (ZeeSDR brand, logo halves, ZeeSDR.Stats);
  `HelpKeys.DynamicPrefixes`; `SignalsViewModel` moved to `TextTemplate`.
- Ctrl+Shift+F now announces (`signals.shortcutOn` and `signals.shortcutOff`); this resolves the earlier known limit.

#### Task 7: culture-safe numbers (dd65698a)
- `UiFormat`, `UiNumber` (I4: "1.234,5" refused; thousands groups are exactly 3 digits), `FrequencyText` culture overloads,
  `ValueText` follows the culture, `IReadBackFormatter`, `ReadBackGuard`, `CultureNumberFormatter`.
- Saved names are invariant; bookmark search matches both forms; `--culture` is applied.
- CA1304, CA1305, CA1307, CA1309, CA1310 and CA1311 are errors in product code (suggestions in tests).
- `FrequencyText.TryParse("1.234,5")` is unchanged (the ruling covers `UiNumber` only).

#### Task 9: high contrast, text size, reduced motion (6b669918)
- `HighContrastDisplay` (renderer mapping only, I6), `HcColors` and `ChipColor`, reduced motion via `SetAnimateViews`,
  `Brand.xaml` Zs* brushes in Default, Light and HighContrast.
- `TextScale` (`--text-scale`; large layout at 1.5 and above). `ContrastWatcher`: `HighContrastChanged` is refused on an
  unpackaged app, so it falls back to `UISettings.ColorValuesChanged`.
- Self-test steps `layout-audit` and `high-contrast`; `BrandTheme.NoLiteralFontSize` lint.
- Unpackaged-app note: `Application.Resources` throws in the App constructor, so `TextScale` applies in `OnLaunched`.

#### Task 8: Narrator and keyboard accessibility (c41a5c9a)
- `A11yAudit`, `PseudoAudit` (allowlist at `app/src/ZeeSDR.App/SelfTest/pseudo-audit-allowlist.txt`, I5 data text).
- F6 and Shift+F6 `RegionNavigator`; `WaterfallAutomationPeer` (name, help text, ItemStatus); landmarks and headings;
  access keys from the pack.
- Tab-stop fixes (sections list uses TabNavigation Local; NotificationArea is not a tab stop); Esc returning focus is
  covered by tests.
- Bug fixed: `Main.Help` (the help pack is now set before the view-models). Some Shell status-bar sentences moved into the pack.

### Other work on the branch
- Presets reset leftovers and match band standards, About button, author and email, ISS 437.800 (05c22a43).
- VOR "No lock" shows no needle (f6fe609e, bf19c3f5); the scanner sentence clears on stop (d5c617e4); a double-click
  tunes exactly (6ee41161); the scanner range follows the preset (2a1508e1); the tune-tip test repeats Got it
  (ad6ee0c2); every test sets `ZEESDR_TEST_NO_RTLSDR=1` (ce5654b9). Phase 4a branches were merged in
  (a869b5ed, c3eb3183).

## Rulings applied
B1, B2, I2, I3, I7, I8, I9, M1 to M6 and M9 as above. I4, I5 and I6 are **carried forward** to the second pass: UiNumber
follows the FrequencyText separator rule ("1.234,5" refused) with `IReadBackFormatter`; preset, band-hint, station-list
and band-plan text are data, allowlisted by automation id, `TextTemplate.Fill` strips pseudo brackets, `HelpKeys.DynamicPrefixes`
added; `--high-contrast-test` covers the renderer mapping only, a `BrandTheme.NoLiteralFontSize` lint, and a source lint
for Tapped handlers on Border, Grid or StackPanel.

## Deviations
- **Click-snap test:** it uses a snapInterval of 1 Hz and a click 700 Hz above the carrier (not a round offset), and a
  double-click, per B2.
- **Signals click snapping:** it snaps single clicks too; the B2 exclusions keep clicks on chips exact.
- **Self-test step `signals-find`** sits after the `bookmark` step.
- The release.yml change (M8) was made but is optional.

## Known limits and notes
- **I7:** a native crash leaves **no engine INFO lines** in the log (only the managed unhandled-exception line is
  flushed).
- **M9:** Windows Error Reporting may still collect a minidump.
- **Licensing questions for the owner:**
  - Does WinUI count as a "System Library" under GPLv3? A GPLv3 section 7 additional permission is optional.
  - A section 6(b) written offer with a contact is an owner decision.
- **Not verified:** ISCC and the installer page, and the release.yml change. No installer was built in this pass.
- Zip entry names in the source zips use backslashes.

## Deferred and known limits (after the second pass)
- About 60 Shell view-model English sentences are still in code: MainViewModel (~12), ImportViewModel (~4), PresetApplier
  (~7), ImportApplier (~25), BookmarkFiles (~5), LocalFilePath (5), PresetPickerViewModel (1), SettingViewModel (4),
  SettingBackends (1). Several `help.Text(..).Replace("{x}", ..)` calls should become `TextTemplate.Fill` (AboutDialog,
  LanWarningDialog, RecordingsSection, MainWindow, DecoderViews).
- Pseudo-locale with 2.25x text still has about 13 layout problems (side-panel plain-string buttons do not wrap; "No
  programs connected." runs past the panel edge). Dialogs and flyouts are not in the layout audit.
- Empty-box placeholder hints clip in the file and folder setting boxes.
- ItemStatus is not pushed live when the count changes. F6 is not listed in the palette or Signals help.
- The pseudo audit checks TextBlocks, hints and focusable names only (not tooltips).
- The waterfall peer name uses the whole band, not the zoomed view.
- `TabReachesRequiredControls` runs only at the compact toolbar width.
- CA rules are suggestion-only in tests.
- Mixed line endings (LF in some CRLF files; git normalises).
- Real high-contrast themes, real Windows text size and animation-off need the owner's manual batch.
- **5b:** engine and descriptor sentences; preset, band-hint, station-list and band-plan text as translation inputs; a
  real translation.

## Hooks for 5b
- Data text for translation: preset text, band hints, station-list text and band-plan text.
- Signal chips carry a `hint`; the `signals` method can feed the scanner and "record when a signal appears".
- `HelpPack.ForCulture` and the pseudo audit exist now; engine message ids are the missing piece.
- The source zips and SHA-256 files feed a winget manifest.

## Test totals (end of the second pass, Debug x64, ZEESDR_TEST_NO_AUDIO=1 and ZEESDR_TEST_NO_RTLSDR=1)
- Engine CTest: 1036 tests. The full `-j 2` run had one failure, `SignalFinder.EnabledPersistsAcrossInit`, a flake under
  load; it passed 5 of 5 reruns singly. Hardware and long-bench tests are skipped.
- Shell 882 passed, 3 skipped (885); Native 87/87; App UI 114/114 (about 8 minutes). No UI flakes, no fix commits in the
  final run.

## Owner [HW] checklist (RTL-SDR and antenna)
1. **Find signals on the FM band** marks stations; Tune, Next and Previous, and double-click snap work.
2. **Narrator** announces Find signals results and next/previous.
3. **About box:** every button works, and Copy details pasted into Notepad holds nothing personal.
4. **Unclean exit:** kill the app from Task Manager; the next start shows one notice; a normal close then start shows none.
5. **Log rotation:** run many sessions; old parts are pruned and the log folder stays bounded.
6. **Packaged portable zip** runs on a clean profile.
7. **Source zips** sit beside the installer; `SOURCE.txt` wording is clear.
8. **THIRD-PARTY-NOTICES.txt** opens from the About box.
9. **Narrator** pass through the F6 regions and the waterfall name.
10. **Ctrl+Shift+F** gives a spoken confirmation.
11. **Windows high-contrast themes** (Aquatic and Desert): check the look.
12. **Text size slider at 200%**: the layout holds.
13. **Animations off** in Windows: the app respects it.
14. **Comma-decimal region** (for example German): type "100,3" in the frequency box and in number boxes.
15. **`ZeeSDR.exe --ui-language qps-ploc`**: check the visual look.
16. Still pending from earlier phases: the 1d, 1e, 3a, 3b and 4a [HW] batches (owner-trial-2026-11-20.md).

## Reduce hiss & static (owner request, added after the second pass)

Built on this branch after the Phase 5a work; rulings, measurements and the owner [HW] listening checklist are in
[noise-reduction.md](noise-reduction.md). In short:
- **Engine:** `engine/zeesdr/audio_nr/noise_reduction.h` (static blanker, STFT hiss reducer, auto-notch, treble cut; header only,
  18 unit tests) and a `NoiseReductionBlock` last in the radio's audio chain. Settings `noiseReduction` (Off, Light, Medium, Strong,
  Custom; Simple tier) and, once a level is chosen, `hissReduction`, `staticBlanker`, `trebleCutEnabled`, `trebleCutHz`,
  `autoNotch` plus readouts `hissCutDb`, `clicksPerSec`, `notchedHz` (Advanced). Per mode, persisted with the radio config; WFM, NFM, AM,
  DSB, USB and LSB only.
- **Presets:** optional `noiseReduction` field; `PresetApplier` sets it and resets it to Off when a preset names none.
- **Shell:** no new view model; the generated settings UI draws the choice, the sliders and the readouts. Help-pack value hints for the
  three sliders; the fake engine's `visibleWhen` gained `!=`; the schema fixture gained the nine descriptors.
- **Tests added:** engine `NoiseReduction.*` (18) and `Radio.NoiseReduction*` (2), Shell preset and panel tests (7), one App UI test
  (`ReduceHissAndStaticChoiceRevealsItsDetail`).
- **Totals for this work (Debug x64, ZEESDR_TEST_NO_AUDIO=1 and ZEESDR_TEST_NO_RTLSDR=1):** engine CTest 1056 listed, 1049 run,
  1048 passed on the full `-j 2` run; the one failure, `Recorder.RateChangeRollsOverAtOnce`, is a timing flake under load (passed 3 of 3
  singly) and not touched by this work. Shell 888 passed, 3 skipped; Native 87/87. App UI 115: the full run had 7 failures: six were
  foreground and keyboard flakes (the owner was using the PC; every one passed when rerun singly) and one,
  `SimpleCountUnchanged`, was the Simple row count (8 to 9), fixed in aa95c55f. CPU of the reducer: 0.4 % of one core, optimised build.
## Owner decisions on the GPL source (recorded 2026-11-21)

- **Source is bundled (GPLv3 section 6(a)).** Every release carries the Corresponding Source: `scripts/package.ps1` builds
  `ZeeSDR-<ver>-source.zip` and `ZeeSDR-<ver>-third-party-source.zip` before the portable zip and copies them, with a
  `README-SOURCE.txt` (made from `installer/README-SOURCE.template.txt`: what the zips are, the full commit, how to rebuild,
  the licences, contact), into `<app folder>\source\`. The installer installs that folder to `{app}\source` and adds a
  Start-menu entry "ZeeSDR source code". The standalone zips and their `.sha256` files are still produced as release assets.
  About's "Get the source code" opens the local `source` folder when it exists, else `SOURCE.txt`.
- **Build check:** `scripts/check-source-bundle.ps1` (run by package.ps1, covered by `SourceBundleCheckTests`) fails the build unless
  the portable zip holds both source zips (byte-identical to the standalone ones), `README-SOURCE.txt`, `LICENSE.txt`,
  `ADDITIONAL-PERMISSIONS.txt`, the notices, and `installer/zeesdr.iss` installs `source\*` and has the shortcut. The existing
  check that COMMIT.txt matches the built commit stays. `-NoSourceZip` skips the installer (an installer must carry its source).
- **Section 6(b) written offer is not needed:** the source travels with the binary, so there is no three-year offer to keep.
- **Section 7 additional permission added:** `docs/ADDITIONAL-PERMISSIONS.md` (shipped as `ADDITIONAL-PERMISSIONS.txt`) lets ZeeSDR
  be linked with and distributed alongside the Microsoft WinUI, Windows App SDK and .NET runtime components. It is referenced from
  README, THIRD-PARTY-NOTICES.txt (so About's "Open source licences"), SOURCE.txt, README-SOURCE.txt and the About licence text.
  It covers ZeeSDR's own code only, not SDR++ or other third-party code. **A lawyer should confirm the wording before wide
  distribution.**
- **About box links (owner request):** a "ZeeSDR on GitHub" link (https://github.com/TheZeekA/ZeeSDR) sits under the Developed-by line,
  and the SDR++ credit ("ZeeSDR is built on SDR++ by Alexandre Rouma (AlexandreRouma) and its contributors.", link "SDR++ on GitHub")
  is near the bottom. Both URLs are in Copy details, README-SOURCE.txt (and the README for the project page); the notices
  carry SDR++'s copyright line and its GPLv3 text. **The ZeeSDR repository is private for now, so that link 404s for anyone else
  until it is made public** (nothing to code). "Get the source code" still opens the local `source\` folder (the source that
  matches the build), falling back to SOURCE.txt.

## Owner decision: the side panel starts collapsed (recorded 2026-11-21)

- **Request:** "When you open the app can we have all the options on the left not fully expanded unless selected."
- **Behaviour:** every section of the left panel (Radio, Source, Audio, Display, Bookmarks, Signals, Recorder, Decoders, Connections,
  General and any engine-owned section) starts as its header only on every launch. A section opens when the user chooses its header
  (click, Enter or Space, or the expand/collapse pattern for assistive technology) or when a feature opens it on purpose:
  `SettingsPanelViewModel.Reveal` (command palette, help links, notifications, first-run wizard results) and the new
  `OpenSection` (Find FM stations opens Bookmarks once stations are saved). Several sections may be open at once.
- **Not saved:** the open state is no longer persisted (`SectionExpanded` stays in `shell.json` only so older files still load; it is
  ignored and not written). The section **order** is still saved.
- **Nothing essential is hidden:** Start/Stop, frequency, mode, tier and presets are in the toolbar; the Radio section holds
  bandwidth, squelch, volume and noise reduction, one click away. The receivers bar lives inside the Radio section, so it too waits for a click.
- **Spurious opening:** the only code that sets `IsExpanded = true` is `Reveal`/`OpenSection` (user-initiated) and the self-test, which
  saves and restores the state. The "Bookmarks section expanding by itself" report was the Expander showing a state its view-model
  didn't have in a recycled container; `SidePanel` re-syncs the Expander from the view-model on container change and load (kept).
- **No header summary lines** (such as "Scanner: off"): there is no cheap, already-localised summary per section, so none was added.
- **Accessibility:** unchanged mechanism (an `Expander`, whose header button exposes the expanded/collapsed state, name, heading level 2
  and context menu); WinUI honours the system animation setting, so reduced motion gives no animation.
- **Tests:** Shell `EverySectionStartsCollapsed`, `SectionsOpenOnlyOnADeliberateActionAndTheyAreIndependent`, and the persistence test now
  asserts nothing is saved; App UI `SectionsStartCollapsedAndOpenWhenChosen` plus the rewritten Bookmarks tests. UI tests open the
  sections they drive through `UiToolbar.WaitReady` (which expands all unless told not to) and `SetTier`.

## Owner decision: gain on the toolbar (recorded 2026-11-21)

- **What:** a compact gain control sits between the mode picker and the Record button: an "Auto" toggle (default on) and, only while
  Auto is off, a slider with the gain in dB and its value ("27.7 dB"). Tooltip: "Turn down if strong stations smear across the screen;
  turn up if everything looks flat." (the Auto toggle's tooltip says what Auto does first). Names, tooltip and access key (A) are help-pack
  strings (`gain.*`, `accessKeys.gain`). The slider is a normal WinUI slider (arrow keys, Home/End), the toggle is a toggle button.
- **Single source of truth:** `GainToolbarViewModel` (`MainViewModel.Gain`) holds no gain state of its own. It reads the selected
  source's `gainMode` and `gain` from the settings catalog (the values the side panel's Gain rows show) and writes them to the engine;
  catalog echoes update the toolbar and the panel together. A write is skipped when the value is within half a step of the current one
  (the slider echoing a snapped value), and the engine's echo is ignored for 300 ms after a drag so the thumb does not jump.
- **Range from the source:** minimum and maximum come from the source's own `gain` descriptor (the RTL-SDR reports its tuner's table
  ends and the descriptor follows a device change). Arrow keys move a fiftieth of the range (about 1 dB), at least the descriptor's step;
  the engine snaps the value to the tuner's nearest real step. The tuner's individual gain steps are not exposed to the shell, so the
  slider is continuous between the ends rather than a list of the exact steps; exposing the table would need an engine-side addition.
- **No gain control:** a source without both `gainMode` (auto and manual) and `gain` (a File source) hides the control
  (`IsAvailable` false, `UnavailableText` "This source has no gain control.").
- **Presets:** presets never write `gain` or `gainMode` (unit test `PresetsNeverWriteTheGain` applies every shipped preset).
- **Narrow windows:** the control is the last thing to go into the More menu. The toolbar now has 8 steps (0 to 7): at step 6 the slider
  narrows to 80 DIP and drops the dB text; at step 7 the control moves into More as "Automatic gain" (checkable), "Lower gain" and
  "Higher gain". With Auto on (the default) the control is one 56 DIP button, so the existing 1024 px layouts are not pushed further.
  The self-test's `ToolbarProblem` also checks the gain control is on the toolbar or in More.
- **Tests:** Shell `GainToolbarViewModelTests` (6: default and range from the source, auto/manual writes, sync from the engine/panel and
  back with no feedback writes, hidden for File, a changed range, presets); App UI `UiGainTests.AutoSwitchShowsTheSliderAndFollowsThePanel`.

## Owner decision: squelch next to gain, and visible labels (recorded 2026-11-21)

- **What:** a squelch control sits right after the gain control: an On/Off switch (default off) and, only while the squelch is on, a
  slider with the level in dB ("-85 dB"). Both groups now carry visible text labels, "Gain" and "Squelch", in front of their controls
  (help-pack strings `gain.label`, `squelch.label`), not only tooltips and automation names. Tooltip: "Squelch silences the radio when
  no station is strong enough. Raise it until the hiss stops; lower it if you miss quiet stations." Narrator names: "Gain, automatic"
  (the Auto switch; `gain.autoName` changed from "Automatic gain"), "Squelch on or off", "Squelch level". Access key Q for the squelch
  switch (A stays on gain).
- **Single source of truth:** `SquelchToolbarViewModel` (`MainViewModel.Squelch`) holds no state of its own. It reads the selected
  radio's (`SelectedVfo`, else the first radio instance, the same owner the presets use) `squelchEnabled` and `squelchLevel` from the
  catalog and writes them to the engine; echoes update the toolbar and the Radio section's rows together. The same 300 ms echo
  suppression and half-step skip as gain. The range comes from the radio's `squelchLevel` descriptor (-100 to 0 dB; arrow keys move 2 dB).
- **Hidden where the Radio section hides it:** `IsAvailable` follows the `squelchEnabled` descriptor's visibility (the engine hides it
  in CW, for example; WFM, NFM, AM, USB, LSB and DSB show it). The slider additionally follows the `squelchLevel` row's own visibility,
  so a tone (CTCSS) squelch type keeps the switch but shows no slider (the level means nothing there).
- **Presets:** a preset's `squelch` field, and the reset to off when it names none, go through the engine as before; the toolbar only
  reflects the catalog and writes nothing while a preset applies (`PresetsSetTheSwitchAndTheToolbarNeverWritesDuringThem`).
- **Narrow windows:** the toolbar now has 9 steps (0 to 8). The "Gain" and "Squelch" labels hide at step 5 (with Record going into More);
  the sliders narrow to 80 DIP and drop their dB text at step 6; at step 7 the squelch control moves into More ("Squelch on/off"
  checkable, "Lower squelch", "Higher squelch"), before gain, which moves at step 8 (unchanged items, now one step later). The
  self-test's `ToolbarProblem` checks the squelch control is on the toolbar or in More. Both groups live in one `GainSquelchGroup`
  panel in grid column 7 (no column renumbering). With the squelch off the control is the label and one 48 DIP button.
- **Fake engine:** `FakeEngine` now also re-evaluates `visibleWhen` when `squelchEnabled` or `squelchMode` change (as the real engine
  does), not only `mode`.
- **Tests:** Shell `SquelchToolbarViewModelTests` (11: labels and names from the pack, default and range from the radio, switch and
  slider writes with the panel row following, sync from the panel without writing back, hidden in CW and back, slider hidden for a tone
  squelch, a changed range, presets); App UI `UiGainTests.SquelchSwitchShowsTheSliderAndFollowsThePanel`; the gain UI test expects
  "Gain, automatic" and the label (which at the 1024 DIP test width may already be hidden by step 5).
- **Not verified:** pseudo-locale and 200% text scaling were not looked at by eye; the visual width of the labelled groups at 1024 DIP
  was not measured (the self-test and the full UI suite check for clipping).

## Owner decision: light theme by default (recorded 2026-11-21)

- **What:** `DisplayPrefs.Default.Theme` (and so the `app.display/theme` schema default) is now `light`; it was `system`. A new profile
  starts light whatever Windows is set to. Dark and Same as Windows stay in Settings, Advanced, Appearance, Theme.
- **Saved settings:** an explicit saved value (`system`, `dark` or `light`) is kept. The old implicit default `system` is stored the same
  way as a deliberate choice of it, so the two cannot be told apart and existing profiles are left alone (a profile file without a theme
  gets the new default).
- **Already light-ready:** the brand resource dictionaries, the waterfall renderer's theme flag (follows the shown theme), the caption
  buttons, About dialog and the first-run wizard already had light variants (the wizard overlay uses the theme-independent night
  scrim), so no asset changes were needed. High contrast is unaffected (it maps from the system colours). The Theme row's help text no
  longer says the waterfall stays dark.
- **Tests:** `NewProfilesAreLightAndDarkAndSystemStayChoices`; the clamp test now expects an unknown theme to fall back to light.
- **Not verified:** a by-eye pass of every light-theme surface (focus visuals, disabled states, the D3D11 chrome) was not done; the
  existing light variants are the ones that shipped for the Light choice.
