<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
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

- Never edit `engine/sdrpp/core/src/dsp/`. The only exceptions are the ZeeSDR lost-wakeup patches in
  `dsp/buffer/ring_buffer.h` and `dsp/buffer/frame_buffer.h` (Phase 1a, lines marked `// ZeeSDR:`; see the Phase 1a
  table). Check them on every upstream merge (`git diff --stat engine/sdrpp/core/src/dsp` against the previous upstream-synced commit lists only these two files) until upstream fixes them; any further dsp edit needs the same explicit ruling.
- Prefer not editing anything under `engine/sdrpp/`; record every unavoidable edit below.

## Upstream files modified by ZeeSDR

| File | Change | Why |
|------|--------|-----|
| `core/src/signal_path/vfo_manager.h` | Drop `gui/widgets/waterfall.h` include, `wtfVFO` member and `updateFromWaterfall()`; `setColor` takes `uint32_t` instead of `ImU32`; add private VFO geometry fields/helpers, `~VFOManager()`, `applyRegistryState()`, `registrySub`. Public VFO API otherwise unchanged. | Headless core (Task 6): VFO geometry no longer lives in `ImGui::WaterfallVFO`. |
| `core/src/signal_path/vfo_manager.cpp` | `VFO` keeps the geometry `ImGui::WaterfallVFO` held (same offset/bandwidth arithmetic, SDR++ reference numbering) and mirrors it to `zeesdr::vfos()`; UI edits from `zeesdr::vfos()` are applied back via an `onChanged` subscription (replaces `updateFromWaterfall`). `gui/gui.h` include removed. | Headless core (Task 6). |
| `core/src/signal_path/sink.h` | Remove `showVolumeSlider()` and `showMenu()` declarations. Add public `setStreamVolume(name, volume)` and private `publishProviders()` (Task 10). | ImGui UI removed (Task 6); the radio's `volume` setting and the `stream.<name>.sink` setting (Task 10). |
| `core/src/signal_path/sink.cpp` | Remove ImGui includes, `showVolumeSlider()`, `showMenu()`. `registerStream`/`unregisterStream`/`loadStreamConfig` call `zeesdr::core_settings` so volume/mute/sink are registry settings of owner `core` (`stream.<name>.volume`, `stream.<name>.muted`, `stream.<name>.sink`). The sink handler calls `setStreamSink` and saves the stream config (upstream's sink combo). `registerSinkProvider`/`unregisterSinkProvider` call `publishProviders()` (sink options follow the providers; streams moved to "None" are reflected). New `setStreamVolume` (apply, save, reflect). | Headless core (Task 6); sink selector as a setting (Task 10). |
| `core/src/signal_path/source.cpp` | Remove `#include <server.h>` (pulls in SmGui) and the `core::args["server"]` branch in `selectSource`; always feeds `sigpath::iqFrontEnd`. | Server mode not built this phase (returns in Phase 3). |
| `core/src/signal_path/iq_frontend.cpp` | Remove `gui/gui.h` include and the `gui::waterfall.setRawFFTSize()` call in `updateFFTPath()`. | Headless core; FFT consumers are wired in Task 7. |
| `core/src/config.cpp` | `ConfigManager` treats its `std::string` path as UTF-8: `setPath`/`load`/`save` convert through `std::filesystem::path(std::u8string)` (helpers `zsdrPath`/`zsdrUtf8`) instead of the narrow `std::filesystem`/`fstream` overloads. `config.h` unchanged. (The lock hazard noted here earlier is fixed: see the fix-wave table below.) | Task 8: non-ASCII config directory (e.g. a non-ASCII Windows user name). The narrow overloads use the ANSI code page, so neither the core config nor any module config under `core::args["root"]` could be written. |
| `core/src/module.cpp` | `loadModule` converts its UTF-8 `path` to `std::filesystem::path` and loads with `LoadLibraryExW(absolute path, NULL, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR \| LOAD_LIBRARY_SEARCH_DEFAULT_DIRS)` instead of `LoadLibraryA`; the absolute path is `make_preferred()` (backslashes, Task 9). | Task 8: non-ASCII modules directory, and a module's dependency DLLs (librtlsdr, libusb) are found next to the module rather than only on PATH / beside the host exe. |
| `source_modules/file_source/src/main.cpp` | ImGui menu replaced by settings owner `source.File` (`path` File/simple, `float32` Bool/advanced) with handler `onSettingChanged`; file opening moved from `menuHandler` to `openFile()` (UTF-8 path, checks existence, RIFF header, 2 channels, 16/32-bit, 1 kHz..100 MS/s rate; non-finite file-name frequency -> 0 Hz; error kept in `openError`); `start` calls `zeesdr::reportSourceStartFailed` instead of returning silently; `tuner::tune` -> `sigpath::sourceManager.tune`; `gui::waterfall.centerFrequencyLocked` -> `zeesdr::vfos().setCenterLocked(...)` (Phase 1a Task 5; was a direct write of `centerFrequencyLocked`); a mutex guards reader/running/selected (handler and source callbacks may run on different threads); path changes are rejected while playing; `float32` is persisted in `file_source_config.json` too; `_INIT_` repairs missing/wrong-typed config keys; `start` warns when bit depth and `float32` disagree. `worker`/`floatWorker`/`getFrequency` unchanged. | Task 9: headless engine, first module port (pattern in `docs/module-porting.md`). |
| `source_modules/file_source/src/wavreader.h` | Constructor takes `const std::filesystem::path&` instead of `std::string`; `hdr` is zero-initialised (`hdr{}`) and the reader is valid only if the full 44-byte header was read (`file && gcount() == sizeof(hdr)`). | Task 9: the narrow `std::ifstream(path.c_str())` opened non-ASCII paths in the ANSI code page; a truncated file left `hdr` partly uninitialised (untrusted input). |
| `source_modules/rtl_sdr_source/src/main.cpp` | ImGui/SmGui menu replaced by settings owner `source.RTL-SDR` (`device`, `refresh`, `gainMode`, `gain` simple; `sampleRate`, `directSampling`, `ppm`, `biasT`, `offsetTuning`, `rtlAgc`, `tunerAgc` advanced) with handler `onSettingChanged`; `device` options are serials (`index:N` only when a dongle has none, `serial#N` for duplicate serials), USB strings sanitised to printable ASCII, zero-initialised buffers; per-device config now keyed by that key and validated on load, new devices default to automatic gain (upstream: manual 0 dB); `gain` is snapped to the device's tuner gain table (descriptor range from the table, default 0-49.6 dB, `replaceDescriptors` when the device changes) and an empty table can no longer be indexed; `gainMode` is a friendlier view of `tunerAgc` (kept in sync); device/sampleRate/refresh changes rejected while running; `start` re-scans the USB bus, reports failures through `zeesdr::reportSourceStartFailed` (no device, device missing, open failed, rate refused) and `rtlsdr_set_center_freq` gets a clamped 32-bit frequency (also in `tune`); a module mutex guards state shared by handler, source callbacks and destructor; `freq` and `openDev` initialised; `worker` emits `ZSE_EVT_DEVICE_LOST` when `rtlsdr_read_async` returns without a stop request; `asyncHandler` feeds `zeesdr::OverloadMeter` and emits `ZSE_EVT_OVERLOAD`; Android code paths and `serverMode` removed; `_INIT_` repairs wrong-typed config keys (upstream default `"device": 0`). Sample conversion, open/close and stream swap unchanged. | Task 12: headless engine; RTL-SDR is the project owner's only hardware. |
| `source_modules/rtl_sdr_source/src/overload_meter.h` | New file (ZeeSDR, not upstream): header-only clipping detector (>1% of samples at 0/255 in ~100 ms windows; at most one overloaded report a second, one cleared report). | Task 12: OVERLOAD event, unit-tested without hardware. |
| `source_modules/rtl_sdr_source/src/device_list.h` | New file (ZeeSDR, not upstream): device list entry (`identified` flag) and `chooseForStart`, which tells "no dongle", "saved dongle not connected" and "dongle in use by another program" apart. Gain in `main.cpp` is snapped by rewriting the value in the settings handler and persisted as `gainDb` (an upstream index `gain` is still read). | Task 12 fix round 1. |
| `source_modules/rtl_sdr_source/CMakeLists.txt` | MSVC branch links `rtlsdr::rtlsdr` (overlay port) instead of the hardcoded `C:/Program Files/PothosSDR/bin` directory and bare `rtlsdr`. | Task 12: engine builds librtlsdr from the vcpkg overlay port. |
| `decoder_modules/radio/src/radio_module.h` | ImGui includes and `menuHandler` removed; `gui::menu.registerEntry` -> settings owner = instance name (`makeDescriptors()`, handler `onSettingChanged()`, `publishValues()`); one stable schema = radio controls + union of all demodulators' `describe()`, gated by `visibleWhen` on `mode`; settings the current mode lacks are rejected. `squelchEnabled` + `squelchMode` replace the squelch combo (kind remembered in config `squelchType`). `ImGui::WaterfallVFO::REF_CENTER` -> `zeesdr::VfoRef::Center`; `wtfVFO->onUserChangedBandwidth` -> `zeesdr::vfos().onChanged` subscription (`onVfoChanged`, ignores the radio's own VFO changes). `volume` -> `sinkManager.setStreamVolume`, mirrored from core `stream.<name>.volume`. Constructor repairs wrong-typed/out-of-range config values (`repairInstanceConfig`). Demodulator switch moved to `createDemod()`. `radioMtx` guards handler/VFO/stream/interface entry points; module interface publishes values after a change. DSP chain and its setters unchanged. | Task 10: headless radio. |
| `decoder_modules/radio/src/main.cpp` | `_INIT_` resets a config that is not a JSON object. | Task 10: hand-edited config. |
| `decoder_modules/radio/src/demod.h` | `gui/widgets/waterfall.h` include removed (VFO references from `zeesdr/view/vfo_registry.h`); `showMenu()` replaced by `describe()`, `settingValues()`, `applySetting()` (default: no settings); shared descriptors `demod::settings::agcAttack/agcDecay/lowPass` and `save()`. | Task 10. |
| `decoder_modules/radio/src/demodulators/{am,cw,dsb,lsb,nfm,raw,usb}.h` | `showMenu()` -> `describe()`/`settingValues()`/`applySetting()` (same apply + config save as the ImGui controls; values clamped as the sliders did); `ImGui::WaterfallVFO::REF_*` -> `zeesdr::VfoRef::*`. CW tone setting key `cwTone` (config key stays `tone`). DSP unchanged. | Task 10. |
| `decoder_modules/radio/src/demodulators/wfm.h` | As above (`lowPass`, `stereo`, `rds`, `rdsIncremental`, `rdsAdvanced` = config `rdsInfo`, `rdsRegion`); `gui/widgets/symbol_diagram.h`, the `diag` widget, the waterfall `fftRedraw` overlay and its handler removed; `_diagHandler` is a no-op (the reshaper/handler blocks still run). RDS info table/overlay are displays with no headless equivalent yet. | Task 10. |
| `sink_modules/audio_sink/src/main.cpp` | ImGui menu/includes removed; settings owner `sink.<stream>.Audio` (`device` Enum/simple, `sampleRate` Enum/advanced, `refresh` Action) registered in the sink constructor and unregistered in its destructor; handler `onSettingChanged`; option list re-published with `replaceDescriptors` on refresh, device change and when the list changed at start. Device option values: `none`, `default`, or the RtAudio name made valid UTF-8 and unique. `RtAudio` is a `unique_ptr` created for WASAPI (empty if creation fails); config repaired (`device` string, `devices` object, `""` -> `default`) and keyed by device key; one `std::recursive_mutex` guards the sink; the stream re-enumerates devices on `start`; a failed device open emits `ZSE_EVT_DEVICE_LOST` and falls back to the null sink instead of leaving the stream unread; `selectById` restarts the device only when device/rate changed. `callback` unchanged. | Task 11: headless audio sink. |
| `sink_modules/audio_sink/CMakeLists.txt` | Hardcoded `C:/Program Files (x86)/RtAudio` and pkg-config branches replaced by `find_package(RtAudio CONFIG REQUIRED)` + `RtAudio::rtaudio` (vcpkg `rtaudio`). | Task 11: vcpkg build. |

