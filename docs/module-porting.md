<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# Porting an SDR++ module to the headless engine

`file_source` (Task 9) is the reference port: `engine/sdrpp/source_modules/file_source/src/main.cpp`, tests in
`engine/tests/test_file_source.cpp`. Use it as the template for `rtl_sdr_source`, `radio` and `audio_sink`.

## Ground rules

- Edit the upstream file in place under `engine/sdrpp/`. Mark each change with a `// ZeeSDR:` comment and add a
  row to the table in `docs/upstream-sync.md`.
- Replace only the UI: `imgui.h`, `gui/*`, `SmGui`, `menuHandler` bodies, `gui::waterfall`, `gui::freqSelect`,
  `tuner::`. Worker threads and DSP code stay as they are. Never touch `engine/sdrpp/core/src/dsp/` (the only
  exception is the recorded ZeeSDR lost-wakeup patches in `dsp/buffer/ring_buffer.h` and `dsp/buffer/frame_buffer.h`;
  see `docs/upstream-sync.md`).
- Paths in settings and configs are UTF-8 `std::string`s. Open files through
  `std::filesystem::path(std::u8string(s.begin(), s.end()))`, never the narrow `fstream`/`fopen` overloads.

## Settings: descriptors instead of ImGui widgets

Every former widget becomes a `zeesdr::SettingDescriptor` (`engine/zeesdr/settings/descriptor.h`) registered
under one owner in the module constructor:

```cpp
ownerRegistered = zeesdr::settings().registerOwner("source.File", makeDescriptors(),
    [this](const std::string& key, nlohmann::json& value) { return onSettingChanged(key, value); });
if (ownerRegistered) zeesdr::settings().setFromModule("source.File", "path", path);   // reflect the loaded config values
```

- Owner names: `source.<SourceName>` for sources (the name passed to `sourceManager.registerSource`, e.g.
  `source.File`, `source.RTL-SDR`), and the instance name for decoders and sinks unless the task brief says
  otherwise. Keys are short and local to the owner (`path`, `gain`).
- `registerOwner` returns `false` (and logs) when the owner name is already registered: the registry never replaces
  an owner, so one module cannot take over another's settings. Keep the result (`ownerRegistered`); when it is
  false the module runs without settings and must not call `setFromModule`, `replaceDescriptors` or
  `unregisterOwner` for that name (they would act on the other owner). The engine refuses instance names that
  collide with owners (`zeesdr::instanceNameProblem`: `core`, `source.*`, `sink.*`, `stream.*`, existing owners).
- Unregister the owner in the destructor (`unregisterOwner`, only if `ownerRegistered`), before the state the
  handler uses goes away.
- Handler semantics (`engine/zeesdr/settings/registry.h`):
  - It runs inside `SettingsRegistry::set()` on the caller's thread. The value is already type- and
    range-checked against the descriptor.
  - Return `false` to reject (the C ABI returns `ZSE_ERR_REJECTED`, nothing is stored). Reject what the device or
    module cannot do right now, e.g. changing the file while it plays.
  - While it runs, `get()` still returns the old value; the new one is stored only after it returns `true`.
  - Snap/coerce by rewriting `value`: the handler takes `nlohmann::json& value` and may change it (snap a gain to a
    device table, clamp, round). `set()` re-validates the rewritten value against the descriptor, stores and emits
    that one, and returns `ZSE_ERR_REJECTED` if it no longer validates. No helper threads needed.
  - Never `set()` a different owner from inside the handler (deadlock risk). The same owner is fine.
  - Report state the module changed by itself (device found, rate clamped) with `setFromModule()`: no handler
    call, no validation, safe from worker threads.
- Threading: the handler, the source callbacks (`select`, `start`, `stop`, `tune`) and the destructor may run on
  different threads. Guard shared state with a module mutex. Do not hold it while calling
  `sigpath::sourceManager.tune`, which calls back into the module's `tune` handler. `core::setInputSampleRate`
  does not call back, but restarts the DSP chain, so file_source also calls it without the lock.

