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

    git remote add sdrpp https://github.com/AlexandreRouma/SDRPlusPlus.git   # once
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

Baseline-only: the ZeeSDR engine build will use source-built vcpkg overlay ports (a later task),
not PothosSDR.

Upstream's Windows CMake hardcodes `C:/Program Files/PothosSDR` (volk, librtlsdr) and
`C:/Program Files (x86)/RtAudio`. `engine/cmake/upstream-baseline-deps.cmake` (via
`CMAKE_PROJECT_INCLUDE`) predefines the `volk`, `rtlsdr`, `rtaudio` targets instead.
vcpkg has no SIMD `volk` port (its `volk` is the Vulkan loader), so volk + librtlsdr come from
PothosSDR 2021.07.25. `scripts/fetch-pothos.ps1` downloads
`https://downloads.myriadrf.org/builds/PothosSDR/PothosSDR-2021.07.25-vc16-x64.exe`, verifies SHA-256
`705D962F578A9595A31D00E71AC68EB5CA951F3D3CB6091BF99BD13368960DA9`, extracts with 7-Zip to
`build/third_party_dl/pothos` (not committed) and asserts `lib/volk.lib`, `bin/volk.dll`,
`lib/rtlsdr.lib`, `bin/rtlsdr.dll`, `include/` exist. Re-running re-verifies and is otherwise a no-op.
Other deps (fftw3, zstd, glfw3, rtaudio) come from `engine/vcpkg.json`.

    . scripts/devshell.ps1
    scripts/fetch-pothos.ps1
    cmake -S engine/sdrpp -B build/upstream-baseline -G "Visual Studio 17 2022" -A x64 `
      -DCMAKE_TOOLCHAIN_FILE=C:/dev/vcpkg/scripts/buildsystems/vcpkg.cmake -DVCPKG_TARGET_TRIPLET=x64-windows `
      -DVCPKG_MANIFEST_DIR=G:/ZeeSDR-wt/phase0/engine `
      -DCMAKE_PROJECT_INCLUDE=G:/ZeeSDR-wt/phase0/engine/cmake/upstream-baseline-deps.cmake `
      -DZEESDR_POTHOS_ROOT=G:/ZeeSDR-wt/phase0/build/third_party_dl/pothos `
      -DOPT_BUILD_AIRSPY_SOURCE=OFF -DOPT_BUILD_AIRSPYHF_SOURCE=OFF -DOPT_BUILD_HACKRF_SOURCE=OFF `
      -DOPT_BUILD_PLUTOSDR_SOURCE=OFF -DOPT_BUILD_DISCORD_PRESENCE=OFF -DOPT_BUILD_M17_DECODER=OFF `
      -DOPT_BUILD_HERMES_SOURCE=OFF -DOPT_BUILD_NETWORK_SOURCE=OFF -DOPT_BUILD_RFSPACE_SOURCE=OFF `
      -DOPT_BUILD_RTL_TCP_SOURCE=OFF -DOPT_BUILD_SDRPP_SERVER_SOURCE=OFF -DOPT_BUILD_SPECTRAN_HTTP_SOURCE=OFF `
      -DOPT_BUILD_SPYSERVER_SOURCE=OFF -DOPT_BUILD_AUDIO_SOURCE=OFF -DOPT_BUILD_NETWORK_SINK=OFF `
      -DOPT_BUILD_ATV_DECODER=OFF -DOPT_BUILD_METEOR_DEMODULATOR=OFF -DOPT_BUILD_PAGER_DECODER=OFF `
      -DOPT_BUILD_FREQUENCY_MANAGER=OFF -DOPT_BUILD_IQ_EXPORTER=OFF -DOPT_BUILD_RECORDER=OFF `
      -DOPT_BUILD_RIGCTL_CLIENT=OFF -DOPT_BUILD_RIGCTL_SERVER=OFF -DOPT_BUILD_SCANNER=OFF
    cmake --build build/upstream-baseline --config Release --target sdrpp sdrpp_core rtl_sdr_source radio audio_sink file_source

Notes: the Ninja generator fails on upstream (duplicate rule for `correct.lib`), so use the VS generator.
The `do_always_volk` ALL target xcopies from `C:/Program Files/PothosSDR/bin` and fails; build the explicit
targets above. To run sdrpp.exe, copy `volk.dll` and `rtlsdr.dll` (and `libusb-1.0.dll`) from
`build/third_party_dl/pothos/bin` next to it.