Phase 0 final review fix wave (additional edits to files already listed above):

| File | Change | Why |
|------|--------|-----|
| `core/src/config.cpp` | `load()`/`save()` take the mutex with a scoped `std::unique_lock` (no early return or exception leaves it held). `save()` serialises first with `dump(4, ' ', false, error_handler_t::replace)` (invalid UTF-8 -> U+FFFD instead of throwing), writes `<path>.tmp`, then `MoveFileExW(MOVEFILE_REPLACE_EXISTING \| MOVEFILE_WRITE_THROUGH)` (atomic replace; `rename` elsewhere); failures are logged and the temp file removed, `save()` never throws. `autoSaveWorker` body wrapped in `try`/`catch (...)`. | Review S1: a non-UTF-8 instance name made `dump()` throw in the auto-save thread (process terminated) and `std::ofstream` truncated the config before writing. |
| `core/src/signal_path/sink.cpp` | `loadStreamConfig` type-checks `streams.<name>` (non-object -> `{}`; `sink` must be a string, else the first provider; `volume` a finite number clamped to [0, 1], else 1; `muted` a bool, else false). `Stream::setVolume` clamps to [0, 1] (non-finite -> 1), so every path (config, `stream.<name>.volume`, `setStreamVolume`, the radio's `volume`) publishes a sane value. | Review S2/S4: a wrong-typed stream config threw during start-up; a volume of 1e30 reached the DSP. |
| `source_modules/file_source/src/main.cpp` | `openFile` also requires WAV format 1 (PCM) for 16-bit and 3 (IEEE float) for 32-bit, with plain-language messages. `floatWorker` replaces non-finite samples with 0 before the swap; `worker`/`floatWorker` buffers are value-initialised. `registerOwner` result kept in `ownerRegistered`; `setFromModule`/`unregisterOwner` only when it succeeded. | Review S5/S8/S3. |
| `source_modules/file_source/src/wavreader.h` | `getSampleType()` (WAV format tag). `readSamples` zero-fills whatever a short file could not supply after the wrap-around read. | Review S5/S8: tiny files played uninitialised memory. |
| `source_modules/rtl_sdr_source/src/main.cpp` | Config doubles are clamped before `(int)`/`lround` (`directSampling`, upstream `gain` index, `gainDb`, the `gain` handler). `ownerRegistered` guards `publish`/`pushValues`/`unregisterOwner`. | Review S10/S3. |
| `sink_modules/audio_sink/src/main.cpp` | `ownerRegistered` guards `publishValues`/`publishSchema`/`unregisterOwner`. | Review S3: `registerOwner` now refuses duplicates. |
| `decoder_modules/radio/src/radio_module.h` | `ownerRegistered` + `publishValue()` (all `setFromModule` calls go through it); `unregisterOwner` only if registered. | Review S3. |

Not modified, but not built by ZeeSDR: `core/src/core.cpp` (`sdrpp_main`, GUI start-up; globals redefined in
`engine/zeesdr/core_globals.cpp`, config defaults/migration ported to `engine/zeesdr/engine.cpp`),
`core/src/server.cpp` (SmGui server mode), `core/src/gui/**`, `core/src/imgui/**`, `core/backends/**`,
`core/libcorrect/` and the upstream `core/CMakeLists.txt` (the `zeesdr_core` target, with `ALIAS sdrpp_core`, is
defined in `engine/zeesdr/CMakeLists.txt` instead, so `sdrpp_module.cmake` needs no change).

### Headless core notes (Task 6)

- `scripts/check-no-imgui.ps1` (reads `build/<preset>/compile_commands.json`) fails if anything compiled into
  `zeesdr_core` or the Phase 0 modules includes ImGui, `gui/*`, SmGui, GLFW or OpenGL headers, directly or through
  a project header.
- libcorrect: no core source uses it (only decoder modules such as M17/Meteor, not in Phase 0), so
  `USE_INTERNAL_LIBCORRECT` is not used and upstream's duplicate `correct.lib` Ninja rule never appears. A module
  that needs it later should get it from a vcpkg port, not `core/libcorrect`.
- `zeesdr_support` (settings registry, visibleWhen, lint) is an OBJECT library compiled into `zeesdr_core.dll`;
  `ZEESDR_API` (`engine/zeesdr/api.h`) exports ZeeSDR classes. Upstream globals keep using `SDRPP_EXPORT` and
  `WINDOWS_EXPORT_ALL_SYMBOLS` stays on for module linkage.
- Paths (Task 8): every `std::string` path in the engine is UTF-8 (`core::args["root"]`, config paths, module
  paths, `conf["modulesDirectory"]`). Ported modules that open files from a `std::string` (file source, recorder,
  ...) must convert with `std::filesystem::path(std::u8string(s.begin(), s.end()))`, never the narrow overloads.
- Source start failures (Task 8): upstream sources log and return from their start handler. Ported sources call
  `zeesdr::reportSourceStartFailed(name, message)` (`engine/zeesdr/engine.h`) there instead, so `zse_start`
  returns `ZSE_ERR_DEVICE`; runtime faults use `zeesdr::events().emit(ZSE_EVT_DEVICE_LOST / ZSE_EVT_OVERLOAD, ...)`.
- When modules are ported: `ImGui::WaterfallVFO::REF_*` constants and `gui::waterfall` view centre/bandwidth have
  no header any more. Map `REF_LOWER/REF_CENTER/REF_UPPER` 1:1 to `zeesdr::VfoRef::Lower/Center/Upper`
  (`engine/zeesdr/view/vfo_registry.h`, same numbers 0/1/2, also used by `VfoState::reference`) and use
  `zeesdr::vfos().viewCenterHz/viewBandwidthHz` for the view. `gui::waterfall.centerFrequencyLocked` becomes
  `zeesdr::vfos().centerFrequencyLocked` (Task 9); while it is set `Engine::tune`/`zse_tune` reject
  (`ZSE_ERR_REJECTED`) and `Engine::init` skips its start-up retune. `tuner::tune(TUNER_MODE_IQ_ONLY, "", f)`
  becomes `sigpath::sourceManager.tune(f)`.
- Module build (Task 9): `engine/CMakeLists.txt` adds each module's upstream directory unchanged and calls
  `zeesdr_module(<target>)`, which puts the DLL in `build/<preset>/bin/modules` and copies its third-party DLLs
  (not `zeesdr_core.dll`) next to it. How to port a module: `docs/module-porting.md`.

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
Other deps (fftw3, zstd, rtaudio) come from `engine/vcpkg.json`. `glfw3` is not in the engine manifest any more
(Phase 1a Task 12: the engine never uses GLFW); for a baseline-only GUI build add `"glfw3"` back to the
`dependencies` of `engine/vcpkg.json` locally (do not commit it) before configuring.

    # From the repository root; devshell.ps1 sets $env:VCPKG_ROOT
    . scripts/devshell.ps1
    scripts/fetch-pothos.ps1
    $repo = (Get-Location).Path
    cmake -S engine/sdrpp -B build/upstream-baseline -G "Visual Studio 17 2022" -A x64 `
      -DCMAKE_TOOLCHAIN_FILE="$env:VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" -DVCPKG_TARGET_TRIPLET=x64-windows `
      -DVCPKG_MANIFEST_DIR="$repo/engine" `
      -DCMAKE_PROJECT_INCLUDE="$repo/engine/cmake/upstream-baseline-deps.cmake" `
      -DZEESDR_POTHOS_ROOT="$repo/build/third_party_dl/pothos" `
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

## Engine dependencies

The ZeeSDR engine build (`engine/CMakeLists.txt`, presets) does not use PothosSDR. volk and librtlsdr
are built from source by vcpkg overlay ports in `engine/vcpkg-ports/` (registered in
`engine/vcpkg-configuration.json`, listed in `engine/vcpkg.json`). `zeesdr_core` always needs `Volk::volk`,
`FFTW3::fftw3f` and `zstd::libzstd_shared`; `-DZEESDR_REQUIRE_SDR_DEPS=OFF` (default ON) only skips rtlsdr.
The PothosSDR path above is baseline-only.

| Port | Source (pinned) | SHA512 of GitHub tarball | Imported target |
|------|-----------------|--------------------------|-----------------|
| `libvolk` 3.1.2 | gnuradio/volk `v3.1.2` | `65d34d3e...18ce8d6` (full value in portfile) | `Volk::volk` (`find_package(Volk CONFIG)`) |
| `rtlsdr-blog` 1.4.0 | rtlsdrblog/rtl-sdr-blog `V1.4.0` | `fa3898e3...036edf9` (full value in portfile) | `rtlsdr::rtlsdr` (`find_package(rtlsdr CONFIG)`) |

- `libvolk`: vcpkg's `volk` is the Vulkan loader, hence the name. cpu_features comes from vcpkg's
  `cpu-features` port (volk finds it with `find_package(CpuFeatures)`; no submodule needed). Kernels are
  generated by Mako: `x_vcpkg_get_python_packages` creates a venv with `mako==1.3.5` (no system Python
  needed). Built shared (`volk.dll`), tests/modtool/ORC/static off. No source patches.
- `rtlsdr-blog`: library only, shared (`rtlsdr.dll`), depends on vcpkg `libusb` and `pthreads` (PThreads4W).
  Upstream's CMake is not used (pkg-config driven, builds tools and static variants); the port's own
  `CMakeLists.txt` builds the five library sources from the pinned tree and exports `rtlsdr::rtlsdr`.
- DLLs (`volk.dll`, `rtlsdr.dll`, `libusb-1.0.dll`) are copied next to executables by vcpkg applocal.
- `rtlsdr-blog` port-version 1 (Phase 1a Task 12): libusb is linked as a SHARED IMPORTED `rtlsdr::libusb` (vcpkg's libusb
  has pkg-config only), so `rtlsdr-targets.cmake` records both private DLL dependencies (`PThreads4W::PThreads4W`,
  `rtlsdr::libusb`) and `rtlsdr-config.cmake` defines both (`find_dependency(PThreads4W)` + `rtlsdr::libusb` from
  the same vcpkg tree): `$<TARGET_RUNTIME_DLLS>` of a target linking `rtlsdr::rtlsdr` lists `pthreadVC3.dll` and
  `libusb-1.0.dll`.

Phase 1a:

| File | Change | Why |
|------|--------|-----|
| `core/src/dsp/buffer/ring_buffer.h` | `stopReader()`/`stopWriter()` set `_stopReader`/`_stopWriter` while holding `_readable_mtx`/`_writable_mtx`, then notify after releasing it (2 lines, `// ZeeSDR: lost-wakeup fix (flag set under mutex)`). One of the two edits under `core/src/dsp` (explicit exception to the rule above). | Task 12 follow-up: the flag was set and notified without the mutex, so a writer/reader that had just evaluated its wait predicate slept forever and `Reshaper::doStop` joined forever: `IQFrontEnd::setFFTSize`/`setFFTRate` (`zse_set fft.*`) could hang the engine while streaming. Regression test `RingBufferStop.*` (`engine/tests/test_ring_buffer.cpp`). |
| `core/src/dsp/buffer/frame_buffer.h` | `SampleFrameBuffer::doStop` sets `stopWorker` while holding `bufMtx`, then `notify_all` after releasing it (1 line, `// ZeeSDR: lost-wakeup fix (flag set under mutex)`). The second edit under `core/src/dsp` (explicit exception). | Task 12 review: the read worker evaluates its wait predicate under `bufMtx`; setting the flag without it could lose the wakeup and hang `stop()` (`IQFrontEnd::stop`, `setInput` -> `inBuf.tempStop()` in bypass mode). Smoke test `SampleFrameBufferStop.BypassStopWakesReadWorker` (`engine/tests/test_frame_buffer.cpp`). |
| `core/src/utils/flog.cpp` | `#include <atomic>`, `std::atomic` sink pointer and `flog::zeesdrSetSink()` (declared in `engine/zeesdr/log_sink.h`); `__log__` hands the formatted line to the sink before taking `outMtx` (so a no-console host still forwards). `flog.h` unchanged. | Task 2: warnings/errors become `ZSE_EVT_LOG` events. |
| `core/src/config.cpp` | (already carries Phase 0 atomic-save edits) `save()` writes the temp file with `CreateFileW`/`WriteFile`/`FlushFileBuffers` before `MoveFileExW`; a file-local failure flag makes `autoSaveWorker` retry a failed save; `setPath` catches `std::filesystem::absolute` exceptions (path stays empty, `save()` then logs and returns). `config.h` unchanged. | Task 3: durable config saves with retry; no throw on over-long paths. |
| `core/src/config.cpp` | Task 3 fix: failed saves retry with exponential back-off (1..60 s) per manager, only the first failure and the recovery are logged; file-local retry state (header unchanged) and a test seam `zsdrSaveAttemptTimesMs()` (not declared in any header). | Task 3 review: a persistent failure must not flood the log or re-dump JSON every second. |
| `source_modules/file_source/src/main.cpp` | Task 5: `menuSelected`/`menuDeselected` call `zeesdr::vfos().setCenterLocked(true/false)` instead of assigning `zeesdr::vfos().centerFrequencyLocked` (supersedes that part of the Phase 0 row). | The setter emits `ZSE_EVT_FREQUENCY_CHANGED {"locked"}` on a lock flip, so the UI learns the centre became fixed/free. |
| `source_modules/file_source/src/main.cpp` | Task 7: `path` descriptor gets `fileExtensions = { ".wav" }`. | The shell's file picker offers only WAV files, the only format `openFile` reads (deferred "file-type filter"). |
| `decoder_modules/radio/src/squelch_probe.h` | New ZeeSDR file (GPL-3.0-or-later): `SquelchProbe`, a pass-through `dsp::Processor<complex_t, complex_t>` that calls `onBlock(open)` per block (`open` = any sample non-zero; `PowerSquelch` zeroes closed blocks). Lives in the radio module, not in `core/src/dsp`. | Task 9: drives the radio's telemetry tick. |
| `decoder_modules/radio/src/radio_module.h` | Task 9: `squelchProbe` added to `ifChain` right after `powerSquelch` (always enabled). `telemetryTick()` (probe thread, at most every 100 ms) publishes `squelchOpen`, `ctcssDetected` (CTCSS modes only, else null) and the demodulator's `telemetry()` keys (`rdsPI`/`rdsPS`/`rdsRT`, missing -> null); it never takes `radioMtx`, try-locks the new `telemetryMtx` and skips when busy. `selectDemod` stops/deletes/swaps the demodulator and `onSettingChanged` calls `applySetting` under `telemetryMtx`; `setSquelchMode` mirrors the mode into atomic `tickSquelchMode`. `disable()` (after `ifChain.stop()`) and the destructor call `telemetry().clearOwner(name)`. Read-only descriptors (group "Signal"): `signalDbfs`, `snrDb` (values from the engine's VFO meter, never published by the radio), `squelchOpen`, `ctcssDetected`, `rdsPI`, `rdsPS`, `rdsRT`. | Task 9: live readouts for the shell. |
| `decoder_modules/radio/src/demod.h` | Task 9: `virtual nlohmann::json telemetry()` (default `{}`); `agcAttack`/`agcDecay` help.detail lists every mode's starting values (`agcDefaultsText()`). | Task 9: demodulator readouts; the merged AGC descriptor carries one default. |
| `decoder_modules/radio/src/demodulators/wfm.h` | Task 9: `telemetry()` override (`rdsPI` as 4 hex digits, `rdsPS`, `rdsRT` from the RDS decoder's valid/get getters with `rdsIncremental`, only while `rds` is on; bytes outside printable ASCII become spaces, RT cut at CR and trimmed); `rdsAdvanced` help rewritten for beginners. | Task 9: RDS readouts replace the ImGui overlay; JSON needs UTF-8. |
| `decoder_modules/radio/src/radio_module.h` | Task 9 fix round 1: the tick publishes inside `zeesdr::publishIfStreaming` (engine meter lock, only while a source streams; the engine clears every VFO owner on stop); in CTCSS mute `squelchOpen` also requires the required tone (atomic mirror `tickRequiredTone`, set through new `setRequiredTone()` wherever `ctcss.setRequiredTone` was called); `selectDemod` swaps the pointer under `telemetryMtx` and stops/deletes the old demodulator after releasing it; `applySetting` no longer under `telemetryMtx`; `enable()` selects the demodulator before `ifChain.start()` (the constructor's order); readouts `rdsProgramType`, `rdsCoverage` (`mode=='WFM' && rds && rdsAdvanced`), `rdsCallsign` (also `rdsRegion=='na'`). | Review: stale readouts after Stop; squelch lamp lit while CTCSS mutes; `rdsAdvanced` promised details that were never shown. |
| `decoder_modules/radio/src/demodulators/wfm.h` | Task 9 fix round 1: `telemetry()` reads atomic copies of `_rds`/`_rdsIncremental`/`_rdsInfo`/region (`syncTickFlags()`, called after `init` and the RDS `applySetting` branches); with Advanced RDS info adds `rdsProgramType` (rds.h EU/US name tables by region), `rdsCoverage` (`AREA_COVERAGE_TO_STR`), `rdsCallsign` (North America); blank `rdsPS` omitted; `rdsAdvanced` help describes exactly those readouts. | Same review. |
| `decoder_modules/radio/src/demod.h` | Task 9 fix round 1: `telemetry()` contract comment (runs concurrently with `applySetting`; read only atomics/locked state). | Same review. |
| `decoder_modules/radio/src/radio_module.h` | Task 10: the `volume` branch of `onSettingChanged` runs before the `!enabled \|\| !selectedDemod` check, so the radio's volume (the stream volume, upstream's sidebar slider) can be set while the instance is disabled. | Task 10: instance enable/disable through the C ABI; the stream exists while the radio is disabled. |
| `decoder_modules/radio/src/rds.h`, `rds.cpp` | Phase 3b: `Decoder::requestReset()` (lock-free counter; every `*Valid()` is false while a reset is pending; the next `process()` on the DSP thread clears the block sync and all decoded state, then marks the reset done) and `rds::RetuneWatch` (absolute frequency change of 1 Hz or more). | Phase 3b: a retune clears RDS at once, so a new station's first PS segments are never mixed with the old name. |
| `decoder_modules/radio/src/demod.h`, `demodulators/wfm.h`, `radio_module.h` | Phase 3b: `virtual void onRetune()` (WFM: `rdsDecode.requestReset()`); `onVfoChanged` caches the VFO offset in an atomic, and `publishTelemetry` (telemetry tick, DSP thread, no API lock) calls `onRetune()` when centre + offset changed, so the RDS keys go out as null in the same tick. | Same. |
| `source_modules/rtl_sdr_source/src/main.cpp` | Task 11: `worker` reports an unexpected `rtlsdr_read_async` return with `zeesdr::reportSourceLost(SOURCE_NAME, <same message>, {"code": ret})` (the engine emits DEVICE_LOST and stops the source) instead of emitting DEVICE_LOST itself; the `stopping` flag became `zeesdr::ReadEndGate readEnd` (`arm()` in `startLocked`, `beginStop()` in `stop` before `rtlsdr_cancel_async`). `asyncHandler` publishes each window's `overloadFraction` (`OverloadMeter::takeWindowFraction`) through `zeesdr::publishIfStreaming`; readOnly descriptor `overloadFraction` (Float 0..1, group "Signal level"); `stop` calls `telemetry().clearOwner("source.RTL-SDR")` after the worker joined, outside `mtx`. Constructor (before `registerSource`) and `doRefresh` call `zeesdr::reportSourceAvailability` (any identified dongle). `selectByKeyLocked` keeps a saved dongle that is missing while no other usable dongle exists (none plugged in, or only unidentified ones) selected with its own saved settings (`loadDeviceSettingsLocked`, split out of `selectById`), so edits are saved to its config entry and applied when it is opened; re-selecting that "(not found)" option is accepted as a no-op. | Task 11: engine hooks for device lost, start-up source choice and overload telemetry; config edits while the dongle is unplugged were dropped. |
| `source_modules/rtl_sdr_source/src/overload_meter.h` | Task 11: `takeWindowFraction()` (each completed window's clipped fraction once; cleared by `reset`). | Task 11: `overloadFraction` telemetry. |
| `source_modules/rtl_sdr_source/src/device_loss.h` | New ZeeSDR file (GPL-3.0-or-later): `ReadEndGate` (tells a cancelled read from a lost device) and the DEVICE_LOST message/`code` payload, unit-tested without hardware. | Task 11. |
| `source_modules/rtl_sdr_source/src/main.cpp` | Task 11 fix round 1: `stop` retries `rtlsdr_cancel_async` every 10 ms (`zeesdr::cancelUntilDone`, 5 s then an error log) until the worker sets `workerDone`, because librtlsdr's cancel is a no-op (-2) until `rtlsdr_read_async` has set RUNNING (a stop right after a start hung in the join); `worker` skips the read when the stop came first. The stored gain is snapped and written back only with the device's own table (`gainTableFromDevice`); with the default table (device absent or unreadable) `gainDb`/upstream `gain` stay as stored and are resolved when the device is opened (`zeesdr::loadStoredGain`/`applyPendingGain`, `pendingGain`; a user gain edit replaces it). `startLocked` uses the single plugged-in dongle when the saved one is missing (`StartChoice::switched`; persisted as `device`, logged). `overloadFraction` rounded to 0.001. Device options and the `_INIT_` repair moved to `zeesdr::deviceOptions`/`repairRtlConfig`; `nearestGainId` calls `zeesdr::nearestGainIndex`. | Task 11 review: owner's only hardware path. |
| `source_modules/rtl_sdr_source/src/device_list.h` | Task 11 fix round 1: `StartChoice::switched` (exactly one other identified dongle), `deviceOptions`, `repairRtlConfig`, `nearestGainIndex`, `StoredGain`/`loadStoredGain`/`applyPendingGain`. | Same review: unit-testable without hardware. |
| `source_modules/rtl_sdr_source/src/device_loss.h` | Task 11 fix round 1: `ReadEndGate::stopRequested()`, `cancelUntilDone()`. | Same review. |
| `source_modules/rtl_sdr_source/src/main.cpp` | Task 11 fix round 2: `stop` keeps cancelling with no deadline (one error line after 5 s) and joins only once `workerDone`; the start-time switch to the single plugged-in dongle is saved (`device`) only after open and sample rate succeed, and on failure the selection reverts to the saved dongle with its settings (`fail` in `startLocked`). | Task 11 review round 2. |
| `source_modules/rtl_sdr_source/src/device_loss.h` | Task 11 fix round 2: `cancelUntilDone(cancel, done, poll, slowAfter, onSlow)` has no deadline; `onSlow` once. | Same review. |
| `core/src/config.cpp` | Final fix wave: `load()` reads the whole file, refuses nesting deeper than 64 levels (`zsdrNestingTooDeep`, an iterative scan that skips strings) before `json::parse`, and treats an over-deep file like an unparseable one; a corrupt file is renamed to `<name>.corrupt-<YYYYMMDD-HHMMSS>` (`zsdrBackupCorrupt`, newest 3 kept; only names whose suffix is exactly a `YYYYMMDD-HHMMSS` stamp are pruned; rename and prune fail separately) and a warning names the backup before the defaults are saved (upstream: `flog::error` and overwrite). If the rename fails, the manager runs on the defaults in memory and `save()` refuses for that manager until the next `load()` (file-local `savesBlocked`), so the user's file is never overwritten. Inline `// ZeeSDR:` markers added on the Task 3 retry-state lines in the destructor and `autoSaveWorker`. | Final review B-I1/B-M1: a deeply nested `config.json` (core or any module config) overflowed the stack in recursive json copy/dump on every start; the user's broken file was destroyed without a trace. Tests `ConfigManagerLoad.*`, `AbiLifecycle.DeeplyNested*`. |
| `source_modules/file_source/src/main.cpp` | Final fix wave: the constructor opens a path from `file_source_config.json` only if it is a local drive path (allowlist `zeesdr::isLocalDrivePath`: `X:\...`, `X:/...`, `\\?\X:\...`); anything else (UNC, `\\?\UNC\`, `\\.\`, `\??\`, relative) is kept in `deferredPath` and opened by the first `start` (which then applies its sample rate and centre, as selecting it does); a failed deferred open stays deferred and is retried by the next `start`. A path picked through the `path` setting is opened at once, UNC included (`openFile` clears `deferredPath`). | Final review B-M3: a config file could make the engine connect to an SMB host at start-up (the saved source is selected automatically) and offer the user's credentials. |
| `source_modules/file_source/src/network_path.h` | New ZeeSDR file (GPL-3.0-or-later): `isLocalDrivePath`, unit-tested in `engine/tests/test_file_source.cpp` (`FileSource.OnlyLocalDrivePathsOpenAtStartup`). | Same. |
| `misc_modules/scanner/src/main.cpp` | Phase 3a Task 10: rewritten on descriptors (owner = the instance name, bundled instance "Scanner"; `scanner.dll` added to `kDefaultModules`/`kBundledModules`). The ImGui menu, `gui::waterfall` and `tuner::normalTuning` are gone: range mode reads the engine's FFT ring (`FftRing::readFrom`), retunes through `Engine::tuneVfoExact` posted as an engine task (ruling B1), accepts a frame only with the expected centre and after the dwell (I5), measures the receiver with `meter::vfoSignalInfo`, and keeps hits in a ring read with the `hits` method (`hitSeq` telemetry is a doorbell, B2). Level modes auto / squelch / manual, lock-out, skip, stop reasons as notices. Phase 3b Task 3 adds list mode: `target` `list`, the `setChannels` method (at most 4096 channels, each with an optional mode and bandwidth set on the radio in the same engine task as the retune), lockouts and unreachable channels counted per pass, and the VFO's own level measured over its whole bandwidth; the manual-tune notice now reads "Scan stopped because the frequency was changed (by you or another program)." Upstream's back/forward buttons are not ported. | Phase 3a: the scanner in the engine. |
| `misc_modules/scanner/src/scan_logic.h` | New ZeeSDR file (GPL-3.0-or-later): upstream's `findSignal`/`getMaxLevel` as pure functions on one FFT frame, plus the noise floor, the noise-peak allowance of the automatic level, the frame gate, range stepping, the hit ring and the channel cursor of list mode (`ChannelCursor`); unit-tested in `engine/tests/test_scan_logic.cpp`. | Same. |
| `misc_modules/recorder/src/main.cpp` | Phase 3a Task 9: rewritten on descriptors (owner = the instance name, bundled instance "Recorder"; `recorder.dll` added to `kDefaultModules`/`kBundledModules`; max instances 1). The ImGui menu, `FolderSelect`, the volume meter, the module interface (`modComManager`), the RF64 container and the uint8/int32 sample types are gone (ruling I4: int16 and float32). Audio binds a radio stream through `sinkManager.bindStream` only while recording; baseband binds `iqFrontEnd.bindIQStream` (effective rate). Files are written by `wav_file.h` (create-new, never overwrite, sizes patched every 2 s, ruling I1 and I2); the folder is created only at Start and must pass `folderPathProblem` (ruling I3, `""` = `%USERPROFILE%\ZeeSDR Recordings`); upstream's `recPath` config key is never read. A 2 s monitor thread posts a tick task (ruling B1) that stops on low disk space or a stopped source, rolls a part over on a rate change and patches the header; a failed write posts a stop; parts also roll over before the WAV size limit. Methods `setLabel`, `estimate`; test-only `_test` with `ZEESDR_RECORDER_TEST_HOOKS=1`. | Phase 3a: the recorder in the engine. |
| `misc_modules/recorder/src/recorder_logic.h`, `wav_file.h` | New ZeeSDR files (GPL-3.0-or-later): file naming, labels, Windows-safe names, parts and sizes (pure, `engine/tests/test_recorder_logic.cpp`); the WAV writer. | Same. |
| `misc_modules/recorder/CMakeLists.txt` | Phase 3a Task 9: links `shell32` and `ole32` (`SHGetKnownFolderPath`, `CoTaskMemFree`). | Same. |
| `core/src/signal_path/sink.h`, `sink.cpp` | Phase 3a Task 9 review (I1): `SinkManager::bindStreamSrChange` / `unbindStreamSrChange` subscribe a handler to a stream's `srChange` event (the stream map is private). | The recorder rolls a part over the moment an audio stream's rate changes. |
| `misc_modules/rigctl_server/src/main.cpp`, `CMakeLists.txt` | Phase 3b Task 12: rewritten on descriptors (owner = the instance name, bundled instance "Rigctl Server"; `rigctl_server.dll` added to `kDefaultModules`/`kBundledModules`; max instances 1). ImGui, `utils/networking.h`, `gui::waterfall`, `tuner::` and the modCom recorder/radio/meteor interfaces are gone: the sockets are `zeesdr_net`'s TcpListener (4 programs, 127.0.0.1 unless `allowLan`, off by default), parsing and reply bytes are `rigctl_proto.h`, and every command that needs the engine runs as an engine task (`Engine::tuneVfo`, the radio's `mode`/`bandwidth` settings, `startSource`/`stopSource`, the Recorder's `start`/`stop` actions) with a 2 s wait (rulings B1/B2). Config keys `host` and `recorder` are dropped on load; `tuning` -> `control`, `recording` -> `recorderControl`, `autoStart` -> `enabled`. The CMake file links `zeesdr_net` and drops the recorder/meteor/radio include paths. | Phase 3b: the rigctl server in the engine. |
| `misc_modules/rigctl_server/src/rigctl_proto.h` | New ZeeSDR file (GPL-3.0-or-later): the pure rigctl parser and formatter (Task 11), with upstream's reply bytes; fuzz-tested in `engine/tests/test_rigctl_proto.cpp`. | Same. |
