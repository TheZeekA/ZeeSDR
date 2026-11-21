<p align="center"><img src="assets/brand/zeesdr-wordmark-dark.svg" width="560" alt="ZeeSDR"></p>

# ZeeSDR

A modern, native Windows software-defined-radio receiver built on the
[SDR++](https://github.com/AlexandreRouma/SDRPlusPlus) engine: every SDR++
feature, a GPU-rendered waterfall, and an interface that explains itself
to beginners.

**Status (2026-11-20):** the headless engine (Phase 0), its C ABI (Phase 1a, see [the handoff](docs/superpowers/phase1a-handoff.md)), the D3D11 waterfall renderer (Phase 1b, see [the handoff](docs/superpowers/phase1b-handoff.md)), the WinUI 3 shell with its settings UI (Phase 1c, see [the handoff](docs/superpowers/phase1c-handoff.md)), the beginner experience (Phase 1d, see [the handoff](docs/superpowers/phase1d-handoff.md)) packaging (Phase 1e, see [the handoff](docs/superpowers/phase1e-handoff.md)), the listening tools (Phase 3a, see [the handoff](docs/superpowers/phase3a-handoff.md)), connectivity (Phase 3b lite, see [the handoff](docs/superpowers/phase3b-handoff.md)) and the first decoders (Phase 4a, see [the handoff](docs/superpowers/phase4a-handoff.md)) are done. See [the roadmap](docs/superpowers/plans/ROADMAP.md) for what comes next. See [the design](docs/superpowers/specs/2026-11-15-zeesdr-design.md).

## Beginner features

- **"What are you listening to?"**: a toolbar picker with task presets (FM broadcast, airband, airport beacons (VOR),
  shortwave, HF ham SSB, ham 2 m / 70 cm, marine VHF, pagers, PMR446/FRS, weather satellites (listen only)). A preset changes only its own settings.
  Shipped presets live in `presets\` next to `ZeeSDR.exe`; add your own as JSON files in `%APPDATA%\ZeeSDR\presets`.
- **Help everywhere**: every setting has a hover tooltip and an ⓘ button, and F1 opens the same help for the control in focus.
- **Six TeachingTips and live coaching**: one-time tips introduce the core ideas, and the status bar suggests a fix when the
  signal clips, the squelch mutes everything or nothing is heard. Advanced, General, Help brings the tips back.
- **First-run wizard**: checks for an RTL-SDR, offers to install the WinUSB driver (with an explained Windows permission
  prompt; Zadig steps if you decline) and starts a preset.
- **rtl_tcp**: pick the RTL-TCP source to listen through an `rtl_tcp` server on this or another PC. Every network wait is
  bounded and each failure has a plain message.

## Listening tools

- **Station names**: the RDS name beside the frequency, or the name from your own lists when a station sends none.
- **Bookmark lists**: several coloured lists you can edit, search, show or hide; import and export as CSV, SDR++
  frequency-manager JSON or ZeeSDR lists; starter channel lists (marine VHF, UHF CB, aviation emergency and more); a New
  Zealand band plan with plain-language band hints.
- **Find FM stations**: one sweep of the FM band builds a named list of the stations you can receive.
- **Recorder**: Record (Ctrl+R) the sound or the raw radio signal (IQ) into `ZeeSDR Recordings`; the status bar shows time
  and size; the Recordings list plays a file in Windows or, for IQ, back in ZeeSDR.
- **Scanner**: a band range or a list of channels, with an automatic level.
- **WSJT-X, Gpredict and fldigi**: the Rigctl Server (Advanced, Connections) lets them tune ZeeSDR on this computer; other
  computers can connect only after a plain warning.
- **Decoders**: pager messages (POCSAG, auto speed; shown on screen only, never saved, copied or shared, after a notice
  about the law) and the direction to an airport's VOR beacon as a compass, in an output pane under the waterfall.

## Installing

Download the installer (`ZeeSDR-<version>-win-x64-setup.exe`) or the portable zip from the releases page. The builds
are unsigned: on the SmartScreen warning choose **More info**, then **Run anyway**. See [docs/INSTALL.md](docs/INSTALL.md)
for the RTL-SDR driver, where settings live and how to uninstall.

## License
Project page: https://github.com/TheZeekA/ZeeSDR

GPLv3. Built on SDR++ by Alexandre Rouma and contributors. An additional permission under GPLv3 section 7 (linking with the Microsoft WinUI, Windows App SDK and .NET runtime components) is in [docs/ADDITIONAL-PERMISSIONS.md](docs/ADDITIONAL-PERMISSIONS.md). Every release bundles the complete corresponding source in a `source` folder (see `README-SOURCE.txt` there).

## Building

Prerequisites: Windows 10 1809 or later (x64), Windows 11 for development, git, and administrator rights for the first
`scripts/bootstrap.ps1` run (it installs Visual Studio 2022 Build Tools with the C++ workload and the Windows SDK, CMake,
Ninja and the .NET 10 SDK with winget, and clones vcpkg). Nothing else is needed; the engine's tests use no hardware.

```powershell
scripts/bootstrap.ps1                        # once; add -VcpkgRoot <dir> to put vcpkg somewhere other than C:\dev\vcpkg
. scripts/devshell.ps1                       # in every new shell (MSVC x64 environment, cmake, ninja, vcpkg)
cmake --preset windows-x64-debug -S engine   # configure (the first run builds the dependencies with vcpkg)
cmake --build build/windows-x64-debug
ctest --test-dir build/windows-x64-debug --output-on-failure
```

Use `windows-x64-release` (and `build/windows-x64-release`) for a Release build. Every test has a CTest timeout, so a hang
fails the run instead of blocking it.

The repo-root superbuild (`cmake --preset all-x64-debug`, then `build/all-x64-debug`) builds the engine and the renderer together; `scripts/check-no-imgui.ps1 -BuildDir build/all-x64-*` works for it, though its stale-database hint names the engine preset.

The command-line receiver lands at `build/windows-x64-debug/bin/zeesdr-cli.exe`, next to `zeesdr_core.dll` and the
`modules/` directory.

### Shell (the ZeeSDR app)

`app/ZeeSDR.sln` is the WinUI 3 app, `ZeeSDR.exe`. It is unpackaged, with the Windows App SDK copied next to the exe, so
it runs from its build folder without admin rights. It needs the .NET 10 runtime (the SDK from `scripts/bootstrap.ps1`
includes it).

```powershell
. scripts/devshell.ps1
scripts/build-app.ps1 -Configuration Release   # builds build/all-x64-release first, then the app (-NoNative skips the native build)
scripts/test-app.ps1 -Configuration Release    # Shell, Native and App tests; add -Filter <expr> to pick some
app\src\ZeeSDR.App\bin\x64\Release\net10.0-windows10.0.26100.0\win-x64\ZeeSDR.exe
```

Use `-Configuration Debug` for a Debug build (the exe is then under `bin\x64\Debug\…`). The app tests start `ZeeSDR.exe`
with a throwaway settings folder, WARP and no sound; they never need hardware.

`ZeeSDR.exe` options:
- `--config-root <dir>`: use `<dir>` instead of `%APPDATA%\ZeeSDR` (for a portable copy or tests).
- `--adapter default|warp|<n>`: the graphics adapter for the waterfall.
- `--source <name>`: the source to select at startup, for example `RTL-SDR`.
- `--iq-file <path>`: a recording for the File source. Its name must contain the centre frequency, for example
  `rec_100000000Hz.wav`.
- `--self-test <seconds>` (0 to 600) with `--self-test-out <file>`: runs the built-in check of the window and engine,
  writes `PASS`/`FAIL` lines and exits (0 pass, 1 fail, 2 deadline, 3 engine stuck).
- `--self-test-import <SDR++ folder>`: adds an SDR++ import to the self-test.
- `--screenshot <file.png>` (debug, with `--self-test`): saves a window screenshot at the end of the self-test; a
  `{tier}` in the name captures Simple and Advanced.
- Test only: `--mute`, `--simulate-engine-failure`, `--test-startup-delay <ms>`, `--test-shutdown-delay <ms>`.

Where it keeps things:
- `%APPDATA%\ZeeSDR\shell.json`: window, side panel, pins and display settings.
- `%APPDATA%\ZeeSDR\bookmarks.json`: bookmarks.
- `%APPDATA%\ZeeSDR\palettes\` and `bandplans\`: imported colour schemes and band plans.
- `%APPDATA%\ZeeSDR\engine\`: the radio engine's settings.
- `%LOCALAPPDATA%\ZeeSDR\logs\zeesdr-YYYYMMDD.log`: the logs (7 days are kept). With `--config-root <dir>`, all of these
  go under `<dir>` and the logs under `<dir>\logs`.

See [the Phase 1c handoff](docs/superpowers/phase1c-handoff.md) for the design decisions, the screenshots and the
owner hardware checklist.

### Packaging a release

```powershell
scripts/package.ps1 -Version 0.1.0   # Release build, self-contained publish, self-test, zip and installer
```

It writes `out/ZeeSDR-<ver>-win-x64/` (the app folder: .NET, Windows App SDK and VC++ runtimes included),
`out/ZeeSDR-<ver>-win-x64-portable.zip` and, when Inno Setup 6 is installed
(`winget install --id JRSoftware.InnoSetup -e --scope user`), `out/ZeeSDR-<ver>-win-x64-setup.exe` from
`installer/zeesdr.iss`. The published `ZeeSDR.exe` must pass `--self-test` (run from another folder with a fresh
config root) before anything is zipped. `-NoBuild` reuses the existing build; `-NoSelfTest` and `-NoInstaller` skip
those steps. Pushing a `v*` tag runs the same script in CI (`.github/workflows/release.yml`) and attaches both files
to a draft GitHub release. `scripts/make-icon.ps1` regenerates `assets/brand/zeesdr.ico` from the SVGs (it uses
headless Edge); the ICO is committed.

### Waterfall renderer and demo

`render/` builds `zeesdr_render.dll`, a Direct3D 11 spectrum and waterfall renderer with a C ABI (`zeesdr_render.h`,
prefix `zsr_`). The superbuild presets (`all-x64-debug`, `all-x64-release`) build the engine, the renderer, its tests and
the demo. `render/` also configures on its own against an installed engine package
(`cmake --install build/all-x64-release --prefix build/stage-engine --component engine`, then
`cmake --preset render-x64-release -S render -DCMAKE_PREFIX_PATH=<abs>/build/stage-engine`); that build skips the demo.

```powershell
. scripts/devshell.ps1
cmake --preset all-x64-release
cmake --build build/all-x64-release
build\all-x64-release\bin\zeesdr-waterfall-demo.exe --synth --stats
build\all-x64-release\bin\zeesdr-waterfall-demo.exe --source RTL-SDR --freq 98500000 --stats
```

Demo options: `--source NAME`, `--file PATH`, `--synth` (generated IQ around 100 MHz), `--freq HZ`, `--config DIR`,
`--modules DIR`, `--adapter warp|default|N`, `--bandplan PATH`, `--bookmarks PATH`, `--palette-json PATH`,
`--max-fps N`, `--stats`, `--offscreen`, `--self-test SECONDS`, `--help`. Keys: `P` palette, `A` auto levels,
`R` peak/average reduction, `B` bloom, `F` persistence, `H` spectrum on/off, `S` snapshot PNG, `Space` start/stop.
Wheel zooms around the cursor, a drag pans and glides, a double-click tunes, dragging a VFO edge changes its
bandwidth.

Tests: `ctest --test-dir build/all-x64-debug --output-on-failure -j 4` runs the engine and renderer tests. GPU tests
use `ZSR_TEST_ADAPTER=warp` (software) in CI; locally they use the default adapter unless you set it (an adapter index
also works). Select with `-L gpu`, `-L golden`, `-L bench`.

Golden images: `render/tests/golden/*.png` are rendered with text off and compared with a small tolerance. Regenerate
deliberately with `scripts/update-render-goldens.ps1 [-Preset all-x64-debug] [-Filter <ctest -R regex>]` (it runs the
golden tests with `ZSR_UPDATE_GOLDENS=1`), then open every changed PNG and check it by eye before committing.

Benchmark: `ctest --test-dir build/all-x64-release -L bench --output-on-failure` logs a `ZSR_BENCH` line. Environment:
`ZSR_TEST_ADAPTER` (`warp` or an adapter index), `ZSR_BENCH_ENFORCE=1` (fail above 2.0 ms p95 at 3840x2160; hardware
adapter only), `ZSR_BENCH_FRAMES` (frame count), `ZSR_BENCH_FEATURES`, `ZSR_BENCH_ALLOC`.

`scripts/check-no-imgui.ps1 -BuildDir build/all-x64-release` works for the superbuild; its stale-database hint names the
engine preset, which does not apply there. See [the Phase 1b handoff](docs/superpowers/phase1b-handoff.md) for the
design decisions and the owner hardware checklist.

### Using the engine from another project

`zeesdr_core.dll` exports a C ABI (`zeesdr_engine.h`, prefix `zse_`). Install the engine component, then find and link it:

```powershell
cmake --install build/windows-x64-debug --prefix <dir> --component engine
```

```cmake
find_package(ZeeSDREngine 0.1 CONFIG REQUIRED)   # with CMAKE_PREFIX_PATH=<dir>
target_link_libraries(myapp PRIVATE zeesdr::abi)
```
