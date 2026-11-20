# Phase 5a pre-flight review: rulings (accepted 2026-11-20 by the controller)

These rulings OVERRIDE the plan text wherever the two conflict. Each item below is the review's ruling, adopted as written; the review report itself is summarised here.

Lane N continues in the G:\ZeeSDR-wt\phase3a-native worktree, starting from the phase4a-native tip once the 3c work in flight is finished. Lane S continues in G:\ZeeSDR-wt\phase3a-shell. Both lanes merge `phase3` first.

## Blocking
- **B1 – third-party source zip.**
  - `package-source.ps1` runs `vcpkg install --only-downloads` in manifest mode, with the overlay ports, for `engine/` and `render/`.
  - It picks each archive using the port's `vcpkg_installed/x64-windows/share/<port>/vcpkg.spdx.json` (download location plus SHA-512), and fails if any archive is missing.
  - It also packs:
    - the port directory (portfile plus patches);
    - the overlay ports;
    - the vcpkg commit or builtin-baseline.
  - It never copies the whole downloads folder.
  - Test-only and host-only tool ports are excluded, and listed in the manifest with the reason.
  - Include cpu-features (Apache-2.0).
- **B2 – click snapping.**
  - Snapping applies only when no shown bookmark chip, signal chip or band centre lies within 1 Hz of the requested Hz. In practice that means double-click only.
  - `SnapHz` reads an immutable snapshot array that is swapped atomically. It runs on the render thread and never touches `Items`.
  - Tests use a double-click.

## Important
- **I2 – SOURCE.txt and the source zip.**
  - SOURCE.txt says the two zips are distributed together with the installer at no charge, and that anyone passing ZeeSDR on must meet GPLv3 §6 (for example, by including the same zips).
  - No "three years" wording.
  - A §6(b) written offer with a contact is an owner decision.
  - `.gitattributes` gets `export-ignore` for `docs/superpowers/`.
  - The handoff records the question of whether WinUI counts as a System Library, and that an additional permission under §7 is optional.
- **I3 – what counts as ZeeSDR's own binaries.**
  - Only DLLs named after `ZEESDR_MODULE_TARGETS`, plus zeesdr_core, zeesdr_render and ZeeSDR*, count as ZeeSDR's own.
  - Every other DLL or EXE must match a manifest entry. That includes:
    - WebView2;
    - WinRT.Runtime;
    - Microsoft.Windows.SDK.NET;
    - cpu_features;
    - the vendored SDR++ json.hpp (nlohmann, MIT).
- **I4 – number entry.**
  - UiNumber follows the FrequencyText separator rule exactly; "1.234,5" is refused as ambiguous.
  - The read-back guard is generalised through `IReadBackFormatter`, with a test of a non-Hz box under de-DE.
  - Names that get saved use the invariant overloads.
- **I5 – localisation scope.**
  - Preset, band-hint, station-list and band-plan text count as data in 5a. They are allowlisted by automation id and listed as inputs for translation in 5b.
  - `TextTemplate.Fill` strips the pseudo brackets from values it substitutes.
  - `HelpKeys.DynamicPrefixes` is added.
  - `ZeeSDR.Stats` is allowlisted.
- **I6 – testing switches and lints.**
  - `--high-contrast-test` covers the renderer mapping only.
  - Add a lint, `BrandTheme.NoLiteralFontSize`.
  - Use a source lint instead of runtime detection of Tapped handlers on Border, Grid or StackPanel.
- **I7 – the unclean-exit marker.**
  - The marker holds the PID, the process start time and the boot time. A run counts as unclean only if the PID isn't running with that start time and the session started after the current boot.
  - The marker begins only after the app wins the single-instance check.
  - Only the unhandled-exception line is flushed to disk.
  - Prune matches the part files.
  - `--test-crash` sets SEM_NOGPFAULTERRORBOX and WER_FAULT_REPORTING_NO_UI.
  - The handoff documents that a native crash leaves no engine INFO lines.
- **I8 – the Signal Finder's enable and disable.**
  - `enable()` and `disable()` are idempotent.
  - `disable()` joins the worker, clears the signals under the mutex, then publishes off, count 0 and seq+1.
  - The destructor follows the hard rule.
  - A threshold change sets an atomic reset flag that the worker consumes.
  - The ring generation is rechecked, and lap loss is accepted.
  - Source state comes from SOURCE_STARTED and SOURCE_STOPPED.
- **I9 – noise helpers.** `engine/zeesdr/detect/noise.h` holds the inline helpers unchanged. scan_logic.h pulls them in with `using`, and test_scan_logic stays unchanged.

## Minor
- **M1:** the bundled-modules list is kBundledModules, with `enabledByDefault`.
- **M2:** `DrawsBookmarkHints` is false until 3c flips it.
- **M3:** keep the explicit LogicalName and `WithCulture=false`.
- **M4:** reuse `ShellServices.HelpPack`.
- **M5:** AppVersion accepts 7–40 hex digits and displays 12.
- **M6:** the dirty-tree check covers only the build-input folders.
- **M7:** signal chips use the culture overload once Task 7 lands.
- **M8:** the release.yml change is optional.
- **M9:** the handoff states accurately that Windows Error Reporting (WER) may still collect a minidump.

## Trimmed scope
- **Lane N, in order:**
  1. Task 1 (with I9).
  2. Task 2 (with I8), then merge point M1.
  3. Tasks 3 and 4 (with B1, I2, I3), then merge point M2. Until M2, the handoff says to give no build to anyone else.
- **Lane S, in order:**
  1. Task 12 (with I7).
  2. Task 10 (with B2): use the invariant FrequencyText, and give chips a constant colour plus SystemColors.
  3. Task 11 after M1.
- **Lane S stretch:** a light Task 8 — names for every focusable element, the waterfall automation peer, and Esc returning focus.
- **Deferred to a second 5a pass:** Tasks 5, 6, 7 and 9, and the rest of Task 8, applying I4, I5 and I6.
