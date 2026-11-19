<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# Phase 1e handoff (packaging and v0.1)

Completed 2026-11-20 on branch `phase1e` (d40d2260..7afb8e7b), merged into `phase1d` (d5af10b6). It ran in parallel with
Phase 1d, on a deadline ruling recorded in the 1d ledger. Version packaged: 0.1.0.

## What shipped
- **`scripts/package.ps1 -Version 0.1.0`.** It does a Release build and a self-contained `dotnet publish` (the .NET runtime,
  the Windows App SDK and the VC++ runtimes ship app-local). It then completes the folder (native DLLs, `modules\`,
  `bandplans\`, `presets\`, `zeesdr-driver-helper.exe`, `LICENSE.txt`), checks that every native import is shipped or a
  Windows system DLL, and checks a required-file list. It runs the published `ZeeSDR.exe --self-test` from another folder
  with a fresh config root (nothing may be written into the app folder), then makes the zip and the installer. Switches:
  `-NoBuild`, `-NoNative`, `-NoSelfTest`, `-NoInstaller`, `-Adapter`, `-SelfTestSeconds`, `-Jobs`.
- **Output paths:**
  - `out\ZeeSDR-0.1.0-win-x64\`, the app folder
  - `out\ZeeSDR-0.1.0-win-x64-portable.zip`, which unpacks to one `ZeeSDR-0.1.0-win-x64` folder
  - `out\ZeeSDR-0.1.0-win-x64-setup.exe`, only when Inno Setup 6 is installed
- **Installer (`installer/zeesdr.iss`, Inno Setup 6).** Per machine (`PrivilegesRequired=admin`, `{autopf}\ZeeSDR`), because
  the elevated driver helper must sit in a folder only administrators can write (R10). It adds a Start menu shortcut, an
  optional desktop shortcut and an uninstaller. A fixed `AppId` makes a newer installer upgrade in place; Restart Manager
  closes a running ZeeSDR; `modules\` is cleared before copying (the engine loads every DLL there); the launch option
  runs as the original user. Minimum Windows 10 1809. Uninstall removes only the program folder; settings and logs stay.
- **Portable zip.** The same folder with no install. Settings stay in `%APPDATA%\ZeeSDR` unless `--config-root` is given.
- **Release CI (`.github/workflows/release.yml`).** A `v*` tag (or a manual run with a version) builds on `windows-2025`,
  runs `package.ps1 -NoNative` (the workflow builds the native side itself; WARP for the self-test), uploads both files as
  a workflow artifact and, for a tag, creates a **draft** GitHub release (marked pre-release if the version has a label).
  Publishing the draft is manual.
- **XAML publish fix.** An unpackaged `dotnet publish` with `EnableMsixTooling=false` left out the compiled XAML (`*.xbf`)
  and `ZeeSDR.pri`, so the published exe died at startup with 0xC000027B. `ZeeSDR.App.csproj` now publishes them from the
  build output, and `package.ps1` fails when `ZeeSDR.pri`, `App.xbf` or `MainWindow.xbf` is missing.
- **Icon.** `assets/brand/zeesdr.ico` (multi-size) for the exe, the window and the installer; `scripts/make-icon.ps1`
  regenerates it from the SVGs with headless Edge, and the ICO is committed.
- **`docs/INSTALL.md`.** SmartScreen, the driver step, the portable zip, file locations and uninstall.

## Known gaps
- **GPL source offer.** The installer ships `LICENSE.txt` (GPLv3) but no source-offer text, written offer or link to the
  source. This is needed before any public release.
- **No MSIX and no Start tiles.** Only the brand ICO exists; tile exports were not made. MSIX and signing are Phase 5.
- **Unsigned.** Windows shows the SmartScreen warning ("Windows protected your PC"); the user chooses More info, then Run
  anyway. `docs/INSTALL.md` explains it. The unsigned elevated helper is why the installer is per machine.
- English-only installer; no auto-update.

## Owner checks
- Run `ZeeSDR-0.1.0-win-x64-setup.exe` on a clean PC or VM: SmartScreen, UAC, shortcut, first launch, then items 1 and 2 of
  the 1d [HW] batch ([phase1d-handoff.md](phase1d-handoff.md)) from the installed copy. Install over an older copy, then
  uninstall and confirm settings stay.
- Unzip the portable zip (Unblock it first), run it, and confirm the driver helper works from a user-writable folder.
