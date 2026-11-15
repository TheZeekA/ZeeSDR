# ZeeSDR Phase 0 — Headless Engine Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Turn SDR++'s core into a UI-free engine DLL with a C ABI and a settings-descriptor system, port the four modules needed to receive audio (file source, RTL-SDR source, radio, audio sink), and prove it with a console app that tunes and plays FM. Also de-risk the WinUI 3 + Direct3D 11 hosting with a throwaway spike.

**Architecture:** SDR++ is vendored into `engine/` as a git subtree pinned to upstream commit `ea6f755ac9f746cb05e34238ec5d69e5c5d17da8`. Everything under `core/src/gui`, `core/src/imgui` and `core/backends` is excluded from the build. The few places where the signal path depends on the GUI are replaced with engine-owned state (`zeesdr/`). Modules keep upstream's file layout; each module's ImGui/SmGui `menuHandler` is replaced by `describeSettings()` + `onSettingChanged()`. The core shared library is renamed `zeesdr_core.dll` and also exports the `zse_*` C ABI.

**Tech Stack:** C++20, MSVC (VS 2022 Build Tools), CMake ≥ 3.28 + Ninja, vcpkg manifest mode, GoogleTest, FFTW3f, VOLK, zstd, RtAudio (WASAPI), librtlsdr, nlohmann/json (already in SDR++ as `json.hpp`). Spike: .NET 10 SDK, Windows App SDK 1.8+, WinUI 3.

**Spec:** `docs/superpowers/specs/2026-11-15-zeesdr-design.md` (§5.1, §5.1a, §6.1, §7.1 data path, §9 Phase 0, §12, §13)

## Global Constraints

