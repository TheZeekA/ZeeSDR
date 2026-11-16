<p align="center"><img src="assets/brand/zeesdr-wordmark-dark.svg" width="560" alt="ZeeSDR"></p>

# ZeeSDR

A modern, native Windows software-defined-radio receiver built on the
[SDR++](https://github.com/AlexandreRouma/SDRPlusPlus) engine: every SDR++
feature, a GPU-rendered waterfall, and an interface that explains itself
to beginners.

**Status:** the headless engine and its C ABI (Phases 0 and 1a) are done; the renderer and shell come next (see [the roadmap](docs/superpowers/plans/ROADMAP.md)). See [the design](docs/superpowers/specs/2026-11-15-zeesdr-design.md).

## License
GPLv3. Built on SDR++ by Alexandre Rouma and contributors.

## Building

Run `scripts/bootstrap.ps1` once, then `. scripts/devshell.ps1` in each shell.
Prerequisites: Windows 10 1809 or later (x64), Windows 11 for development, and administrator rights for the first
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

The command-line receiver lands at `build/windows-x64-debug/bin/zeesdr-cli.exe`, next to `zeesdr_core.dll` and the
`modules/` directory.

### Using the engine from another project

`zeesdr_core.dll` exports a C ABI (`zeesdr_engine.h`, prefix `zse_`). Install the engine component, then find and link it:

```powershell
cmake --install build/windows-x64-debug --prefix <dir> --component engine
```

```cmake
find_package(ZeeSDREngine 0.1 CONFIG REQUIRED)   # with CMAKE_PREFIX_PATH=<dir>
target_link_libraries(myapp PRIVATE zeesdr::abi)
```