### Descriptor fields added in ABI v2 (Phase 1a Task 7)

- `visibleWhen` is evaluated by the engine. The schema carries `"visible": bool` per setting, and
  `ZSE_EVT_VISIBILITY_CHANGED {"visible": {"<key>": bool}}` reports the keys that flip (after `set`,
  `setFromModule`, `replaceDescriptors`, or a context change). An expression may use the owner's own keys and the
  context variables `@source` (selected source name, `""` when none) and `@tier` (core setting `ui.tier`:
  `'simple'` or `'advanced'`). An empty expression, or one that does not parse, counts as visible. Lint still
  fails the build on a bad expression. `visible` reflects `visibleWhen` only, because the shell does the tier
  filtering (the user can pin advanced settings into Simple). Do not use `@tier` just to hide advanced settings;
  that is what `tier` is for.
- `readOnly = true` marks a readout (signal level, detected device, decoded station name). It is schema only: its
  `value` is always `null`, `set` returns `SetResult::ReadOnly` (the ABI returns `ZSE_ERR_REJECTED`,
  `"'<owner>'/'<key>' is read-only"`), and `setFromModule` ignores it. Publish the live value as telemetry. Any type
  except `Action` (lint error). A read-only setting needs only `help.shortText`, even in the simple tier.
- `fileExtensions` (File type only, each starting with `.`; lint checks both) lists what the shell's file picker
  offers, e.g. `{".wav"}` for file_source's `path`. Empty means any file. The schema carries it as
  `"fileExtensions"` on `file` settings.

## Mode-dependent settings (radio, Task 10)

When a menu shows different controls depending on a mode (the radio's demodulators), register one stable schema:
the union of every mode's settings, each with `visibleWhen` on the mode key (`mode=='WFM' || mode=='NFM'`). A mode
change then changes values (`setFromModule`), never the schema, so keys stay stable and the UI need not rebuild.
The handler rejects a setting the current mode does not have. Sub-objects contribute their part through methods
such as `Demodulator::describe()` / `settingValues()` / `applySetting()`; the module merges descriptors with the
same key and builds `visibleWhen` from the modes that have them. Values each mode keeps for itself (upstream stores
them per demodulator in the config) are pushed with `setFromModule` after the switch.

Audio streams are routed with the core setting `stream.<name>.sink` (options = registered sink providers). Tests
use the in-memory `Capture` provider (`engine/tests/support/capture_sink.h`) and `support/goertzel.h`.
Beware `for (auto& [k, v] : f().items())` over a temporary `json`: the temporary dies before the loop runs.

## View: centre frequency lock

`gui::waterfall.centerFrequencyLocked` is now `zeesdr::vfos().centerFrequencyLocked`, written only through
`zeesdr::vfos().setCenterLocked(bool)` (it emits `ZSE_EVT_FREQUENCY_CHANGED {"locked"}`). A source whose centre cannot
change sets it in its select handler and clears it on deselect (file_source: a recording plays at the frequency it
was made at). While it is set, `Engine::tune` returns `ERR_CENTER_LOCKED` (`zse_tune`: `ZSE_ERR_REJECTED`,
nothing changes), `Engine::tuneVfo` only moves VFOs inside the band, and `Engine::init` skips its start-up retune, so
the view and FFT centre stay on the source's
frequency. Selecting a source without the lock afterwards (`Engine::selectSource`) tunes it to the configured
frequency, as start-up does. Live devices (RTL-SDR) leave it alone. `tuner::tune(TUNER_MODE_IQ_ONLY, "", f)` becomes
`sigpath::sourceManager.tune(f)`.

## Untrusted input

Treat file and device data as untrusted: validate it before it reaches the DSP. A header, a device-reported rate
or a USB string can be truncated, zero, absurd or not UTF-8. file_source rejects truncated headers, channel counts
other than 2, bit depths other than 16/32, a format tag that does not match the bit depth (16-bit must be PCM,
32-bit must be IEEE float) and rates outside 1 kHz to 100 MS/s (a rate below 200 Hz would give the worker a block
size of 0 and make it spin). Its float worker replaces NaN and infinite samples with 0, and the WAV reader zero-fills
what a short file cannot supply. Clamp config doubles before casting them to `int` (`(int)1e30` is undefined).
Each rejection gives the user a plain-language message through `reportSourceStartFailed`. Add a test with a broken input for every check.

### Presets and file settings (future work)

A future preset import (Phase 1 or later) must never carry `File` settings (e.g. `source.File`/path) or the core
config keys `modules` / `modulesDirectory`: a shared preset could otherwise make the engine open an arbitrary file
or load an arbitrary DLL. Whether `File` settings should refuse UNC paths (`\\server\share\...`, which make
Windows contact a remote host) is a Phase 1 decision.

## Config persistence

Keep upstream's per-module `ConfigManager config;` (`<root>/<module>_config.json`, root = the engine config
directory). In `_INIT_`: `setPath`, `load(defaults)`, then repair missing or wrong-typed keys (configs may be old
or hand-edited, and a `json` conversion that throws in the constructor takes the engine down), then
`enableAutoSave()`. `ConfigManager::save` writes `<file>.tmp` and moves it over the config in one step
(a failed save never truncates the file) and replaces invalid UTF-8 instead of throwing. The engine's own
`config.json` is repaired by `zeesdr::config::repair` (`engine/zeesdr/config_repair.h`) before it is read. In
the handler, after applying a value: `config.acquire(); config.conf[key] = v; config.release(true);`. In the constructor, read the config and push each value into the registry with
`setFromModule`, so settings survive a restart. `_END_` saves.

