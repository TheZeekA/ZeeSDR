<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# Phase 3a handoff (listening tools)

Completed 2026-11-20 in two lanes: Lane N on `phase3a-native` (engine) and Lane S on `phase3a-shell` (shell and app),
merged at M1 (737e1df3), M2 (78aa966a) and M3 (e70f8c86, which also brought in Lane N's 3b work). The plan is
[2026-11-20-phase3a-listening-tools.md](plans/2026-11-20-phase3a-listening-tools.md); the
[pre-flight rulings](plans/2026-11-20-phase3a-preflight.md) override it and set the trimmed scope.

## What shipped

### Bookmarks and station lists (Lane S, Tasks 1, 2, 4, 6–8)
- **`bookmarks.json` v2.** Lists can be created, renamed, deleted, shown or hidden and coloured. A bookmark can be edited
  in place and carries notes (up to 500 characters). A file with a version above 2 is read, and copied aside before the
  first save. (d9fc0320)
- **Import and export.** ZeeSDR list JSON, the SDR++ frequency-manager JSON and CSV. A CSV export guards every cell that
  would start a formula, and the import strips that guard again, so CSV files round-trip without loss. UTF-16 files are
  detected even without a BOM. (b246b992, fe784347)
- **Station names without RDS.** When you are tuned to one of your bookmarks, its name shows beside the frequency, with a
  list glyph instead of the RDS mast. The waterfall draws bookmark chips (at most 4 096, hints clipped and dropped first),
  pushed at most four times a second. (2a05501d)
- **The Bookmarks section v2.** It has a list picker with an eye toggle, search, rows with a colour dot and an
  Edit/Remove menu, Add this frequency, Import…, Export… (CSV, SDR++, ZeeSDR list) and Manage lists. The editor, the list
  manager and the starter-list dialog are built in code. (dbb0e1bf, c249a935)
- **Starter channel lists** in `stationlists\`:
  - must have: Marine VHF, UHF CB (NZ/AU), aviation emergency;
  - also: PMR446, FRS/GMRS (US), NOAA weather (US), CB 27 MHz, time signals, APRS and ISS.
- **New Zealand band plan, plain-language band hints, and the NZ region.** (a0ee9f61)

### Find FM stations (Lane S, Task 13–14 halves)
- The finder sweeps the FM band once with the scanner in range mode. The step is 200 kHz in the US and Canada and
  100 kHz elsewhere (ruling I8). It names each station by RDS or by frequency, and merges stations closer than 75 kHz.
- You can rename stations, or leave some out, before saving them as the list "FM stations".
- The dialog has Stop and keep these. Closing the dialog, or the app, mid-sweep stops the scan and puts the radio and the
  scanner back. (e08f3fa7, d460486f)

### Recorder (Lane N Task 9, Lane S Tasks 11–12)
- **Engine (Lane N, 65141374).**
  - Audio or raw-signal (IQ) WAV.
  - The recordings folder follows the ABI 3 folder rules.
  - The size estimate and every way a recording can end leave a valid header, each with a plain sentence.
- **Shell and app (Lane S).**
  - A Record button with Ctrl+R; at narrow widths it moves into the "More" menu, before the presets.
  - A status-bar indicator; click it to stop.
  - A Recordings section listing the newest 20 recordings, with Open folder, Play (its Windows app) and Play in ZeeSDR.
  - The OneDrive warning for IQ recordings.
  - A folder setting control with Browse….
  - (ca41c004, 4a313d7a, f92b0e05, e33b8934)

### Scanner (Lane N)
- **Range mode** with an automatic level (9bd96b6f).
- **List mode** (`target` `list`, `setChannels`, lockouts and a mode per channel). This was the 3b stretch Task 3.
- The hits method with a doorbell (ruling B2).

### RDS (Lane N, 61645f4e)
- A retune resets the RDS decoder: it publishes an empty name and code, then waits 150 ms to settle. You never see a
  stale name or two stations' names mixed together.

### ABIs (Lane N)
- **Engine ABI 3** (9224539f): `zse_call` and `zse_last_call_result`, `zse_select_vfo`, the folder setting type, module
  methods, and engine tasks.
- **Renderer ABI 2** (aefffe73): bookmark chip priority and placement.

## Review rounds
- **Lane N.** Fixes for Tasks 3 and 5 (3371070e), Task 10 (1a714efc), Task 9 (b7cd9d94), and list mode plus the RDS reset
  (bc9001aa).
- **Lane S.**
  - The shell tasks 1–8 (fe784347): editor precision, NOAA numbering, mojibake in the generated lists, minors 1–10.
  - Find FM stations (a5995a83):
    - one event loop;
    - the hits read with the reset and gap rules;
    - only complete RDS names;
    - restores in reverse order;
    - the restore finishes before the app closes;
    - it refuses to start while a scan is running.
  - The recorder UI and the finder's second round (005ed478):
    - the catalog finds the newest recordings in a large folder (bounded heap);
    - the recorder resyncs when its owner is removed or replaced;
    - LaunchRules checks what Explorer and Windows get;
    - finder F1–F4 (it changes nothing when a value can't be read; names are tied to the engine's RDS reset).
  - A security review of the launcher found it sound; its minors were folded into the 3b security commit (ac5651b0).

## Deviations
- Dialogs are built in code rather than in XAML files (simpler; same automation IDs).
- The ZeeSDR list format gains an optional `shown`, written only when false.
- The folder setting control has no "Open" button and no `FolderPathBox`/`FolderBrowse` IDs; the
  `UiRecorder.FolderBrowseAndOpenPresent` test was not written.
- At the narrowest toolbar step Record goes into the "More" menu one step before the preset picker. This keeps the
  presets on the toolbar at the 1 024 DIP test width.
- The shell's folder rules also refuse `NUL .txt` (spaces before the extension), `CONIN$` and `CONOUT$`, with ASCII-only
  case folding. The engine's rules were brought in line in 3b.

## Downgrade note
Builds 1c and 1d read `bookmarks.json` v2, but drop list colours and bookmark notes when they save it. Going back to an
older build loses them.

## Known flakes
- `UiOnboardingTests.TipShownOnceAcrossRestarts`: it fails about 3 runs in 4 on this desktop, with or without the 3a
  changes (checked against the baseline). Foreground/tip timing.
- `UiPresetTests.CustomShownAfterModeChange`: it failed once in a full run while opening the "More" menu, and passed
  twice on its own.
- Keyboard UI tests can fail on a different key each run when another window holds the foreground.

## Test totals (end of 3a, Lane S)
- Shell 612 passed and 3 skipped; Native 81/81; App 69/69.
- Native CTest (Lane N, after the list/RDS review): 866/866 with 4 expected skips.

## Owner [HW] batch
These are folded into [owner-trial-2026-11-20.md](owner-trial-2026-11-20.md), items 4–16 and 22–23:
- RDS names when hopping quickly between stations.
- Find FM stations on the real band: names, the 1 s settle, Stop and keep these, and closing mid-sweep.
- The starter lists against real traffic (marine channel 16, UHF CB channel 5).
- Recording sound and IQ, Play in ZeeSDR, Open folder, and pulling a USB stick mid-recording.
- Tuning the scanner's automatic level and margin on the real FM band.
