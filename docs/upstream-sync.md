# Upstream sync (SDR++)

Upstream: https://github.com/AlexandreRouma/SDRPlusPlus (git remote `sdrpp`)
Pinned commit: `ea6f755ac9f746cb05e34238ec5d69e5c5d17da8`

## Layout

The whole upstream tree is vendored untouched with `git subtree` at prefix `engine/sdrpp/`
(`engine/sdrpp/core`, `engine/sdrpp/source_modules`, `engine/sdrpp/decoder_modules`, ...).
Upstream's root `CMakeLists.txt` is not used by the engine; `engine/CMakeLists.txt` adds what it needs.
ZeeSDR files live outside `engine/sdrpp/`.

## Pulling a new upstream commit

Needs a clean working tree.

    git fetch sdrpp
    git subtree pull --prefix=engine/sdrpp sdrpp <commit> --squash

Then update the pinned commit above and resolve conflicts against the table below.

## Rules

- Never edit `engine/sdrpp/core/src/dsp/`.
- Prefer not editing anything under `engine/sdrpp/`; record every unavoidable edit below.

## Upstream files modified by ZeeSDR

| File | Change | Why |
|------|--------|-----|
| (none yet) | | |

## Baseline build of unmodified upstream (verification only)

Upstream's Windows CMake hardcodes `C:/Program Files/PothosSDR` (volk, librtlsdr) and
`C:/Program Files (x86)/RtAudio`. `engine/cmake/upstream-baseline-deps.cmake` (passed via
`CMAKE_PROJECT_INCLUDE`) predefines the `volk`, `rtlsdr`, `rtaudio` targets instead.
vcpkg has no SIMD `volk` port (its `volk` is the Vulkan loader), so volk + librtlsdr come from
PothosSDR 2021.07.25 (`PothosSDR-2021.07.25-vc16-x64.exe` from downloads.myriadrf.org/builds/PothosSDR/),
extracted with 7-Zip to `build/third_party_dl/pothos` (not committed). Other deps (fftw3, zstd, glfw3,
rtaudio) come from `engine/vcpkg.json`.

    . scripts/devshell.ps1
    cmake -S engine/sdrpp -B build/upstream-baseline -G "Visual Studio 17 2022" -A x64 `
      -DCMAKE_TOOLCHAIN_FILE=C:/dev/vcpkg/scripts/buildsystems/vcpkg.cmake -DVCPKG_TARGET_TRIPLET=x64-windows `
      -DVCPKG_MANIFEST_DIR=<abs>/engine -DCMAKE_PROJECT_INCLUDE=<abs>/engine/cmake/upstream-baseline-deps.cmake `
      -DZEESDR_POTHOS_ROOT=<abs>/build/third_party_dl/pothos -DOPT_BUILD_<module>=OFF ...
    cmake --build build/upstream-baseline --config Release --target sdrpp sdrpp_core rtl_sdr_source radio audio_sink file_source

Notes: the Ninja generator fails on upstream (duplicate rule for `correct.lib`), so use the VS generator.
The `do_always_volk` ALL target xcopies from `C:/Program Files/PothosSDR/bin` and fails; build explicit
targets as above. All other optional modules were turned OFF.
