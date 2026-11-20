<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# Phase 5a handoff (first pass: signal finder, notices, source offer, About box, crash-safe log)

Completed 2026-11-21 on `phase5a-shell` (Lane N work merged in from `phase4a-native`). The
[pre-flight rulings](plans/2026-11-20-phase5a-preflight.md) override [the plan](plans/2026-11-20-phase5a-polish.md) and
trim it: this is the **first** 5a pass. Tasks 5, 6, 7, 9 and most of 8 are deferred to a second 5a pass.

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
- Ctrl+Shift+F (Find signals) gives screen-reader users no spoken confirmation; it needs two help-pack keys.

## Deferred to the second 5a pass
- Tasks 5 (localisation core), 6 (every literal into the pack), 7 (culture-safe numbers), 9 (high contrast, 200% text,
  focus visuals, reduced motion) and the rest of Task 8.
- The **stretch light Task 8 was NOT done**: names for every focusable element, the waterfall automation peer, and Esc
  returning focus.
- Carried forward with them: I4, I5, I6 (above), M7 (signal chips use the culture overload once Task 7 lands).

## Hooks for 5b
- Data text for translation: preset text, band hints, station-list text and band-plan text.
- Signal chips carry a `hint`; the `signals` method can feed the scanner and "record when a signal appears".
- `HelpPack.ForCulture` plus the pseudo audit await Task 5; engine message ids are the missing piece.
- The source zips and SHA-256 files feed a winget manifest.

## Test totals (end of this pass, Debug x64, ZEESDR_TEST_NO_AUDIO=1 and ZEESDR_TEST_NO_RTLSDR=1)
- Engine CTest: 1026 passed, 0 failed (hardware and long-bench tests skipped).
- Shell 835 passed, 3 skipped (838); Native 87/87; App UI 97/97. No flakes, no fix commits in the final run.

## Owner [HW] checklist (RTL-SDR and antenna)
1. **Find signals on the FM band** marks stations; Tune, Next and Previous, and double-click snap work.
2. **Narrator** announces Find signals results and next/previous.
3. **About box:** every button works, and Copy details pasted into Notepad holds nothing personal.
4. **Unclean exit:** kill the app from Task Manager; the next start shows one notice; a normal close then start shows none.
5. **Log rotation:** run many sessions; old parts are pruned and the log folder stays bounded.
6. **Packaged portable zip** runs on a clean profile.
7. **Source zips** sit beside the installer; `SOURCE.txt` wording is clear.
8. **THIRD-PARTY-NOTICES.txt** opens from the About box.
9. Still pending from earlier phases: the 1d, 1e, 3a, 3b and 4a [HW] batches (owner-trial-2026-11-20.md).
