<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# Porting an SDR++ module to the headless engine

`file_source` (Task 9) is the reference port: `engine/sdrpp/source_modules/file_source/src/main.cpp`, tests in
`engine/tests/test_file_source.cpp`. Use it as the template for `rtl_sdr_source`, `radio` and `audio_sink`.

## Ground rules

- Edit the upstream file in place under `engine/sdrpp/`. Mark each change with a `// ZeeSDR:` comment and add a
  row to the table in `docs/upstream-sync.md`.
- Replace only the UI: `imgui.h`, `gui/*`, `SmGui`, `menuHandler` bodies, `gui::waterfall`, `gui::freqSelect`,
  `tuner::`. Worker threads and DSP code stay as they are. Never touch `engine/sdrpp/core/src/dsp/`.
- Paths in settings and configs are UTF-8 `std::string`s. Open files through
  `std::filesystem::path(std::u8string(s.begin(), s.end()))`, never the narrow `fstream`/`fopen` overloads.

## Settings: descriptors instead of ImGui widgets

Every former widget becomes a `zeesdr::SettingDescriptor` (`engine/zeesdr/settings/descriptor.h`) registered
under one owner in the module constructor:

```cpp
zeesdr::settings().registerOwner("source.File", makeDescriptors(),
    [this](const std::string& key, const json& value) { return onSettingChanged(key, value); });
zeesdr::settings().setFromModule("source.File", "path", path);   // reflect the loaded config values
```

- Owner names: `source.<SourceName>` for sources (the name passed to `sourceManager.registerSource`, e.g.
  `source.File`, `source.RTL-SDR`), and the instance name for decoders and sinks unless the task brief says
  otherwise. Keys are short and local to the owner (`path`, `gain`).
- Unregister the owner in the destructor (`unregisterOwner`), before the state the handler uses goes away.
- Handler semantics (`engine/zeesdr/settings/registry.h`):
  - It runs inside `SettingsRegistry::set()` on the caller's thread. The value is already type- and
    range-checked against the descriptor.
  - Return `false` to reject (the C ABI returns `ZSE_ERR_REJECTED`, nothing is stored). Reject what the device or
    module cannot do right now, e.g. changing the file while it plays.
  - While it runs, `get()` still returns the old value; the new one is stored only after it returns `true`.
  - Never `set()` a different owner from inside the handler (deadlock risk). The same owner is fine.
  - Report state the module changed by itself (device found, rate clamped) with `setFromModule()`: no handler
    call, no validation, safe from worker threads.
- Threading: the handler, the source callbacks (`select`, `start`, `stop`, `tune`) and the destructor may run on
  different threads. Guard shared state with a module mutex, and do not hold it while calling
  `core::setInputSampleRate` or `sigpath::sourceManager.tune` (they call back into the module).

## Config persistence

Keep upstream's per-module `ConfigManager config;` (`<root>/<module>_config.json`, root = the engine config
directory). In `_INIT_`: `setPath`, `load(defaults)`, then repair missing or wrong-typed keys (configs may be old
or hand-edited, and a `json` conversion that throws in the constructor takes the engine down), then
`enableAutoSave()`. In the handler, after applying a value: `config.acquire(); config.conf[key] = v;
config.release(true);`. In the constructor, read the config and push each value into the registry with
`setFromModule`, so settings survive a restart. `_END_` saves.

## Errors and events

- A source whose start handler cannot start (no file, device missing, open failed) calls
  `zeesdr::reportSourceStartFailed(sourceName, message)` and returns. `zse_start` then fails with
  `ZSE_ERR_DEVICE` and `message` in `zse_last_error`. Upstream just returned silently.
- Runtime faults go through the event bus: `zeesdr::events().emit(ZSE_EVT_DEVICE_LOST, sourceName,
  json{{"message", "..."}})`. `emit` never throws and replaces invalid UTF-8 (device names) with U+FFFD.
- Messages are for the user: say what went wrong and what to do ("Recording not found: <path>. Check that the
  file still exists, or pick another one.").

## Help text for beginners

Every descriptor has `help.shortText`; `Tier::Simple` ones also have `detail`, `effect` and `whenToChange`
(`zeesdr::lintOwner` enforces this). Write for someone who has never used an SDR:

- `shortText`: one plain sentence saying what it is. No jargon without an explanation.
- `detail`: what it means and where the value comes from.
- `effect`: what changes in the spectrum, waterfall or audio when you change it, including side effects
  ("takes effect the next time playback starts").
- `whenToChange`: the situation in which a user should touch it, and when to leave it alone.

Put the rest in `Tier::Advanced`. Fill `related` with keys of the same owner that interact.

## Build and tests

- `engine/CMakeLists.txt`: `option(OPT_BUILD_<MODULE> ... ON)`, `add_subdirectory(sdrpp/.../<module>)`, then
  `zeesdr_module(<target>)`. The upstream module `CMakeLists.txt` stays unchanged (it links `sdrpp_core`, an alias
  of `zeesdr_core`). The DLL lands in `build/<preset>/bin/modules` with its third-party DLLs.
- Tests go in `zeesdr_module_tests` (`engine/tests/CMakeLists.txt`): one shared `zse_init` per process with
  `modulesDir = ZEESDR_MODULES_DIR` and a non-ASCII config directory; the engine loads the modules from its default
  config list. `ctest` runs each test in its own process, a direct run shares one engine, so every test sets the
  values it depends on. Synthetic IQ recordings: `engine/tests/support/iq_wav.h`.

## Checklist

- [ ] `zeesdr::lintOwner` clean for the owner (a test checks it).
- [ ] No `imgui.h`, `gui/*`, `smgui.h`, GLFW or OpenGL includes: `scripts/check-no-imgui.ps1` exits 0.
- [ ] DSP and worker code untouched; `git diff --stat engine/sdrpp/core/src/dsp` is empty.
- [ ] Start failures call `reportSourceStartFailed`; runtime faults emit events.
- [ ] Settings persist in the module config and are loaded back at start-up (tested).
- [ ] File paths handled as UTF-8.
- [ ] Every upstream edit logged in `docs/upstream-sync.md`.