- Windows 10 1809 (build 17763)+, x64 only in this phase.
- License GPLv3; every new source file starts with `// SPDX-License-Identifier: GPL-3.0-or-later`.
- `engine/core/src/dsp/` must not be modified (upstream-merge rule, spec §2 anti-goals). Any unavoidable change is listed in `docs/upstream-sync.md`.
- Ported modules keep upstream file paths; UI code is replaced in place, DSP code untouched.
- No file in the engine build may include `imgui.h`, `gui/*`, `smgui.h`, or GLFW/OpenGL headers (enforced by Task 6's check script).
- Every setting descriptor has `help.short`; `tier: simple` descriptors also have `detail`, `effect`, `whenToChange` (enforced by Task 5's lint).
- C ABI symbols are prefixed `zse_`; C++ engine code lives in namespace `zeesdr`.
- Config directory default: `%APPDATA%\ZeeSDR\`.
- Team is one developer + Claude: tasks are strictly sequential.
- Only RTL-SDR hardware is available; hardware steps are manual and marked **[HW]**.

## Review Focus

1. **Source started with no device / device unplugged mid-stream** — expect `ZSE_EVT_DEVICE_LOST`, engine stays alive, `zse_start` returns an error, never a crash. Test: Task 12 Step 1 (`RtlSdrSource.StartWithoutDeviceFails`), Task 9 Step 1 (`FileSource.StartWithMissingFileFails`).
2. **Setting set with wrong JSON type or out of range** (e.g. gain `"loud"` or `999`) — expect `ZSE_ERR_TYPE_MISMATCH` / clamped-or-rejected per descriptor, value unchanged on reject. Test: Task 3 `SettingsRegistry.RejectsWrongType`, `RejectsOutOfRange`.
3. **FFT size changed while a reader holds the ring** — reader must see a generation change and re-attach, never read freed memory. Test: Task 7 `FftRing.ResizeBumpsGeneration`.
4. **Non-ASCII config path** (user name with é, CJK) — engine initialises and saves config. Test: Task 8 `EngineAbi.InitWithUnicodePath`.
5. **Event callback invoked re-entrantly calls back into the ABI** (UI sets a value inside a callback) — no deadlock. Test: Task 8 `EngineAbi.CallbackMayCallSetValue`.

---

## File Structure

```
engine/
  CMakeLists.txt                 top-level ZeeSDR engine build (replaces upstream root CMake as entry)
  CMakePresets.json              windows-x64-debug / windows-x64-release (Ninja + vcpkg)
  vcpkg.json                     manifest: fftw3[float], volk, zstd, rtaudio, rtlsdr (see Task 2), gtest
  core/ source_modules/ sink_modules/ decoder_modules/ misc_modules/   ← subtree from SDR++ (pinned)
  zeesdr/
    abi/zeesdr_engine.h          public C ABI (installed header)
    abi/engine_abi.cpp           zse_* implementation
    settings/descriptor.h        SettingDescriptor, SettingType, Tier, Help
    settings/registry.h/.cpp     SettingsRegistry
    settings/visible_when.h/.cpp expression parser/evaluator
    settings/lint.h/.cpp         schema lint
    events/event_bus.h/.cpp      EventBus (engine → ABI callback)
    fft/fft_ring.h/.cpp          FftRing (layout shared with renderer)
    view/vfo_registry.h/.cpp     replaces gui::waterfall VFO bookkeeping
    engine.h/.cpp                zeesdr::Engine init/shutdown (headless replacement for sdrpp_main GUI path)
  tests/
    CMakeLists.txt
    test_registry.cpp test_visible_when.cpp test_lint.cpp test_fft_ring.cpp
    test_engine_abi.cpp test_file_source.cpp test_radio_golden.cpp test_rtl_sdr.cpp
    support/iq_wav.h/.cpp        synthetic IQ WAV writer (FM/AM/USB tones)
    support/capture_sink.h/.cpp  SinkManager provider capturing audio to memory
    support/goertzel.h           tone detector
tools/zeesdr-cli/main.cpp        console harness
scripts/bootstrap.ps1            toolchain install/verify
scripts/check-no-imgui.ps1       include-ban check
spikes/swapchain/                throwaway WinUI 3 + D3D11 spike (not shipped)
docs/upstream-sync.md
.github/workflows/engine.yml
```

---

### Task 1: Toolchain and engine skeleton

**Files:**
- Create: `scripts/bootstrap.ps1`, `engine/CMakeLists.txt`, `engine/CMakePresets.json`, `engine/vcpkg.json`, `engine/tests/CMakeLists.txt`, `engine/tests/test_smoke.cpp`

**Interfaces:**
- Produces: presets `windows-x64-debug`, `windows-x64-release`; CTest target `zeesdr_tests`; env var `VCPKG_ROOT`.

- [ ] **Step 1: Write `scripts/bootstrap.ps1`** — idempotent; installs via winget if missing: `Kitware.CMake`, `Ninja-build.Ninja`, `Microsoft.DotNet.SDK.10`; adds VC++ workload to the existing VS 2022 Build Tools (`--add Microsoft.VisualStudio.Workload.VCTools --add Microsoft.VisualStudio.Component.Windows11SDK.26100 --includeRecommended`); clones vcpkg to `C:\dev\vcpkg`, runs `bootstrap-vcpkg.bat`, sets user env `VCPKG_ROOT`. Ends by printing versions of cmake, ninja, cl, dotnet, vcpkg.
- [ ] **Step 2: Run it**
  Run: `powershell -ExecutionPolicy Bypass -File scripts/bootstrap.ps1` (elevation prompt for VS installer expected)
  Expected: final lines show cmake ≥ 3.28, ninja, cl 19.4x, dotnet 10.x, vcpkg version.
- [ ] **Step 3: Write `engine/tests/test_smoke.cpp`** — `TEST(Smoke, Builds) { EXPECT_EQ(1 + 1, 2); }`; minimal `engine/CMakeLists.txt` (project `zeesdr_engine`, C++20, `enable_testing()`, `add_subdirectory(tests)`), `vcpkg.json` with `gtest` only for now, presets using generator Ninja, toolchain `$env{VCPKG_ROOT}/scripts/buildsystems/vcpkg.cmake`, binaryDir `${sourceDir}/../build/${presetName}`.
- [ ] **Step 4: Build and test**
  Run (from a VS x64 Developer PowerShell): `cmake --preset windows-x64-debug -S engine && cmake --build build/windows-x64-debug && ctest --test-dir build/windows-x64-debug --output-on-failure`
  Expected: `100% tests passed, 0 tests failed out of 1`
- [ ] **Step 5: Commit** — `git add scripts engine && git commit -m "build: toolchain bootstrap and engine skeleton"`

### Task 2: Vendor SDR++ and confirm the unmodified build

**Files:**
- Create (subtree): `engine/core`, `engine/source_modules`, `engine/sink_modules`, `engine/decoder_modules`, `engine/misc_modules`, `engine/sdrpp_module.cmake`, `engine/upstream/` (remaining upstream root files: `CMakeLists.txt`, `license`, `readme.md`, `root/`)
- Create: `docs/upstream-sync.md`

- [ ] **Step 1: Add upstream as subtree** — `git remote add sdrpp https://github.com/AlexandreRouma/SDRPlusPlus.git && git fetch sdrpp && git subtree add --prefix=engine/upstream-import sdrpp ea6f755ac9f746cb05e34238ec5d69e5c5d17da8 --squash`, then `git mv` the module/core directories to the layout above in one commit so later `git subtree pull` uses the same prefix mapping. (If directory moves make subtree pulls awkward, keep prefix `engine/` for the whole upstream tree and put ZeeSDR files alongside — record whichever is chosen in `docs/upstream-sync.md`.)
- [ ] **Step 2: Write `docs/upstream-sync.md`** — pinned commit, the merge command, the rule "never edit `core/src/dsp/`", and a table "Upstream files modified by ZeeSDR" (empty for now; every later task that edits an upstream file appends a row).
- [ ] **Step 3: Baseline build of upstream GUI app** (confirms deps before we cut anything): add `fftw3[float]`, `volk`, `zstd`, `glfw3`, `rtaudio` to `vcpkg.json`; configure upstream root CMake with `-DOPT_BUILD_AIRSPY_SOURCE=OFF -DOPT_BUILD_AIRSPYHF_SOURCE=OFF -DOPT_BUILD_HACKRF_SOURCE=OFF -DOPT_BUILD_PLUTOSDR_SOURCE=OFF -DOPT_BUILD_DISCORD_PRESENCE=OFF -DOPT_BUILD_M17_DECODER=OFF` and librtlsdr from vcpkg port `rtlsdr` (fallback: prebuilt rtl-sdr-blog release unpacked to `engine/third_party/rtlsdr`, recorded in upstream-sync.md).
  Run: `cmake --build build/upstream-baseline`
  Expected: `sdrpp.exe` and `sdrpp_core.dll` link with 0 errors. Baseline build dir is not committed.
- [ ] **Step 4: Commit** — `git commit -m "chore: vendor SDR++ ea6f755 as subtree"`

### Task 3: Setting descriptors and registry

**Files:**
- Create: `engine/zeesdr/settings/descriptor.h`, `registry.h`, `registry.cpp`
- Test: `engine/tests/test_registry.cpp`

**Interfaces:**
- Produces:
  ```cpp
  namespace zeesdr {
  enum class SettingType { Bool, Int, Float, Enum, Frequency, String, File, Action, Color };
  enum class Tier { Simple, Advanced };
  struct Help { std::string shortText, detail, effect, whenToChange; };
  struct EnumOption { std::string value, label, help; };
  struct SettingDescriptor {
    std::string key;            // local to owner, e.g. "gain"
    std::string group, label, unit;
    SettingType type;
    double min = 0, max = 0, step = 0;  // numeric types; step 0 = continuous
    std::vector<EnumOption> options;    // Enum
    nlohmann::json defaultValue;
    Tier tier = Tier::Advanced;
    std::string visibleWhen;            // "" = always
    Help help;
    std::vector<std::string> related;
  };
  enum class SetResult { Ok, UnknownOwner, UnknownKey, TypeMismatch, OutOfRange, Rejected };
  class SettingsRegistry {
   public:
    using ChangeHandler = std::function<bool(const std::string& key, const nlohmann::json& value)>; // false = Rejected
    void registerOwner(const std::string& owner, std::vector<SettingDescriptor> descs, ChangeHandler onChange);
    void unregisterOwner(const std::string& owner);
    void replaceDescriptors(const std::string& owner, std::vector<SettingDescriptor> descs); // fires SchemaChanged
    nlohmann::json schema(const std::string& owner) const;      // {"owner":..,"settings":[...]} incl. current values
    std::optional<nlohmann::json> get(const std::string& owner, const std::string& key) const;
    SetResult set(const std::string& owner, const std::string& key, const nlohmann::json& value);
    void setFromModule(const std::string& owner, const std::string& key, const nlohmann::json& value); // module-originated, no handler call
    std::vector<std::string> owners() const;
    Event<std::pair<std::string,std::string>> onValueChanged;   // (owner,key) — SDR++ utils/event.h
    Event<std::string> onSchemaChanged;
  };
  SettingsRegistry& settings(); // process-wide instance
  }
  ```
  Owner naming: sources `source.<SourceName>` (e.g. `source.RTL-SDR`), module instances use the instance name (e.g. `Radio`), core settings `core`.
  Schema JSON keys per setting: `key, group, label, unit, type` (lowercase enum names), `min, max, step, options, default, value, tier, visibleWhen, help{short,detail,effect,whenToChange}, related`.

- [ ] **Step 1: Write failing tests** in `test_registry.cpp`:
  - `RegisterAndReadDefault`: register owner `t` with Float `gain` default 30 → `get("t","gain") == 30`.
  - `SetCallsHandlerAndFiresEvent`: handler records calls; `set("t","gain",12.5) == Ok`; handler saw `("gain",12.5)`; `onValueChanged` fired once with `("t","gain")`.
  - `RejectsWrongType`: `set("t","gain","loud") == TypeMismatch`; value still 30; handler not called.
  - `RejectsOutOfRange`: range 0–49.6; `set(..., 999) == OutOfRange`; value unchanged.
  - `EnumAcceptsOnlyListedValues`: options `WFM,NFM`; `set("t","mode","XYZ") == OutOfRange`.
  - `HandlerRejectionKeepsOldValue`: handler returns false → `Rejected`, value unchanged.
  - `SchemaContainsHelpAndValue`: `schema("t")["settings"][0]["help"]["short"]` equals registered text and `["value"] == 30`.
  - `UnknownOwnerAndKey`: return `UnknownOwner` / `UnknownKey`.
  - `SetFromModuleDoesNotCallHandler`: value updates, event fires, handler not called.
- [ ] **Step 2: Run** `ctest --test-dir build/windows-x64-debug -R SettingsRegistry` → FAIL (does not compile).
- [ ] **Step 3: Implement** in `registry.cpp`; one `std::recursive_mutex` guards the map; handlers and events are invoked **after** releasing the lock (needed by Review Focus 5). Int/Frequency accept JSON integers or integral doubles; Bool only JSON bool; Color is `"#RRGGBB"` string.
- [ ] **Step 4: Run** → PASS (9 tests).
- [ ] **Step 5: Commit** — `feat(engine): settings descriptor registry`

### Task 4: `visibleWhen` expressions

**Files:**
- Create: `engine/zeesdr/settings/visible_when.h/.cpp`
- Test: `engine/tests/test_visible_when.cpp`

**Interfaces:**
- Produces:
  ```cpp
  namespace zeesdr {
  struct VisibleWhenContext { std::function<std::optional<nlohmann::json>(std::string_view ident)> lookup; };
  class VisibleWhen {
   public:
    static std::variant<VisibleWhen, std::string /*parse error*/> parse(std::string_view expr);
    bool evaluate(const VisibleWhenContext& ctx) const;   // unknown identifier → false
    const std::vector<std::string>& identifiers() const;  // for lint
  };
  }
  ```
  Grammar (complete): `expr := or ; or := and ('||' and)* ; and := unary ('&&' unary)* ; unary := '!' unary | cmp ; cmp := atom (('=='|'!=') literal)? ; atom := ident | '(' expr ')' ; ident := [@A-Za-z_][A-Za-z0-9_.]* ; literal := 'str' | number | true | false`. Bare ident is truthy if bool true, non-zero number, or non-empty string. Identifiers starting with `@` are context variables: `@source` (selected source name), `@tier` (`"simple"`/`"advanced"`). Other identifiers are keys of the same owner.

- [ ] **Step 1: Write failing tests**: `Empty` (empty string parses, evaluates true); `Negation` (`!agc` with agc=false → true); `AndOr` (`mode=='WFM' && !stereo || @tier=='advanced'`); `Parens`; `UnknownIdentIsFalse`; `ParseErrors` (`"mode =="`, `"(a"`, `"a &&"` return error strings containing the column number); `IdentifiersListed` (`identifiers()` of `a && (b || @source=='x')` == `{a,b,@source}`).
- [ ] **Step 2: Run** → FAIL.
- [ ] **Step 3: Implement** a recursive-descent parser producing a small AST.
- [ ] **Step 4: Run** → PASS.
- [ ] **Step 5: Commit** — `feat(engine): visibleWhen expression language`

### Task 5: Schema lint

**Files:**
- Create: `engine/zeesdr/settings/lint.h/.cpp`
- Test: `engine/tests/test_lint.cpp`

**Interfaces:**
- Produces: `struct LintError { std::string owner, key, message; }; std::vector<LintError> lintOwner(const std::string& owner, const std::vector<SettingDescriptor>&);`
  Rules: `help.shortText` non-empty; Simple tier → `detail`, `effect`, `whenToChange` non-empty; `visibleWhen` parses; every non-`@` identifier exists as a key in the same owner; `@` identifiers ∈ {`@source`,`@tier`}; Enum has ≥1 option and default is one of them; numeric default within `[min,max]` when `max > min`; keys unique.

- [ ] **Step 1: Write failing tests**, one per rule (`MissingShortHelp`, `SimpleNeedsFullHelp`, `BadExpression`, `UnknownReference`, `UnknownContextVar`, `EnumDefaultNotInOptions`, `DefaultOutOfRange`, `DuplicateKey`) plus `CleanSchemaHasNoErrors`.
- [ ] **Step 2: Run** → FAIL. **Step 3: Implement.** **Step 4: Run** → PASS.
- [ ] **Step 5:** Add `engine/tests/test_module_schemas.cpp` with `TEST(ModuleSchemas, AllLoadedModulesLintClean)` — initialises the engine (Task 8 API; mark `GTEST_SKIP()` until Task 8 lands, then remove the skip in Task 8 Step 5), loads every built module, creates one instance of each, and asserts `lintOwner` is empty for every owner in `settings().owners()`.
- [ ] **Step 6: Commit** — `feat(engine): schema lint`

### Task 6: Cut the GUI out of the core

**Files:**
- Create: `engine/zeesdr/view/vfo_registry.h/.cpp`, `engine/zeesdr/engine.h/.cpp`, `scripts/check-no-imgui.ps1`
- Modify: `engine/core/CMakeLists.txt` (exclude `src/gui/**`, `src/imgui/**`, `backends/**`, `src/core.cpp` GUI path; rename target `sdrpp_core` → `zeesdr_core`, keep an `ALIAS sdrpp_core` so module CMake files don't change), `engine/core/src/signal_path/vfo_manager.h/.cpp`, `engine/core/src/signal_path/sink.h/.cpp` (remove `showVolumeSlider`/`showMenu` ImGui code; volume/mute become registry settings on owner `core` keys `stream.<name>.volume`, `stream.<name>.muted`), `engine/core/src/server.cpp` (excluded from build this phase; server mode returns in Phase 3), `engine/sdrpp_module.cmake`, `engine/CMakeLists.txt`
- Append rows to `docs/upstream-sync.md` for every upstream file touched.

**Interfaces:**
- Produces:
  ```cpp
  namespace zeesdr {
  struct VfoState { std::string name; double offsetHz, bandwidthHz, minBw, maxBw, snapInterval; int reference; /*0=center,1=lower,2=upper*/ bool bandwidthLocked; };
  class VfoRegistry {
   public:
    void add(const VfoState&); void remove(const std::string&);
    void setOffset(const std::string&, double hz);      // fires onChanged
    void setBandwidth(const std::string&, double hz);
    std::vector<VfoState> list() const;
    std::optional<std::string> selected() const; void select(const std::string&);
    Event<std::string> onChanged;                        // name
    double viewCenterHz = 0, viewBandwidthHz = 0;        // replaces gui::waterfall center/bandwidth used by modules
  };
  VfoRegistry& vfos();
  class Engine { public: static int init(const std::filesystem::path& configDir, const std::filesystem::path& modulesDir); static void shutdown(); };
  }
  ```
  `VFOManager::VFO` keeps its public API (modules use it) but writes to `zeesdr::vfos()` instead of `ImGui::WaterfallVFO`. `Engine::init` reproduces `sdrpp_main`'s config defaults/migration and module loading (core.cpp lines 288–359 at the pinned commit) minus everything after `server::main()`; default module list becomes `file_source.dll, rtl_sdr_source.dll, radio.dll, audio_sink.dll`.

- [ ] **Step 1: Write `scripts/check-no-imgui.ps1`** — scans files that CMake compiles for `zeesdr_core` and the four Phase 0 modules (read `build/<preset>/compile_commands.json`; set `CMAKE_EXPORT_COMPILE_COMMANDS ON`) for `#include` of `imgui`, `gui/`, `smgui`, `GLFW`, `GL/`; exits 1 listing offenders.
- [ ] **Step 2: Run it against a configure with only core enabled** → expect FAIL listing `core.cpp`, `vfo_manager.h`, `sink.cpp`, ….
- [ ] **Step 3: Make the cuts** listed under Files. All `OPT_BUILD_*` default OFF except `OPT_BUILD_FILE_SOURCE`, `OPT_BUILD_RTL_SDR_SOURCE`, `OPT_BUILD_RADIO`, `OPT_BUILD_AUDIO_SINK` (these four are ported in Tasks 9–12; until then they may stay OFF so the core builds alone).
- [ ] **Step 4: Verify** — `cmake --build build/windows-x64-debug --target zeesdr_core` succeeds; `scripts/check-no-imgui.ps1` exits 0; `git diff --stat engine/core/src/dsp` is empty.
- [ ] **Step 5: Commit** — `refactor(engine): headless core without ImGui/GLFW`

### Task 7: FFT ring buffer

**Files:**
- Create: `engine/zeesdr/fft/fft_ring.h/.cpp`
- Modify: `engine/zeesdr/engine.cpp` (pass `FftRing` acquire/release as `iqFrontEnd.init` FFT callbacks)
- Test: `engine/tests/test_fft_ring.cpp`

**Interfaces:**
- Produces (layout is ABI — `fft_ring.h` is C-compatible and is also included by the renderer in Phase 1):
  ```c
  #define ZSE_FFT_MAGIC 0x5446465Au   /* 'ZFFT' */
  #define ZSE_FFT_VERSION 1u
  typedef struct zse_fft_slot_header {
    volatile int64_t seq;      /* even = stable, odd = being written (seqlock) */
    uint32_t bins; uint32_t _pad;
    double center_hz; double sample_rate; int64_t timestamp_ns;  /* QPC-based */
  } zse_fft_slot_header;       /* followed by `bins` floats (dBFS) */
  typedef struct zse_fft_ring {
    uint32_t magic, version, slot_count /*32*/, max_bins;
    volatile int64_t write_seq;     /* seq of last completed frame, -1 if none */
    volatile uint32_t generation;   /* bumped when the ring is reallocated */
    uint32_t slot_stride_bytes;     /* header + max_bins*4, 64-byte aligned */
    /* slots follow at offset 64 */
  } zse_fft_ring;
  ```
  C++: `class FftRing { public: void resize(uint32_t maxBins); float* beginWrite(uint32_t bins, double centerHz, double sampleRate); void endWrite(); const zse_fft_ring* header() const; bool read(int64_t seq, std::vector<float>& out, zse_fft_slot_header& hdr) const; };` Old allocations are retired, not freed, until `shutdown` (so a stale reader never touches freed memory — Review Focus 3).

- [ ] **Step 1: Write failing tests**: `WriteThenReadLatest`; `WrapAroundOverwritesOldest` (write 40 frames into 32 slots, `read(seq 0)` returns false, `read(39)` true); `TornReadDetected` (start write without end; `read` of that seq returns false); `ResizeBumpsGeneration` (pointer from before resize still readable memory; `generation` incremented; `max_bins` updated); `ConcurrentReaderWriter` (writer thread 10k frames of constant value k, reader never observes a frame with mixed values).
- [ ] **Step 2: Run** → FAIL. **Step 3: Implement** (release store on `seq`/`write_seq`, acquire loads in reader). **Step 4: Run** → PASS.
- [ ] **Step 5: Commit** — `feat(engine): lock-free FFT ring buffer`

### Task 8: Event bus and the C ABI

**Files:**
- Create: `engine/zeesdr/abi/zeesdr_engine.h`, `engine/zeesdr/abi/engine_abi.cpp`, `engine/zeesdr/events/event_bus.h/.cpp`
- Test: `engine/tests/test_engine_abi.cpp`

**Interfaces:**
- Produces (`zeesdr_engine.h`, all functions `extern "C" __declspec(dllexport)`, UTF-8 strings):
  ```c
  typedef enum { ZSE_OK=0, ZSE_ERR_NOT_INITIALIZED, ZSE_ERR_ALREADY_INITIALIZED, ZSE_ERR_NOT_FOUND,
                 ZSE_ERR_INVALID_ARG, ZSE_ERR_TYPE_MISMATCH, ZSE_ERR_OUT_OF_RANGE, ZSE_ERR_REJECTED,
                 ZSE_ERR_BUFFER_TOO_SMALL, ZSE_ERR_DEVICE, ZSE_ERR_INTERNAL } zse_status;
  typedef enum { ZSE_EVT_SETTING_CHANGED=1, ZSE_EVT_SCHEMA_CHANGED, ZSE_EVT_SOURCE_STARTED, ZSE_EVT_SOURCE_STOPPED,
                 ZSE_EVT_DEVICE_LOST, ZSE_EVT_OVERLOAD, ZSE_EVT_SAMPLE_RATE_CHANGED, ZSE_EVT_VFO_CHANGED,
                 ZSE_EVT_FFT_RING_CHANGED, ZSE_EVT_LOG } zse_event_type;
  typedef void (*zse_event_cb)(zse_event_type type, const char* owner, const char* payload_json, void* user);

  zse_status zse_init(const char* config_dir, const char* modules_dir);
  zse_status zse_shutdown(void);
  const char* zse_last_error(void);                       /* thread-local, valid until next call on this thread */
  zse_status zse_set_event_callback(zse_event_cb cb, void* user);
  /* JSON-returning calls: write into buf; if cap too small return ZSE_ERR_BUFFER_TOO_SMALL and set *needed */
  zse_status zse_list_modules(char* buf, size_t cap, size_t* needed);      /* [{"name","loaded","instances":[..]}] */
  zse_status zse_create_instance(const char* module, const char* instance);
  zse_status zse_delete_instance(const char* instance);
  zse_status zse_list_sources(char* buf, size_t cap, size_t* needed);      /* ["File","RTL-SDR",...] */
  zse_status zse_select_source(const char* name);
  zse_status zse_start(void);
  zse_status zse_stop(void);
  zse_status zse_tune(double hz);
  zse_status zse_list_owners(char* buf, size_t cap, size_t* needed);
  zse_status zse_get_schema(const char* owner, char* buf, size_t cap, size_t* needed);
  zse_status zse_get_value(const char* owner, const char* key, char* buf, size_t cap, size_t* needed);
  zse_status zse_set_value(const char* owner, const char* key, const char* json_value);
  zse_status zse_invoke_action(const char* owner, const char* key);
  zse_status zse_list_vfos(char* buf, size_t cap, size_t* needed);
  zse_status zse_vfo_set_offset(const char* vfo, double hz);
  zse_status zse_vfo_set_bandwidth(const char* vfo, double hz);
  zse_status zse_fft_attach(const zse_fft_ring** out);
  ```
  `EventBus` queues events on a dedicated dispatcher thread and calls the callback from there with no engine locks held (Review Focus 5). `SetResult` maps to `zse_status` 1:1.

- [ ] **Step 1: Write failing tests** (link `zeesdr_core`; `modules_dir` = empty temp dir):
  `InitShutdown` (OK, OK; second init → `ALREADY_INITIALIZED`; call before init → `NOT_INITIALIZED`);
  `InitWithUnicodePath` (config dir `…\tëst_用户\` — init OK, `config.json` exists after shutdown);
  `BufferTooSmallReportsNeeded`;
  `SetValueRoundTripAndEvent` (register a test owner via C++ `settings()`, set via ABI, event received with owner and payload `{"key":"gain","value":12.5}`);
  `CallbackMayCallSetValue` (callback calls `zse_set_value` on another key; completes within 1 s);
  `ErrorsSetLastError` (unknown owner → `NOT_FOUND`, `zse_last_error()` mentions the owner name).
- [ ] **Step 2: Run** → FAIL. **Step 3: Implement.** **Step 4: Run** → PASS.
- [ ] **Step 5:** Remove the `GTEST_SKIP()` from `ModuleSchemas.AllLoadedModulesLintClean` (passes trivially with no modules yet).
- [ ] **Step 6: Commit** — `feat(engine): C ABI and event bus`

### Task 9: Port `file_source`

**Files:**
- Modify: `engine/source_modules/file_source/src/main.cpp` (replace `menuHandler`/ImGui and `gui::waterfall.centerFrequencyLocked` with descriptors + `zeesdr::vfos()`; DSP/worker code unchanged)
- Create: `engine/tests/support/iq_wav.h/.cpp`
- Test: `engine/tests/test_file_source.cpp`

**Interfaces:**
- Consumes: `SettingsRegistry`, `VfoRegistry`, ABI.
- Produces: owner `source.File`, descriptors: `path` (File, simple), `float32` (Bool, advanced). Help text written for beginners (e.g. path: short "A recording of radio signals to play back instead of a live device.").
  `tests/support`: `void writeIqWav(const std::filesystem::path&, const std::vector<std::complex<float>>&, uint32_t sampleRate, bool float32);` `std::vector<std::complex<float>> makeFmTone(uint32_t sr, double toneHz, double deviationHz, double seconds, double carrierOffsetHz);` plus `makeAmTone`, `makeUsbTone` (same params minus deviation). File names must contain `<centerHz>Hz` (file_source parses `[0-9]+Hz`).

- [ ] **Step 1: Write failing tests**: `FileSource.SchemaLintClean`; `FileSource.PlaysFileAndProducesFft` (write 2 s FM tone at 1.024 MS/s, name `test_100000000Hz.wav`; select `File`, set `path`, `zse_start`; within 1 s `fft_ring.write_seq >= 0` and a frame's `center_hz == 100e6`); `FileSource.StartWithMissingFileFails` (`zse_start` returns `ZSE_ERR_DEVICE`, engine still answers `zse_list_sources`).
- [ ] **Step 2: Run** → FAIL. **Step 3: Port.** **Step 4: Run** → PASS; `check-no-imgui.ps1` exits 0.
- [ ] **Step 5: Commit** — `feat(modules): file_source on descriptors`

### Task 10: Port `radio` (all demodulators)

**Files:**
- Modify: `engine/decoder_modules/radio/src/radio_module.h` (ImGui menu → descriptors; `gui::menu.registerEntry` → `settings().registerOwner`), `demodulators/*.h` only where they draw UI (`showMenu` → contribute descriptors via a new `virtual std::vector<SettingDescriptor> describe()` in `demod.h`)
- Create: `engine/tests/support/capture_sink.h/.cpp`, `engine/tests/support/goertzel.h`
- Test: `engine/tests/test_radio_golden.cpp`

**Interfaces:**
- Produces: owner = instance name (default `Radio`). Simple-tier keys: `mode` (Enum WFM, NFM, AM, DSB, USB, CW, LSB, RAW), `bandwidth` (Frequency, Hz), `squelchEnabled`, `squelchLevel` (dB), `volume`. Advanced: `snapInterval`, `deemphasis` (Enum none/50us/75us, `visibleWhen: "mode=='WFM' || mode=='NFM'"`), `stereo` (`mode=='WFM'`), `rds` (`mode=='WFM'`), `lowPass`, `highPass`, `noiseBlankerEnabled`, `noiseBlankerLevel`, `agcAttack`, `agcDecay` (`mode=='AM' || mode=='USB' || mode=='LSB' || mode=='DSB' || mode=='CW'`), `cwTone` (`mode=='CW'`), plus every other option the upstream radio menu exposes at the pinned commit (enumerate them from `radio_module.h` `menuHandler` and each demod's `showMenu`; none may be dropped).
  `capture_sink`: `void registerCaptureSink(); std::vector<float> takeCapturedAudio(const std::string& stream);` (provider name `Capture`, 48 kHz stereo interleaved).
  `goertzel`: `double tonePowerDb(const std::vector<float>& mono, double sr, double hz); double snrDb(const std::vector<float>& mono, double sr, double hz);`

- [ ] **Step 1: Write failing golden tests** (synthetic signals via `iq_wav`, played by `file_source`, routed to `Capture`; skip first 0.5 s):
  `Radio.WfmTone1k` (FM, 75 kHz deviation, tone 1 kHz → dominant tone 1 kHz ±10 Hz, SNR > 30 dB);
  `Radio.NfmTone1k` (5 kHz deviation, bandwidth 12.5 kHz);
  `Radio.AmTone1k`; `Radio.UsbTone1k` (USB carrier, 1 kHz audio offset);
  `Radio.ModeSwitchHidesSettings` (after `set mode=USB`, schema `deemphasis` has `visibleWhen` evaluating false via `VisibleWhen` with mode=USB);
  `Radio.SchemaLintClean`.
- [ ] **Step 2: Run** → FAIL. **Step 3: Port.** **Step 4: Run** → PASS; `git diff --stat engine/core/src/dsp` empty.
- [ ] **Step 5: Commit** — `feat(modules): radio on descriptors with golden-tone tests`

### Task 11: Port `audio_sink`

**Files:**
- Modify: `engine/sink_modules/audio_sink/src/main.cpp`, `engine/sink_modules/audio_sink/CMakeLists.txt` (use vcpkg `rtaudio` via `find_package(RtAudio CONFIG REQUIRED)`)

**Interfaces:**
- Produces: per-stream owner `sink.<stream>.Audio`; keys `device` (Enum, simple, options filled from RtAudio WASAPI enumeration, default = system default device), `sampleRate` (Enum, advanced). Device list changes → `replaceDescriptors` (fires `SCHEMA_CHANGED`).

- [ ] **Step 1: Write failing tests** in `test_engine_abi.cpp`: `AudioSink.SchemaLintClean`; `AudioSink.CreatesWithoutDevice` (on CI runners with no audio device, instance creation succeeds and `device` options contain at least a `"none"` entry).
- [ ] **Step 2: Run** → FAIL. **Step 3: Port.** **Step 4: Run** → PASS.
- [ ] **Step 5: Commit** — `feat(modules): audio_sink on descriptors`

### Task 12: Port `rtl_sdr_source`

**Files:**
- Modify: `engine/source_modules/rtl_sdr_source/src/main.cpp` (27 `SmGui::` calls → descriptors; device open/close and sample worker untouched)
- Test: `engine/tests/test_rtl_sdr.cpp`

**Interfaces:**
- Produces: owner `source.RTL-SDR`. Simple: `device` (Enum of serials, refreshed via action `refresh`), `gainMode` (Enum `auto`/`manual`), `gain` (Float dB, `visibleWhen: "gainMode=='manual'"`, step snaps to device gain table). Advanced: `sampleRate`, `directSampling` (Enum off/I/Q), `ppm`, `biasT`, `offsetTuning`, `rtlAgc`, `tunerAgc` — every option in the upstream menu at the pinned commit. Help text for `biasT` must warn: "Sends power up the antenna cable — only enable for powered antennas/LNAs."
  Emits `ZSE_EVT_DEVICE_LOST` when the read thread ends unexpectedly; emits `ZSE_EVT_OVERLOAD` when >1% of samples in a 100 ms window hit full scale (computed in the existing worker, no DSP changes).

- [ ] **Step 1: Write tests**: `RtlSdrSource.SchemaLintClean`; `RtlSdrSource.StartWithoutDeviceFails` (no dongle attached → `zse_start == ZSE_ERR_DEVICE`, no crash); `RtlSdrSource.LiveReceives` — `GTEST_SKIP()` unless env `ZEESDR_HW_RTLSDR=1`; tunes 100 MHz, expects FFT frames within 2 s.
- [ ] **Step 2: Run** → FAIL. **Step 3: Port.** **Step 4: Run** → PASS (live test skipped).
- [ ] **Step 5 [HW]:** with the dongle plugged in, `set ZEESDR_HW_RTLSDR=1` and run `ctest -R RtlSdrSource.LiveReceives` → PASS. Unplug during the test run of Task 13 Step 4 to confirm `DEVICE_LOST`.
- [ ] **Step 6: Commit** — `feat(modules): rtl_sdr_source on descriptors`

### Task 13: `zeesdr-cli` harness

**Files:**
- Create: `tools/zeesdr-cli/main.cpp`, `tools/zeesdr-cli/CMakeLists.txt` (added from `engine/CMakeLists.txt`)

**Interfaces:**
- Consumes: only `zeesdr_engine.h` (proves the ABI is sufficient).
- CLI: `zeesdr-cli [--source NAME] [--file PATH] [--freq HZ] [--mode MODE] [--bandwidth HZ] [--gain DB|auto] [--seconds N] [--dump-schema] [--set owner.key=json ...]`. Prints events as one line each (`[DEVICE_LOST] source.RTL-SDR {...}`), and once per second the peak dBFS of the latest FFT frame. `--dump-schema` prints `zse_list_owners` + every schema as pretty JSON and exits.

- [ ] **Step 1: Write an integration test** `Cli.DumpSchemaIsValidJson` (runs the built exe with `--dump-schema`, parses stdout as JSON, finds owners `Radio`, `source.File`, `source.RTL-SDR`).
- [ ] **Step 2: Run** → FAIL. **Step 3: Implement.** **Step 4: Run** → PASS.
- [ ] **Step 5 [HW]:** `zeesdr-cli --source RTL-SDR --freq <a strong local FM station in Hz> --mode WFM --bandwidth 200000 --gain auto --seconds 20` → clear audio from speakers; peak dBFS line updates each second. Then `--mode NFM --freq <local NOAA/PMR/ham repeater>` → audible.
- [ ] **Step 6: Commit** — `feat(tools): zeesdr-cli console harness`

### Task 14: WinUI 3 + Direct3D 11 hosting spike (throwaway)

**Files:**
- Create: `spikes/swapchain/` (`SpikeApp` C# WinUI 3 .NET 10 unpackaged project + `spike_render` C++ DLL), `spikes/swapchain/FINDINGS.md`

**Interfaces:**
- `spike_render.dll`: `int sr_attach(void* swapChainPanelNative /*ISwapChainPanelNative**/, int w, int h, float dpiScale); void sr_resize(int w, int h, float dpiScale); void sr_detach(void);` renders a scrolling synthetic waterfall (random noise + 3 drifting carriers) through an `R16_FLOAT` history texture and palette-LUT pixel shader, on its own render thread, presenting with `DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL` and a frame-latency waitable object.

- [ ] **Step 1: Build and run** the spike. Verify and record in `FINDINGS.md`, each as pass/fail with notes: (a) smooth scroll at monitor refresh (check with PresentMon or the in-app frame-time overlay: 99th percentile frame time < 1.5× refresh interval); (b) window resize and DPI change (drag between 100% and 150% monitors) without black flashes or stretching; (c) a WinUI flyout/tooltip drawn over the panel renders correctly (airspace); (d) CPU usage of the render thread < 5% of one core at 1080p; (e) changing the palette LUT recolours the whole history in the next frame.
- [ ] **Step 2:** Any fail is written up with the workaround tried; Phase 1 renderer plan reads `FINDINGS.md` before starting.
- [ ] **Step 3: Commit** — `spike: WinUI 3 SwapChainPanel + D3D11 waterfall hosting (throwaway)`

### Task 15: CI

**Files:**
- Create: `.github/workflows/engine.yml`

- [ ] **Step 1:** Workflow on `push`/`pull_request` to `main`: `windows-2025` runner, MSVC dev env (`ilammy/msvc-dev-cmd@v1`), `lukka/run-vcpkg@v11` with binary caching, configure+build `windows-x64-release`, run `ctest --output-on-failure`, run `scripts/check-no-imgui.ps1`, upload `zeesdr-cli` + DLLs as an artifact. Spike is not built in CI.
- [ ] **Step 2:** Push the branch, confirm the workflow run is green (`gh run watch`).
- [ ] **Step 3: Commit** — `ci: build and test engine on Windows`

---

## Phase 0 exit criteria
- `ctest` green locally and in CI; `check-no-imgui.ps1` clean; `engine/core/src/dsp` unchanged.
- **[HW]** FM broadcast audible via `zeesdr-cli` on the RTL-SDR.
- `spikes/swapchain/FINDINGS.md` complete.
- Tag `v0.0.1-engine`.
