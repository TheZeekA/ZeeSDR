<p align="center"><img src="assets/brand/zeesdr-wordmark-dark.svg" width="560" alt="ZeeSDR"></p>

# ZeeSDR

A modern, native Windows software-defined-radio receiver built on the
[SDR++](https://github.com/AlexandreRouma/SDRPlusPlus) engine: every SDR++
feature, a GPU-rendered waterfall, and an interface that explains itself
to beginners.

**Status:** the headless engine (Phase 0), its C ABI (Phase 1a, see [the handoff](docs/superpowers/phase1a-handoff.md)) and the D3D11 waterfall renderer (Phase 1b, see [the handoff](docs/superpowers/phase1b-handoff.md)) are done; the shell comes next (see [the roadmap](docs/superpowers/plans/ROADMAP.md)). See [the design](docs/superpowers/specs/2026-11-15-zeesdr-design.md).

## License
GPLv3. Built on SDR++ by Alexandre Rouma and contributors.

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