## Errors and events

- A source whose start handler cannot start (no file, device missing, open failed) calls
  `zeesdr::reportSourceStartFailed(sourceName, message)` and returns. `zse_start` then fails with
  `ZSE_ERR_DEVICE` and `message` in `zse_last_error`. Upstream just returned silently.
- A running device that goes away (the read loop ends without a stop request) is reported with
  `zeesdr::reportSourceLost(sourceName, message, json{{"code", ret}})` from the worker: the engine emits
  `ZSE_EVT_DEVICE_LOST` and stops the source on its own thread (`SOURCE_STOPPED {"reason":"lost"}`). Set a stopping
  flag in the stop handler before cancelling the read, so a user stop is not reported as a loss (the RTL-SDR source
  uses `ReadEndGate`, `rtl_sdr_source/src/device_loss.h`). Other runtime faults go through the event bus:
  `zeesdr::events().emit(ZSE_EVT_OVERLOAD, sourceName, json{...})`. `emit` never throws and replaces invalid UTF-8
  (device names) with U+FFFD.
- Sources that can tell whether a device is present call `zeesdr::reportSourceAvailability(sourceName, bool)` in
  their constructor (it decides the start-up source on a fresh config) and again when they re-scan.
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
  values it depends on. The shared engine lives in `engine/tests/module_env.h`: a test file seeds module configs
  before `zse_init` with `moduletest::onPreInit` and reads start-up values with `moduletest::onPostInit`. Synthetic
  IQ recordings: `engine/tests/support/iq_wav.h`.

## Checklist

- [ ] `zeesdr::lintOwner` clean for the owner (a test checks it).
- [ ] No `imgui.h`, `gui/*`, `smgui.h`, GLFW or OpenGL includes: `scripts/check-no-imgui.ps1` exits 0.
- [ ] DSP and worker code untouched: `git diff --stat engine/sdrpp/core/src/dsp` against the previous upstream-synced
  commit lists only the allowlisted lost-wakeup patches (`dsp/buffer/ring_buffer.h`, `dsp/buffer/frame_buffer.h`).
- [ ] Start failures call `reportSourceStartFailed`; runtime faults emit events.
- [ ] Settings persist in the module config and are loaded back at start-up (tested).
- [ ] File paths handled as UTF-8.
- [ ] File/device data validated before it reaches the DSP, with a broken-input test for each check.
- [ ] Every upstream edit logged in `docs/upstream-sync.md`.

## Lost devices

