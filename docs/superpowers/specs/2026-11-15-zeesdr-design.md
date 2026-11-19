# ZeeSDR — Design

**Date:** 2026-11-15
**Status:** Draft for approval
**License:** GPLv3 (derived from SDR++ by Alexandre Rouma, GPLv3)

---

## 1. Intent

ZeeSDR is a native Windows software-defined-radio receiver that replaces SDR++.
It keeps SDR++'s complete feature set and proven DSP, and replaces everything
the user *sees and touches*.

**Why it exists (the owner's words, paraphrased):** SDR++ has lots of settings
and areas a beginner has no idea about. A beginner wants **ease of use and
relevance**.

That gives ZeeSDR three product rules that every decision below serves:

1. **Every control explains itself** — what it is, what changing it will do,
   and when you'd want to — in plain language.
2. **Only relevant controls are shown.** A setting that doesn't apply to the
   current device, mode, or task is hidden, not greyed out.
3. **Simple by default, everything available.** A beginner sees ~10 controls.
   Flipping to Advanced reveals the full SDR++-level surface.

And a fourth, from the original request: **the waterfall is the hero.** It
must look dramatically better than SDR++'s and feel fluid.

## 2. Goals, non-goals, anti-goals

### Goals
- Feature parity with SDR++ (sources, sinks, demodulators, decoders, misc
  modules — see §8).
- A beginner can plug in an RTL-SDR and hear FM broadcast within 2 minutes
  of first launch, without reading documentation, including driver setup.
- Every user-facing setting has a short tooltip and a longer explanation.
- A GPU-rendered waterfall/spectrum running smoothly at display refresh rate
  (60–165 Hz) independent of FFT rate.
- Native Windows look and behaviour (Fluent design, Mica, dark/light theme,
  high-DPI, keyboard navigation, screen-reader support).
- Open source, GPLv3.

### Non-goals
- Linux / macOS (SDR++ remains the answer there).
- Transmit support (SDR++ is receive-only; so is ZeeSDR).
- Binary compatibility with SDR++ plugins (DLL modules built against SDR++'s
  ImGui UI will not load).

### Anti-goals (would be failure even if it "works")
- Becoming a feature dump that looks like SDR++ with a new skin.
- Expert workflows becoming *slower* than SDR++ (lost density, missing
  shortcuts, extra clicks).
- Any stutter or lag in tuning, zooming, or the waterfall.
- Diverging so far from upstream SDR++ DSP that bug fixes can't be merged.

## 3. Constraints
- Windows 10 1809 (build 17763)+, Windows 11 primary. x64 first, ARM64 later.
- GPLv3: all ZeeSDR source is published; third-party proprietary drivers
  (SDRplay API) are loaded at runtime, as SDR++ does today.
- Must reuse SDR++'s DSP and source/decoder logic rather than rewrite it.
- **Team:** one developer working with Claude. The plan is strictly sequential;
  nothing assumes parallel workstreams.
- **Test hardware:** RTL-SDR only. Every other device is ported against its
  driver API, checked by compiling and with public IQ recordings where they
  exist, and released labelled *community-tested* until a user confirms it.
- **No code-signing certificate for now.** Releases ship unsigned. Users
  see a SmartScreen warning ("More info → Run anyway"); the download page
  and README show this step with a screenshot. Signing (e.g. Azure Trusted
  Signing) and MSIX are added later without changing the app.

## 4. Approaches considered

| | Approach | Trade-off | Verdict |
|---|---|---|---|
| A | Fork SDR++, keep Dear ImGui, restyle + tooltips + new waterfall | Fastest; all modules work day 1. Never feels native; poor accessibility; each of ~30 modules draws its own panel so beginner-friendliness is per-module patchwork. | Rejected |
| **B** | **SDR++ core as a headless native engine; new WinUI 3 (C#) shell; native Direct3D 11 waterfall; modules *describe* settings, the shell *generates* UI** | Beginner experience is structural and consistent. Cost: describing every module's settings once, and an engine↔UI boundary. | **Chosen by owner** |
| C | Same as B but C++/WinRT for the UI | One language; but WinUI in C++/WinRT is slow to develop and poorly documented. | Rejected |

## 5. Architecture

```
┌──────────────────────────── ZeeSDR.exe (C#, WinUI 3, .NET 10) ──────────────────────────┐
│  Shell: Nav, toolbar, Simple/Advanced, command palette, first-run wizard, settings UI   │
│  SettingsRenderer: builds controls + tooltips from module setting descriptors          │
│  ViewModels (CommunityToolkit.Mvvm)                                                     │
│  ┌───────────────── SwapChainPanel ─────────────────┐                                   │
│  │   zeesdr_render.dll (C++20, Direct3D 11)        │◄── reads FFT frames directly       │
│  │   spectrum + waterfall + overlays               │     from shared ring buffer        │
│  └──────────────────────────────────────────────────┘                                   │
└──────────────┬──────────────────────────────────────────────────────────────────────────┘
               │ C ABI (P/Invoke, source-generated via LibraryImport)
┌──────────────▼──────────── zeesdr_core.dll (C++20, forked SDR++ core) ──────────────────┐
│ signal path · DSP (dsp/) · VFO manager · module manager · config (JSON)                 │
│ modules: sources / sinks / radio / decoders / misc  — no ImGui                          │
│ Setting descriptor registry · event bus · FFT ring buffer                               │
└─────────────────────────────────────────────────────────────────────────────────────────┘
```

### 5.1 Engine (`engine/`, C++20, CMake, vcpkg)
- Fork of SDR++ `core/` + `source_modules/`, `sink_modules/`,
  `decoder_modules/`, `misc_modules/`.
- **Remove ImGui and GLFW** from the core. Every `menuHandler` / `ImGui::*`
  call in modules is replaced by setting descriptors (§6) and actions.
- `dsp/` is kept as close to upstream as possible (minimal diff) so upstream
  fixes can be merged. Keep upstream as a git remote; document the merge
  procedure in `docs/upstream-sync.md`.
- Modules stay as separately-built DLLs loaded by the module manager (as in
  SDR++), so third parties can still write modules against the new API.
- *(Builder's call)* **Module API = C++ headers, as SDR++ does today**, versioned
  per ZeeSDR release and built with the same MSVC toolset. No stable C ABI
  for modules in v1.
- *(Builder's call)* **Ports keep upstream's file layout.** Each module's
  ImGui `menuHandler` is replaced by a `describeSettings()` + `onSettingChanged()`
  adapter in the same file. Signal-processing parts of the module stay
  untouched, so upstream fixes to source/decoder modules still merge.

### 5.1a SDR++ interoperability *(builder's call)*
- **ZeeSDR → stock SDR++ server: supported** (Phase 2). SDR++ servers send
  their settings panel as serialised ImGui commands (SmGui). ZeeSDR
  translates the SmGui subset (combo, slider, checkbox, button, input,
  text) into generated descriptors. Those settings get only a generic
  `help.short` ("Setting provided by the remote server").
- **Stock SDR++ client → `zeesdr-server`: supported** (Phase 3). The server
  emits SmGui generated from descriptors, so existing SDR++ users can
  connect without changes.
- No new ZeeSDR-only network protocol in v1.
- Dependencies (via vcpkg): FFTW3f, VOLK, zstd, RtAudio (WASAPI backend),
  libusb, librtlsdr, libairspy, libairspyhf, libhackrf, LimeSuite, libiio /
  libad9361, libbladeRF, UHD; SDRplay API loaded dynamically.
- Exposes a C ABI (`engine/zeesdr/abi/zeesdr_engine.h`, prefix `zse_`):
  - lifecycle: `zse_init(const char* config_dir, const char* modules_dir)`, `zse_shutdown()`
  - modules: list, instantiate, delete, enable/disable an instance (`zse_enable_instance`, `ZSE_EVT_MODULES_CHANGED`)
  - sources: enumerate devices, select, start/stop, tune, centre-frequency and running-state getters
  - VFOs: VFOs come from module instances (a radio instance creates its own; create/delete an instance to add or
    remove one); list, set offset/bandwidth, snap, tune a VFO to an absolute frequency (`zse_tune_vfo`). The
    demodulation mode is a radio setting (`mode`), not a VFO property
  - view: renderer zoom window (`zse_set_view`, `zse_get_view`, `ZSE_EVT_VIEW_CHANGED`)
  - settings: `zse_get_schema(moduleId) -> JSON`, `zse_get_value`,
    `zse_set_value(moduleId, settingId, jsonValue)`, `zse_invoke_action`
  - events: register one callback receiving `{type, moduleId, payload JSON}`
    (device lost, setting changed, schema changed, overload detected, …)
    Also `ZSE_EVT_VISIBILITY_CHANGED` (`visibleWhen` is evaluated by the engine), log lines and telemetry.
  - telemetry: `zse_get_telemetry(owner)` snapshot plus `ZSE_EVT_TELEMETRY` (§6.3)
  - the library that exports it is `zeesdr_core.dll`
  - FFT: `zse_fft_attach()` returns a handle to the shared ring buffer
  - custom views: pull frames for constellation/image/video views (§6.3)
- All callbacks are marshalled to the UI thread by the C# side; the engine
  never blocks on the UI.

### 5.2 Renderer (`render/`, C++20, Direct3D 11)
- A separate native DLL so FFT frames never cross into managed code.
- Hosted in a WinUI `SwapChainPanel` via `ISwapChainPanelNative`; C# passes
  the panel pointer and forwards input (pointer, wheel, keyboard, touchpad
  pinch) and view state (zoom, VFOs, bookmarks, theme).
- Details in §7.

### 5.3 Shell (`app/`, C# .NET 10 LTS, Windows App SDK / WinUI 3)
- MVVM with CommunityToolkit.Mvvm. P/Invoke via `LibraryImport`.
- Main window layout:

```
┌─[≡] ZeeSDR ─ [▶ Start] [RTL-SDR v4 ▾] ── 100.300 000 MHz ── [WFM ▾] ─ [Simple|Advanced] ─ ⌕ ─┐
│ ┌─Side panel─────┐ ┌──────────────────────── Spectrum ─────────────────────────────────────┐ │
│ │ ▸ Radio        │ │   ╱╲        ▁▂▅█▅▂▁   ←VFO chip "WFM · 100.3 · 200k"                 │ │
│ │ ▸ Source       │ ├──────────────────────── Waterfall ────────────────────────────────────┤ │
│ │ ▸ Display      │ │ ░░▒▒▓▓██▓▓▒▒░░    [band-plan strip]  [bookmark chips]               │ │
│ │ ▸ Recorder     │ │ ░░▒▒▓▓██▓▓▒▒░░                                                       │ │
│ │ ▸ Bookmarks    │ │                                                                      │ │
│ │ + Add tool     │ │                                                                      │ │
│ └────────────────┘ └──────────────────────────────────────────────────────────────────────┘ │
│ ▁ Status: signal −42 dB · SNR 31 dB · CPU 6% · "Tip: scroll on the waterfall to zoom"  ▁▁▁ │
└───────────────────────────────────────────────────────────────────────────────────────────┘
```
- Side panel sections are generated from module schemas; panels are
  collapsible, reorderable, and can be detached into floating windows.
- Command palette (Ctrl+K): every setting, action, bookmark, and band is
  searchable ("gain", "airband", "record").
- Config in `%APPDATA%\ZeeSDR\`; one-click **Import from SDR++** (config,
  bookmarks/frequency manager lists, band plans).

## 6. Settings as data — the core of the beginner experience

### 6.1 Setting descriptor
Every module registers its user-facing settings with the engine instead of
drawing UI:

```json
{
  "id": "rtl_sdr.gain",
  "group": "Signal level",
  "label": "Gain",
  "type": "float",            // bool | int | float | enum | frequency | string | file | action | color
  "unit": "dB",
  "range": { "min": 0, "max": 49.6, "step": "device" },
  "default": 30,
  "tier": "simple",           // simple | advanced
  "visibleWhen": "!rtl_sdr.agc",
  "help": {
    "short": "How much the radio amplifies incoming signals.",
    "detail": "Raises weak signals above the noise. Too much makes strong stations overload the receiver, which shows up as fake copies of signals across the waterfall.",
    "effect": "Higher: weak signals appear, background gets brighter. Too high: ghost signals and distortion.",
    "whenToChange": "Turn up if signals are faint; turn down if you see the same station in several places."
  },
  "related": ["display.autoLevels"]
}
```

- `visibleWhen` is a small boolean expression over other setting values,
  current source type, current demod mode, and app tier. Hidden means
  removed from the layout, not disabled.
- `help.short` is required (build fails without it, enforced by a test that
  walks every module's schema). `detail`, `effect`, `whenToChange` are
  required for `simple`-tier settings and strongly encouraged otherwise.
- Help strings live in resource files (`.resw`) keyed by setting id so they
  can be localised; the engine ships English defaults.

### 6.2 How help is shown
- **Hover tooltip** (≈400 ms): `label` + `help.short` + current value
  meaning (e.g. "Bandwidth 12.5 kHz — narrow, good for walkie-talkies").
- **ⓘ button / F1** on any control: flyout with `detail`, `effect`,
  `whenToChange`, and a tiny animated illustration where it helps
  (e.g. bandwidth narrowing on a mini waterfall).
- **First-use TeachingTips** for ~6 core concepts (tuning, VFO, zoom, gain,
  mode, bandwidth); dismissible, never repeated; "Reset tips" in settings.
- **Live coaching** in the status bar driven by engine events:
  overload detected → "Signal is clipping — try lowering Gain"; no audio
  above squelch → "Squelch is muting everything — lower it"; nothing
  received for 30 s after start → device/antenna checklist.

### 6.3 Custom views
Some modules need more than controls. The shell knows a fixed set of view
types the engine can feed: `constellation`, `image` (weather-sat / SSTV
line-by-line), `video` (ATV), `table` (scanner hits, pager messages,
frequency lists), `log` (text), `meter`. Modules declare which they use;
the shell renders them. No module draws its own UI.

Telemetry (Phase 1a) is the generic read-only channel behind `meter` views: modules publish
live values (signal level, SNR, squelch state, RDS text, overload fraction) as `readOnly`
setting descriptors, `ZSE_EVT_TELEMETRY` carries every change (throttled) and
`zse_get_telemetry` returns the current snapshot; an unavailable value (for example after the source stops) is sent as `null` in the event and left
out of the snapshot. `signalDbfs` and `snrDb` are reserved
engine keys of each VFO.

### 6.4 Simple vs Advanced
- **Simple:** source picker, start/stop, frequency, "What are you listening
  to?" preset, mode, volume, squelch, gain (or auto), bandwidth, bookmarks,
  record. Display settings collapsed to a palette picker + auto-levels.
- **Advanced:** every descriptor, plus multiple VFOs, FFT size/window/rate,
  decimation, IQ correction, DC blocking, rigctl, scanner tuning, etc.
- A user can **pin** any advanced setting into Simple view.

### 6.5 Task presets ("What are you listening to?")
Shown in the first-run wizard and on the toolbar. Each preset sets
frequency range, mode, bandwidth, step, de-emphasis, RDS decoding
(optional `"rds": true|false`; FM broadcast turns it on so the toolbar
shows the station name), and loads a band-plan overlay:
FM broadcast · Airband (AM) · Marine VHF · Ham 2m/70cm · HF Ham SSB ·
Shortwave broadcast · PMR446/FRS · NOAA/Meteor weather satellites ·
Pagers · ADS-B (info only, with pointer to dedicated tools) · Custom.
Preset definitions are JSON in `presets/` so they can be added without code.
Security note (Phase 0 review): a preset, and any future preset import, must never
carry `File` settings (e.g. the file source path) or the config keys `modules` /
`modulesDirectory`, so a shared preset cannot open arbitrary files or load DLLs.
Decision (Phase 1a): `File` settings accept UNC paths when the user picks them; presets and imports
still never carry `File` settings.

### 6.6 First-run wizard
1. Detect devices. If an RTL-SDR is present without a WinUSB driver,
   offer **one-click driver install** (bundled libwdi, elevated helper),
   replacing the Zadig step that trips up most beginners.
2. Choose a task preset (or "Just explore").
3. Start. A TeachingTip points at the waterfall: "Click a bright line to
   tune to it."

## 7. The waterfall (hero feature)

### 7.1 Rendering model
- FFT frames (float dB, up to 524,288 bins, the largest FFT size the engine offers) arrive via
  the shared ring buffer.
- Waterfall history is stored as **raw dB values** in an `R16_FLOAT`
  ring-buffer texture (height = history rows, default 2048). Colouring
  happens in the pixel shader. Consequence: changing palette, min/max or
  contrast **instantly recolours the entire history** — SDR++ bakes colours
  into pixels and can't do this.
- Per-frame GPU min/max/decimation (compute shader) when bins > pixels,
  with selectable peak / average reduction so narrow signals don't vanish
  when zoomed out.
- Scrolling is a texture-offset uniform, so the waterfall scrolls at display
  refresh with sub-row interpolation, independent of FFT rate.
- As built (Phase 1b): Direct3D 11 limits a texture to 16384 columns, so history rows are capped at 16384
  columns. Wider FFTs are reduced at ingest (peak or average), and a horizontal reduction pyramid built per
  inserted row keeps peak reduction exact at any zoom. After a reduction-mode change, FFTs above 16384 bins are
  exact only for rows ingested afterwards.
- Target: ≤2 ms GPU per frame at 4K on integrated graphics (Intel Xe).

### 7.2 Visual design
- **Palettes:** perceptually-uniform defaults — *Aurora* (default; as built a 6-stop ramp: night `#0B1020`
  → deep `#141B33` (0.2) → cyan `#22D3EE` → violet `#8B5CF6` → pink `#F472B6` → warm white `#FFF7ED`), *Ember*,
  *Ocean*, *Viridis*, *Turbo*, *Grayscale*, and a colour-blind-safe palette.
  Palettes are 1D LUT textures; users can import `.json` palettes and SDR++
  colormaps.
- **Auto levels:** noise floor tracked per-frame (20th percentile) and peak
  (99.5th), smoothed; floor sits at the palette's dark end so the waterfall
  "just looks right" without touching min/max. Manual override in Advanced.
- **Spectrum line:** anti-aliased line with soft glow, gradient-filled area
  beneath (palette-coloured by level), peak-hold trace with slow decay,
  optional averaging and **phosphor persistence** mode (density heatmap of
  recent traces).
- **Bloom:** optional subtle glow around strong signals (toggle; off on
  battery).
- **Depth:** faint horizontal time ticks with timestamps at the left edge;
  gentle vignette at the bottom.

### 7.3 Interaction
- Wheel zooms **around the cursor**; drag pans with inertia; precision
  touchpad pinch-zoom and two-finger pan; animated (spring-eased) zoom and
  tune transitions (~180 ms). Double-click to tune; click-drag VFO edges to
  change bandwidth.
- **Hover crosshair:** frequency, level (dB), and "x seconds ago" for the
  row under the cursor.
- **VFO overlay:** translucent frosted band spanning spectrum + waterfall,
  bandwidth handles, and a chip ("WFM · 100.300 MHz · 200 kHz"). Multiple
  VFOs get distinct accent colours.
- **Bookmark chips** (from frequency manager) and a coloured **band-plan
  strip** above the waterfall; hovering a band shows "2 m amateur band —
  hams use FM here, try NFM 12.5 kHz" with a one-click "Tune here".
- Spectrum/waterfall split draggable; spectrum can be hidden.
- **Snapshot:** export the visible waterfall as PNG with frequency/time
  axes burned in.

### 7.4 Later (Phase 5)
- **Signal detection:** outline detected carriers; hover shows estimated
  bandwidth and a guessed mode ("likely NFM voice").
- **3D terrain view:** waterfall rendered as a height-field you can tilt.

## 8. Feature parity with SDR++

Phase numbers refer to §9.

| Area | SDR++ feature | ZeeSDR | Phase |
|---|---|---|---|
| Sources | RTL-SDR, rtl_tcp, file source | ✓ | 1 |
| | Airspy, Airspy HF+, HackRF, SDRplay, LimeSDR, PlutoSDR, BladeRF, USRP | ✓ | 2 |
| | SpyServer, SDR++ server, network (TCP/UDP IQ), Hermes, RFspace, Perseus, Spectran HTTP, audio-in source, other upstream sources present at fork time | ✓ | 2 |
| Sinks | Audio (RtAudio/WASAPI), network sink | ✓ | 1 / 3 |
| Radio | WFM (stereo, RDS), NFM, AM, DSB, USB, LSB, CW, RAW; squelch, noise blanker, AGC, de-emphasis, high/low-pass, snap, bandwidth | ✓ | 1 |
| Core | Multiple VFOs, FFT size/window/rate, averaging, DC block, IQ correction, invert IQ, decimation, offset tuning | ✓ | 1 (single VFO) / 3 (multi) |
| Misc | Recorder (audio + baseband, WAV), frequency manager, scanner, rigctl server, rigctl client, IQ exporter, band plans, Discord presence, scheduler (if present upstream) | ✓ | 3 |
| Server | Headless server mode (`--server`) | ✓ (`zeesdr-server.exe`, engine only) | 3 |
| Decoders | Meteor LRPT, M17, pager (POCSAG/FLEX), weather-sat, VOR, ATV, Falcon 9, KG-SSTV, others present upstream | ✓ | 4 |
| UI | Themes, layout, keyboard shortcuts | Replaced by Fluent shell, Simple/Advanced, command palette | 1 |

The fork baseline is the latest SDR++ nightly at project start; the module
list is re-audited against upstream at the start of Phases 2–4.

## 9. Phases

0. **Headless engine.** Fork, strip ImGui/GLFW from core, build core + radio
   + RTL-SDR + file source headless; C ABI; console test harness that tunes
   and plays audio.
1. **MVP.** Shell, renderer (full §7.1–7.3), descriptor system and
   SettingsRenderer, help/tooltips/TeachingTips/coaching, Simple/Advanced,
   task presets, first-run wizard with driver install, rtl_tcp, audio sink,
   single VFO, SDR++ config import, unsigned installer (Inno Setup
   `setup.exe`, includes the driver helper) + portable zip.
2. **All sources.** Port every source module to descriptors. RTL-SDR
   family verified on hardware; others released as *community-tested*.
3. **Tools.** Multiple VFOs, recorder, frequency manager, scanner, rigctl,
   IQ exporter, network sink, server mode, band plans, Discord.
4. **Decoders** with custom views.
5. **Polish.** Signal detection, 3D view, localisation, accessibility audit
   (Narrator, high contrast), ARM64, code signing + MSIX, winget/Store listing.

Each phase ends with a release.

## 10. Brand

- **Name:** ZeeSDR.
- **Mark:** a "Z" whose top stroke is a spectrum trace with a single peak,
  whose diagonal is a cascading waterfall gradient, and whose bottom stroke
  is the baseline — the logo *is* a spectrum over a waterfall.
- **Palette:** Night `#0B1020` (background), Deep `#141B33`, Signal cyan
  `#22D3EE`, Violet `#8B5CF6`, Magenta `#F472B6`, Warm white `#FFF7ED`.
  The *Aurora* waterfall palette uses the same ramp, so app and data feel
  like one thing.
- **Type:** Segoe UI Variable (UI), Cascadia Mono (frequencies, numbers).
- **Deliverables:** app icon (SVG master + ICO 16–256 px + MSIX tile set),
  wordmark (horizontal + stacked, light & dark), splash screen,
  small-size simplified glyph for 16/24 px.
- Credit line in About: "Built on SDR++ by Alexandre Rouma and contributors."

## 11. Repository layout

```
ZeeSDR/
  engine/            C++ engine (forked SDR++ core + modules), CMake
  render/            C++ D3D11 renderer DLL
  app/               C# WinUI 3 shell (ZeeSDR.sln)
  presets/           task presets (JSON)
  palettes/          waterfall palettes (JSON)
  assets/brand/      logo, icons, wordmarks (SVG masters + exports)
  installer/         Inno Setup + zip packaging (MSIX later), driver helper
  docs/              design, upstream-sync, contributor guide
  .github/workflows/ CI: build engine, render, app; run tests; package
```

## 12. Testing
- Engine: unit tests for C ABI and descriptor registry; golden-file DSP
  tests using recorded IQ files (FM broadcast, airband, SSB) so the
  RTL-SDR-less CI can verify demod output.
- Schema lint test: every setting has `help.short`; simple-tier settings
  have full help; every `visibleWhen` parses and references real ids.
- Renderer: offscreen render of fixed FFT data compared to reference PNGs
  (tolerance-based); frame-time benchmark in CI.
- Shell: ViewModel unit tests; UI smoke test with WinAppDriver/FlaUI that
  launches with the file source and checks tuning updates the display.

## 13. Risks
- **Scale of module porting** (~30+ modules with ImGui panels): mitigated
  by phasing and by making the descriptor API pleasant; each port is
  mechanical.
- **Upstream drift:** keep `dsp/` untouched where possible; quarterly
  upstream merges.
- **WinUI 3 + SwapChainPanel quirks** (airspace, DPI, resize): prototype in
  Phase 0 before committing.
- **Driver install elevation** on locked-down PCs: fall back to guided
  Zadig instructions.

## 14. Left to the builder
- Exact shader techniques, texture formats beyond §7.1, and frame pacing.
- Internal engine threading beyond "engine never blocks on UI".
- Exact `visibleWhen` grammar (keep it tiny).
- Visual polish details within the brand palette and Fluent guidelines.
- Choice of test frameworks.