A running device that disappears is reported with `zeesdr::reportSourceLost(name, message, extra)` (`engine/zeesdr/engine.h`).
It may be called from any thread, typically the read worker. Never stop the source from the worker yourself: stop
handlers join the worker, so the worker would wait for itself. The engine emits `ZSE_EVT_DEVICE_LOST`, then stops the
source on its own task thread and emits `ZSE_EVT_SOURCE_STOPPED {"reason":"lost"}`. A report that arrives after the user
stopped or restarted is ignored, and a report made during the start handler is held back until the start succeeded. Set a
"stop requested" flag in your stop handler before you cancel the read, so a user stop is not reported as a loss.
Write the message for the user ("The RTL-SDR was unplugged. Plug it back in and press Start.").

## Device availability

A source that can tell whether a usable device is present (RTL-SDR after enumeration) must call
`zeesdr::reportSourceAvailability(name, hasDevice)` synchronously in its constructor, before `registerSource` returns
control to the engine, and again after a re-scan. `Engine::init` picks the default source on a fresh config right after
the modules load: the first source that reported a device wins, with none it falls back to `File`. A report made later
(another thread, a deferred scan) is too late for that choice. The report is forgotten at shutdown.

## Telemetry

Live readouts (levels, detected tones, decoded station names) are published with
`zeesdr::telemetry().publish(owner, key, value)` (`engine/zeesdr/telemetry/telemetry.h`); a `null` value means
"unavailable". The shell sees them as `ZSE_EVT_TELEMETRY` events and `zse_get_telemetry(owner)` snapshots.

- Declare each readout as a `readOnly` descriptor in the schema (group "Signal" for the radio), with `help.shortText`.
  The descriptor's own `value` stays `null`; the live value only travels as telemetry.
- `signalDbfs` and `snrDb` are reserved engine keys of each VFO; do not publish them yourself. A module may publish
  its own keys under its settings owner (the radio: `squelchOpen`, `ctcssDetected`, `rdsPI`, `rdsPS`, `rdsRT`, and
  `rdsProgramType`/`rdsCoverage`/`rdsCallsign` while `rdsAdvanced` is on; RTL-SDR: `overloadFraction`).
- Publishing is throttled by the engine (at most 10 changes a second per key, equal values dropped, the last value of a
  burst always arrives). Still publish no more often than your data changes, and from DSP threads only through
  `zeesdr::publishIfStreaming(fn)`, which runs `fn` only while a source streams, so a late block cannot republish a
  value after the source stopped.
- Call `zeesdr::telemetry().clearOwner(owner)` when the readouts stop being true (stop, disable, delete, destructor). It
  publishes `null` for every key and the snapshot becomes `{}`; otherwise the shell keeps showing the last value.
- Never take the module's main mutex on a DSP thread, and never wait for a thread that holds it. The radio's `disable()`
  holds its mutex while it joins the DSP thread, so its tick uses a separate `telemetryMtx` with `try_lock` and skips the
  tick when busy. Read settings from atomic mirrors in the tick.

## Centre lock

A source whose centre frequency cannot change (the file source: a recording plays at the frequency it was made at) calls
`zeesdr::vfos().setCenterLocked(true)` when it is selected and `setCenterLocked(false)` when it is deselected. Never assign
`centerFrequencyLocked` directly: the setter emits `ZSE_EVT_FREQUENCY_CHANGED {"locked"}`. While locked, `zse_tune`
returns `ZSE_ERR_REJECTED`, and `zse_tune_vfo` accepts only frequencies inside the recording. See [View: centre frequency lock](#view-centre-frequency-lock).

## File settings

A `File` setting lists what the shell's file picker should offer in `fileExtensions` (each starting with `.`, e.g.
`{ ".wav" }` for the file source's `path`); empty means any file. The engine does not enforce it: still validate the
file when you open it. UNC paths are accepted when the user picks them; presets and imports never carry `File`
settings.

## Folder settings (ABI v3)

A `Folder` setting (`SettingType::Folder`, schema `"folder"`) holds a full folder path on a local drive, such as the
recorder's `C:\Users\you\ZeeSDR Recordings`. `zeesdr::folderPathProblem(path)` (`settings/registry.h`) is the one
implementation of the rules and gives the reason in words; use it for paths that do not come through `set()`. The
shell mirrors the same list. A value is accepted when:

1. it is `""`, which means "unset": the module uses its default folder (so a default that depends on the user
   profile is written as `""` in the descriptor); or else
2. it is at most 1024 bytes of valid UTF-8;
3. it contains no character below U+0020 (NUL and other control characters) and none of `< > " | ? *`;
4. it starts with an ASCII drive letter, `:` and `\` (`C:\`). UNC paths (`\\server\share`) and `\\?\` paths are
   refused in 3a (ruling I3), and `:` appears nowhere after the drive letter (no alternate data streams);
5. no segment (between `\` or `/` separators; empty segments are ignored) is `..`, or ends with a space or a dot;
6. no segment is a reserved Windows device name, compared without case and also with an extension: `CON`, `PRN`,
   `AUX`, `NUL`, `CONIN$`, `CONOUT$`, `COM1` to `COM9`, `LPT1` to `LPT9`, and `COM`/`LPT` with the superscript
   digits `¹`, `²`, `³` (`nul.txt` is refused too). Case is folded for the ASCII letters only, as the shell does.
   Spaces before the extension are ignored first, as Windows trims them (`NUL .txt` is `NUL`), and the message names
   that trimmed base name.

The registry refuses any other string with `ZSE_ERR_OUT_OF_RANGE` (a non-string with `ZSE_ERR_TYPE_MISMATCH`), and lint
checks a folder setting's default with the same rules. A folder setting is never `readOnly` and has no
`fileExtensions` (lint). The folder need not exist: create it when you first need it (the recorder creates its folder
at Start, never in the constructor), and still handle every file system error there. Presets, starter lists and
imports never carry a folder setting.

## Module methods (ABI v3)

Use a method (`zse_call(owner, method, params)`) instead of a setting for structured data that is not a value the
user edits in a row: a list of channels for the scanner, the station name the shell passes to the recorder. A method
has no persistence of its own, no panel row and no schema entry; if the data must survive a restart, the module saves
it in its own config.

- Register in the constructor with `zeesdr::methods().registerMethod(name, "setChannels", handler)`
  (`engine/zeesdr/methods/method_registry.h`), and call `zeesdr::methods().unregisterOwner(name)` in the destructor,
  next to `settings().unregisterOwner(name)`. `unregisterOwner` waits for a running call of that owner and cancels the
  owner's pending engine tasks.
- The handler gets the parsed params (`null` when the caller passed none; validate every field, the params are untrusted)
  and fills `result` (leave it `null` when there is nothing to return). Return `ZSE_OK` or an error status: for
  `ZSE_ERR_REJECTED` first call `zeesdr::MethodRegistry::rejectReason("A plain sentence.")`, which becomes
  `zse_last_error()`. Out-of-range input is `ZSE_ERR_OUT_OF_RANGE`. A handler that throws gives `ZSE_ERR_INTERNAL`.
- The handler runs with `Engine::apiMutex()` held and must return within 100 ms: store the data and signal your worker,
  never wait for DSP.
- `zse_call` runs the method exactly once. When the caller's buffer is too small it still ran, and the caller fetches
  the result with `zse_last_call_result`, so a method may have side effects.

## Engine tasks (ABI v3, ruling B1)

Module worker and DSP threads never take `Engine::apiMutex()` and never call `zse_*`. When a worker needs something
that must serialise with the C ABI (a retune, a per-channel mode or bandwidth change, an automatic stop, a recording's
rollover after a rate change), it posts it with `zeesdr::postEngineTask(name, fn)` (`engine/zeesdr/engine.h`): `fn` runs
later on the engine task thread with the API mutex held, in posting order. The worker then waits for the outcome on a
condition variable that also wakes on its stop flag, never on the task itself. `zeesdr::cancelEngineTasks(name)` drops
the owner's queued tasks (and one already taken but not started) and, off the task thread, waits for one that is
running; `methods().unregisterOwner(name)` calls it.

**Hard rule (review of Tasks 3+5, I1):** a cancel only drops what is queued at that moment; a thread that is still
running can post again right after it. So a module's destructor (and `disable()`, when it stops the work) must, in this
order: (1) stop and join every thread of the module that posts tasks; (2) call `methods().unregisterOwner(name)` or
`cancelEngineTasks(name)`; (3) call `cancelEngineTasks(name)` once more after the join as a backstop. Only then may the
members that tasks capture go away. Capture values where you can; a captured `this` is safe only under this rule. Every
module that posts tasks has a test that deletes its instance while its worker is posting.

## Network modules (Phase 3b)

Every module that listens or sends follows the Security baseline of the Phase 3b plan. In short: off by default,
`127.0.0.1` unless the user turns on `allowLan` ("Allow other computers"; the shell asks first), bounded connections,
input size limits and timeouts, no crash on malformed input (pure parsers with seeded fuzz tests), and plain sentences
for failures (`zeesdr::net::portInUseText`, `bindFailedText`).

- Use `zeesdr_net` (`engine/zeesdr/net/`: `policy.h`, `listener.h`), never upstream's `utils/networking.h` or `net.h`.
  Link the static library `zeesdr_net`.
- `TcpListener` runs each connection on its own thread; the handler reads with `Connection::recvSome` (timeouts in
  slices of at most 200 ms) and writes with `sendAll` (3 s budget). `stop()` joins everything; `cancelAll()` only
  cancels (use it from settings handlers, ruling B2), and `Connection::cancelled()` tells a handler to finish.
- Connection threads never take `Engine::apiMutex()`: they post engine tasks (see "Engine tasks") and wait for the
  answer with a deadline, in slices of at most 50 ms that also check `cancelled()` and the module's stop flag.
- Tests never bind a non-loopback address: `Scope::Network` binds `0.0.0.0`, but in a Debug (`ZEESDR_TESTING`) build the
  environment variable `ZEESDR_TEST_NETWORK_BIND` (e.g. `127.0.0.2`) replaces it (ruling B4). Never use a fixed port in
  a test: `engine/tests/support/free_port.h`.
- Logging: commands are not logged at info; invalid input at most once a second per connection, escaped (`\xNN`) and
  cut at 80 bytes (ruling I4).

## Decoders (Phase 4): protocol 1

A decoder module (pager, VOR, later Meteor) shows what it decodes through `zeesdr::decoders::DecoderOutput`
(`engine/zeesdr/decoders/decoder_output.h`), never through its own methods or the log. The JSON shapes (methods
`describe`, `rows`, `image`, `clear`; telemetry `state`, `status`, `outSeq`) are decoder protocol 1, frozen like an
ABI: fields may be added, never renamed or removed. The Phase 4a plan's "Shared contracts" hold the exact shapes.

CPU rules (a decoder that is off costs nothing):
1. The constructor registers settings, methods, the `DecoderOutput` and config only. It creates no VFO, starts no
   DSP block and runs no thread.
2. `enable()` creates the VFO (with `createVFO(..., selectable = false)`: a decoder VFO is never the selection
   fallback) and builds and starts the chain; `disable()` joins every thread, cancels its engine tasks, deletes the
   VFO, `clear()`s the output and sets state `off`. Both are idempotent (ruling B2).
3. Bundled decoder instances are disabled by default (`BundledModule::enabledByDefault = false`), and `Engine::init`
   turns every decoder instance off at launch (`config::decodersStartOff`): a decoder never starts by itself.
4. Applying a preset never enables a decoder.

Threading: DSP and worker threads never take `Engine::apiMutex()`. They call `addRow`, `log`, `appendImageRows` and
`newPicture`, which take only the output's own mutex (held to copy). Destructors and `disable()` follow the hard rule
of "Engine tasks". The doorbell `outSeq` goes through the throttled `telemetry().publish`, so its last value always
arrives (ruling B3); row `seq` numbers never restart, also across `clear` (ruling M3). `firstSeq` in a `rows` reply is
per generation: the highest seq the ring dropped in the current generation, plus 1 (1 when none was dropped). So a
reader that starts a new generation from `sinceSeq` 0 sees a gap only when rows of that generation were really lost.

Untrusted input: everything decoded is untrusted. Text cells, log lines and statuses go through
`decoders::cleanText` (done by `DecoderOutput`); check every length before indexing; keep every ring and picture
bounded (the view limits are enforced by the `DecoderOutput` constructor).

Privacy: a view with personal content (pager messages) is declared `sensitive`. **Never pass decoded content to
`flog`** (or any log, event or telemetry key): log "Message received (1200 baud)", never the text or the address.
`clear()` drops sensitive rows (freed, not zeroised).

Tests: each decoder module registers a `_test` method only under `ZEESDR_TESTING` (Debug) that returns
`{"runningBlocks": n, "threads": n}`; its test asserts zeros while the decoder is off.

State vocabulary (telemetry `state`, with one plain sentence in `status` per state and decoder): `off` (disabled),
`waiting` (on, nothing decoded in the last 10 s), `receiving` (something decoded in the last 10 s), `outOfBand` (the
decoder VFO's `signalDbfs` is null while the source runs; judged from telemetry only).

## ZeeSDR-own modules (Phase 5a)

A module that is not a port of an SDR++ module lives in `engine/zeesdr_modules/<module>/` (own `CMakeLists.txt`, sources
in `src/`), never under `engine/sdrpp/`, so a `git subtree pull` can never touch it and `docs/upstream-sync.md` has
nothing to record for it. Its `CMakeLists.txt` is the same five lines as a ported module's (`include(${SDRPP_MODULE_CMAKE})`
links it to `sdrpp_core`); `engine/CMakeLists.txt` adds `option(OPT_BUILD_<MODULE> ... ON)`, `add_subdirectory(zeesdr_modules/<module>)`
and `zeesdr_module(<module>)`. The checklist above applies unchanged (lint, no ImGui, UTF-8, tests), except the upstream-edit line.

The Signal Finder (`engine/zeesdr_modules/signal_finder`, instance "Signal Finder", bundled off) is the example of a module
that reads the FFT instead of the IQ stream:
- It registers settings and methods in the constructor and runs nothing; `enable()` starts one worker thread, `disable()`
  joins it (the hard rule), clears its state under the mutex the method reads it with, then publishes state `off`.
- The worker wakes every 250 ms and reads every frame completed since its last look from `fftRing()` (the generation is
  rechecked, frames the writer lapped are simply lost), as the scanner's reader does.
- The maths is pure and unit-tested in `engine/zeesdr/detect/signal_detector.h` (floor, peaks, average, tracker); the
  module is only the thread, the settings and the JSON. A readout named `seq` is a doorbell: the shell fetches the list with
  the `signals` method when it changes.
- Unlike a decoder it is not in `kDecoderModules`: what the user chose (on or off) survives a restart.

The Satellite Predictor (`engine/zeesdr_modules/satellite_predictor`, instance "Satellite Predictor", bundled off, Phase 4c)
is ZeeSDR's own module and wraps a pure library, `engine/zeesdr/orbit/` (static `zeesdr_orbit`: TLE parser, SGP4/SDP4, frames,
look angles, Doppler, pass finder; no network, files, threads or clock):
- It has no VFO, no DSP block, no thread and no setting rows. The constructor registers its `zse_call` methods (`load`,
  `setObserver`, `passes`, `look`, `track`, `info`), so they answer even while the instance is switched off; the shell does
  not have to enable it first.
- It keeps the loaded orbits and the observer's place in memory only; the TLE text is not kept after parsing, and neither it
  nor the place is ever logged (log lines carry counts only). Every input is bounded (text at most 256 KiB, `maxSats` at most
  64, at most 32 ids, 1 to 72 hours, at most 200 passes, at most 720 track points, strict `YYYY-MM-DDTHH:MM:SSZ` times).
- Like the Signal Finder it is not in `kDecoderModules`.
