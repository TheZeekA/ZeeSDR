<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# ZeeSDR Phase 1b: D3D11 Waterfall Renderer Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Ship `zeesdr_render.dll`, a Direct3D 11 spectrum and waterfall renderer with a C ABI. It covers everything in spec §7.1–7.3 and is hosted in an HWND now, in a WinUI `SwapChainPanel` in 1c, and offscreen in tests. A Win32 demo (`zeesdr-waterfall-demo`) lets the owner see the waterfall on the RTL-SDR before the shell exists.

**Architecture:** A new top-level `render/` CMake project. It has three layers. `src/core/` holds pure C++ with no D3D: view maths, motion, layout, VFO geometry, ticks and formatting, auto-levels, palettes, JSON input, the FFT ring reader and the interaction state machine. All of it is unit-tested. `src/gpu/` holds the D3D11/D2D/WIC code: device, targets, history ring, passes, text, snapshot and timing. It is tested offscreen on WARP against reference PNGs. `src/abi/` holds the `zsr_*` C exports. The renderer is passive about the engine. The host attaches the FFT ring, passes the `zse_fft_ring*`, and forwards engine events as JSON or plain values. The renderer runs its own render thread, computes all interaction locally, and reports requests (view, tune, VFO offset/bandwidth, split, cursor, device lost) through one callback. The host decides what to do and calls `zse_*`.

**Tech Stack:** C++20 (MSVC, VS Build Tools 2022), CMake ≥ 3.28 + Ninja, vcpkg manifest mode (adds `nlohmann-json` only), Direct3D 11 (feature level 11_0, SM 5.0), DXGI 1.3+, Direct2D 1.1 + DirectWrite, WIC, HLSL compiled by `fxc.exe` from the Windows SDK into embedded headers, GoogleTest.

**Spec:** `docs/superpowers/specs/2026-11-15-zeesdr-design.md`. Binding: §5.2, §7.1–7.3, §10 (brand palette), §11 (layout), §12 (renderer testing). Inputs: `docs/superpowers/phase1a-handoff.md` ("Notes for later phases → 1b"), `engine/zeesdr/abi/zeesdr_engine.h`, `engine/zeesdr/fft/fft_ring.h`, `spikes/swapchain/FINDINGS.md` (R1–R8, pitfalls 1–11).

**Pre-flight rulings applied:** R1, R2, R3, R4, R5, R6, R7, R8, R9, R10, R11, R12, R13, R14, R15, R16, R17, R18, R19, R20, R21, R22, R23, R24, R25, R26, R27, R28, R29, R30, R31, R32, R33, R34, R35, R36, R37, R38, R39 (all 39 accepted; scan: `.superpowers/sdd/2026-11-16-phase1b-renderer/preflight.md`). Each fix is written into the affected task's own text.

## Global Constraints

- Every new source file starts with `// SPDX-License-Identifier: GPL-3.0-or-later` (`/* */` in C and HLSL, `#` in CMake/PowerShell/YAML, `<!-- -->` in Markdown). JSON data files can't carry comments. Their licence is the repository's.
- Windows 10 1809 (build 17763)+, x64. D3D feature level **11_0** minimum, shader model **5.0**. Use only `ID3D11Device`/`ID3D11DeviceContext` (no 11.1+ features needed), DXGI `IDXGIFactory2` and `IDXGISwapChain2`.
- HLSL is compiled **at build time by fxc** (`/O3 /WX`) into `const BYTE g_<name>[]` headers. There is no runtime shader compilation, and `zeesdr_render.dll` never imports `d3dcompiler_47.dll` (checked by a test).
- Allowed link libraries: `d3d11 dxgi d2d1 dwrite windowscodecs ole32 dwmapi user32 avrt`, plus `nlohmann_json::nlohmann_json` (header-only). Any other new dependency is out of scope.
- `zeesdr_render.dll` must not import `zeesdr_core.dll`. It reads only the C layout of `fft_ring.h` and gets it through `$<COMPILE_ONLY:zeesdr::abi>`, which brings `ZSE_FFT_RING_NO_CXX` and the include directory without linking. A test checks this.
- `render/include/zeesdr_render.h` compiles as C11 and has no C++ types, no `bool` and no enums in structs (use `int32_t`). All structs are blittable and start with `uint32_t struct_size`. Strings are UTF-8 and NUL-terminated. JSON and string results use the engine's `(buf, cap, needed)` convention. `zsr_last_error` is thread-local and engine-owned, exactly like `zse_last_error`.
- The engine is not modified, except for adding `"nlohmann-json"` to `engine/vcpkg.json`. `zse_abi_version()` stays 2, and every engine test stays green.
- Brand colours (§10), exact: Night `#0B1020`, Deep `#141B33`, Signal cyan `#22D3EE`, Violet `#8B5CF6`, Magenta `#F472B6`, Warm white `#FFF7ED`. The renderer clears to Night.
- Fonts (§10): Segoe UI Variable (labels; its DirectWrite family name is `Segoe UI Variable Text`) and Cascadia Mono (frequencies and numbers). If Cascadia Mono is not installed, fall back to Consolas, and if Segoe UI Variable is missing, fall back to Segoe UI.
- Frequencies are doubles in Hz everywhere on the CPU. A VFO `offsetHz` is the **reference-point** offset (`reference` 0 = lower, 1 = centre, 2 = upper) from the centre frequency, as `zse_list_vfos` documents. FFT bin `i` of `bins` covers `[centre - span/2 + i*span/bins, centre - span/2 + (i+1)*span/bins)`, where `span` is the slot's `sample_rate` (the effective sample rate). This matches `engine/zeesdr/telemetry/signal_meter.h`.
- Pointer coordinates and sizes crossing the ABI are **physical pixels**, relative to the target's top-left. UI metrics in this plan are in DIP and multiplied by `dpi_scale`.
- **Every CTest test has a TIMEOUT.** gtest executables are registered only through `zsr_add_gtest()` (default 120 s, `DISCOVERY_TIMEOUT 60`, `DISCOVERY_MODE PRE_TEST`). Every plain `add_test` is followed by `set_tests_properties(... TIMEOUT n)`. Every test *executable* links `render/tests/support/no_crash_dialogs.cpp` (a copy of the engine's). `cmake -P` script tests are exempt.
- Any task may edit `render/CMakeLists.txt` and `render/tests/CMakeLists.txt` to register its own sources, shaders and tests, even when its Files list doesn't repeat them.
- ctest regexes in this plan are anchored (`-R "^(View|Spring)\."`), because unanchored ones also select engine tests such as `View.SetGetAndEngineMoveEmitsViewChanged` and `Abi.InTree*`.
- A test named in this plan without listed assertions still needs at least one assertion that fails if the named behaviour is removed. The task reviewer checks this.
- Compute shaders never read a typed UAV whose format isn't R32_FLOAT/R32_UINT/R32_SINT (FL 11_0 guarantees typed UAV loads only for those). Accumulators are R32 or structured buffers, and pyramid levels are read through SRVs only.
- Pixel tests and goldens use the `Offscreen` helper's defaults: `drawText = false` and display `features = 0`. Each test turns on only the features it exercises. Goldens compare only their own layout rect (waterfall goldens `layout.waterfall`, spectrum goldens `layout.spectrum`, overlay goldens the whole frame). A task that changes an existing golden must name it in its commit message and inspect the new PNG with the Read tool.
- Tests never need a GPU. Test devices are created on **WARP** unless `ZSR_TEST_ADAPTER` is set (`warp` is the default, `default` picks the hardware default, and an integer picks a DXGI adapter index). Hardware steps are marked **[HW]** and batched for the owner.
- Render code builds with `/W4 /WX /permissive- /utf-8 /EHsc` and defines `UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN`.
- Dev environment: Windows 11, VS Build Tools 2022, PowerShell 5.1, vcpkg at `C:\dev\vcpkg`, no Python. Build and test from a shell that has run `. scripts/devshell.ps1`: `cmake --preset all-x64-debug`, then `cmake --build build/all-x64-debug`, then `ctest --test-dir build/all-x64-debug --output-on-failure -R <regex>`.
- One developer with Claude: the tasks are strictly sequential.

## Review Focus

1. **FFT size change while streaming.** The user changes the FFT size from 65536 to 262144 to 1024. The engine only grows the ring: 65536 → 262144 reallocates it (`FFT_RING_CHANGED`, frame numbers continue), and 262144 → 1024 changes `bins` inside the same ring. The renderer must clear the history on either, never read from the retired ring once the host has re-attached, never count the renumbering as dropped frames, and never write past the history width. Tests: Task 5 `RingReader.GenerationChangeDetected`, `RingReader.ReattachAfterReallocationCountsNoDrops`, Task 7 `History.BinCountChangeResetsHistory`, `History.BinCountChangeWithoutReallocation`.
2. **GPU device lost** (driver update, TDR, laptop dock or undock). The callback gets `ZSR_REQ_DEVICE_LOST`, and `zsr_recover` restores rendering. There must be no crash and no render thread spinning on a dead device. Test: Task 6 `Device.SimulatedLossRecovers`.
3. **Host re-entering the renderer from its callback.** A C# handler calls `zsr_set_view` synchronously, or tries to destroy, resize or snapshot. Re-entry must not deadlock, and destroy, resize or snapshot from inside the callback returns `ZSR_ERR_STATE`. Tests: Task 6 `Abi.DestroyFromCallbackIsStateError`, Task 12 `AbiInput.CallbackReentryDoesNotDeadlock`, Task 13 `Snapshot.FromCallbackIsStateError`.
4. **Hostile or malformed JSON** in a palette import, band plan or bookmark list: a 2 MB file, nesting 10,000 deep, `NaN`, invalid UTF-8, a single colour stop. The call returns `ZSR_ERR_PARSE` with a message, the previous state is unchanged, and there is no crash or stack overflow. Tests: Task 4 `Palette.RejectsHostileInput`, Task 5 `HostData.RejectsHostileInput`, Task 8 `Levels.RejectedDisplayLeavesStateUnchanged`.
5. **Minimised, zero-size or giant window** (0×0 while minimised, 20,000 px wide across monitors). `ResizeBuffers` must not fail, rendering pauses at 0×0, and every texture is clamped to 16384. Tests: Task 6 `Target.ZeroSizePausesRendering`, `Target.OversizeClamped`.

## Planner's calls (decisions made without asking; cost if wrong in brackets)

- **P1 Build:** the primary build is a **repo-root superbuild** (`CMakeLists.txt` + `CMakePresets.json`, presets `all-x64-debug`/`all-x64-release`). It adds `engine/` and then `render/`, and render uses the in-tree `zeesdr::abi`. Reason: the demo needs the engine's module DLLs and `zeesdr_test_support`, a single `ctest` covers engine and render, and engine edits are picked up without an install step. `render/` also configures **standalone** against an installed `ZeeSDREngine 0.1` package (`render/CMakePresets.json`, its own `render/vcpkg.json`). CI builds that path as the contract test for 1c/1e consumers. The demo is skipped in standalone builds. [Two manifests to keep in sync, gtest + nlohmann-json only.]
- **P2 vcpkg:** the superbuild uses `VCPKG_MANIFEST_DIR=${sourceDir}/engine`, so `engine/vcpkg.json` gains `nlohmann-json`. Reason: it is the JSON library the engine already uses (vendored in sdrpp), it is header-only and MIT-licensed, and it parses palettes, band plans, bookmarks, VFO JSON and, in the demo, engine events. [An engine manifest entry the engine itself does not use.]
- **P3 Text:** text uses **DirectWrite through Direct2D 1.1 interop on the same D3D11 device** (`D3D11_CREATE_DEVICE_BGRA_SUPPORT`, D2D bitmap targets on the DXGI surfaces), not a glyph atlas. Reasons: native Segoe UI Variable/Cascadia Mono quality with grayscale anti-aliasing at any DPI, font fallback and complex scripts for Phase 5 localisation, and rounded and frosted cards drawn without extra geometry code. The cost is a few hundred µs of CPU per frame for about 50 cached `IDWriteTextLayout`s. WARP supports D2D, so tests cover it. [A move to an atlas if a profile shows D2D over budget.]
- **P4 History width is capped at 16384 columns.** D3D11 caps Texture2D width at 16384, and 524,288 × 2048 × 2 B would be 2 GiB, so §7.1 is not literally possible. History rows hold the full band. When bins ≤ 16384 they are stored as-is. When there are more, a compute shader reduces them to 16384 columns (peak or average). The spectrum line always uses the full-resolution latest frame. [Waterfall detail loss only when zoomed in more than 32× on FFTs above 16384 bins.]
- **P5 Zoomed-out waterfall decimation** uses a **horizontal reduction pyramid**. It is built per inserted row by a compute shader with the selected reduction (peak = max, average = mean of dB). When the mode changes, levels ≥ 1 are rebuilt in full. The pixel shader picks the level from columns-per-pixel. This keeps peak reduction exact at any zoom for about 2× the base texture memory (128 MiB at 16384 × 2048). For FFTs above 16384 bins, level 0 was already reduced at ingest with the mode active then, so after a mode change only rows ingested afterwards are exact (R29, accepted and documented in the handoff).
- **P6 History rows** = max(2048, waterfall height in physical px rounded up to a multiple of 256), capped at 4096. One history row is one physical pixel row. Reallocating clears the history (spike R6).
- **P7 Retunes:** each history row keeps its own centre and span (CPU doubles, uploaded as float offsets relative to the current centre). Rows recorded before a retune stay at their true frequencies instead of shifting with the new centre, as they would in SDR++.
- **P7a Display centre and band span (R10):** the x mapping, `clampView` and VFO offsets use the host-set centre (`zsr_set_center_frequency`) and band span (`zsr_set_sample_rate`) once each has been set. Before that they fall back to the latest ingested frame's `center_hz`/`sample_rate`. Each history row is always placed from its own frame values (P7).
- **P8 Scrolling:** `head` is the index of the **newest written** row (invalid while the history is empty). With `p = clamp((now - lastRowTs) / rowIntervalEma, 0, 1)`, screen row `y` shows history coordinate `R(y) = head - 1 - y + p` (so at p = 1 the newest row is at the top; this adds one row interval of display latency, deliberately), blended linearly between the two nearest rows. `rowIntervalEma` is an EMA (α = 0.1) of frame timestamp deltas. A delta more than 2× off the EMA or less than half of it rebases it (spike pitfall 10). When frames stop, `p` sticks at 1 and the waterfall stops.
- **P9 Auto levels:** p20 and p99.5 over the visible bins (at most 16384 strided samples), using linear interpolation between order statistics. The floor uses an EMA with τ = 1.0 s. The peak rises with τ = 0.25 s and falls with τ = 2.0 s. Output is `min = floor - 1 dB` and `max = max(peak + 3 dB, min + 25 dB)`.
- **P10 Palettes:** the built-ins live as JSON in `palettes/` (spec §11) and are embedded at configure time, so the same parser checks them. They are 256-entry RGBA8 LUTs interpolated in sRGB-encoded space. The order is Aurora, Ember, Ocean, Viridis, Turbo, Grayscale, Cividis (the colour-blind-safe palette). All stops are in Task 4.
- **P11 Frame pacing (spike R3, R14):** waitable object (`SetMaximumFrameLatency(1)`) + `Present(k,0)`. The loop waits on the waitable (1000 ms timeout) **only when the previous iteration presented**. Otherwise it waits on a wake event (signalled by every state setter and input call) with a 50 ms timeout, which is also the ring poll interval. The renderer idles (no present) when nothing changed: no new frame, no animation, no input and no state change. `k = 1` by default. With `max_fps > 0`, `k = min(ceil(refresh / max_fps), 4)`, so the cadence stays regular, and the lowest effective cap is refresh/4 (DXGI's sync-interval limit). The header documents this next to `max_fps`. Rendering pauses while the target is hidden or 0×0. There is no VRR detection in 1b. [Driver busy-wait CPU stays visible in stats; the [HW] batch measures it.]
- **P12 Threads:** every host callback runs on the render thread, or on the `zsr_render_frame` caller in offscreen mode, with no renderer lock held. Input is queued by `zsr_pointer`/`zsr_key`/`zsr_manipulation` and consumed at the start of the next frame, so `Interaction` lives on one thread.
- **P13 Device loss:** the renderer stops drawing and sends `ZSR_REQ_DEVICE_LOST` once. The host calls `zsr_recover` on the thread that created the renderer, because `ISwapChainPanelNative::SetSwapChain` must run on the UI thread. The same contract applies to all targets.
- **P14 Interaction values:** one wheel notch (120) zooms the span ×0.8 around the cursor. Shift+wheel and horizontal wheel pan 10 % of the span per notch. View and VFO transitions use a critically damped spring with ω = 34 rad/s, which settles within 2 % in 180 ms ((1+ωt)e^(−ωt) = 0.016 at 0.18 s) (§7.3 "~180 ms"). A wheel or pinch zoom animates log(span) only, with the offset derived so the anchor frequency stays under the cursor throughout (R33). Inertia uses the velocity over the last 100 ms of drag, decays exponentially with τ = 325 ms, and stops below 20 px/s. A drag must move 4 DIP before it is a drag. The minimum span is `max(16 · span / bins, 100 Hz)`. Double-click uses `GetDoubleClickTime()` and `SM_CXDOUBLECLK`·scale. A double-click with no VFO tunes the centre (`vfo = ""`). Dragging the VFO body moves the VFO (SDR++ parity), and dragging an edge changes the bandwidth. Edge zones are ±6 DIP, and a VFO narrower than 18 DIP has only a body zone. Arrow keys pan 10 %, and `+`/`-` zoom ×0.8/×1.25 around the centre.
- **P15 The band "Tune here"** card is drawn by the renderer: a hover card with the name, hint and a button. A WinUI tooltip is a separate popup HWND (spike pitfall 5) and isn't clickable in place. "Tune here" requests a tune of the selected VFO to the band's centre. Clicking a bookmark chip tunes to the bookmark.
- **P16 Band-plan and bookmark formats:** band plans use the SDR++ band-plan JSON (`{"name", "bands":[{"name","type","start","end"}]}`) plus an optional `"hint"`. Bookmarks are `[{"name","frequency","color"?}]`. 1b ships only demo samples, under `tools/zeesdr-waterfall-demo/data/`.
- **P17 Bloom on battery:** the renderer has no power policy. The host clears `ZSR_FEAT_BLOOM`, and the demo does so when `GetSystemPowerStatus` reports battery.
- **P18 Golden images** are rendered with text disabled (internal `RenderOptions::drawText = false`). Fonts and DirectWrite versions differ between the owner's machine and CI. Text is checked by region and readout tests instead. Tolerance: an image matches when at most 0.5 % of pixels differ by more than 6 in any channel and no channel differs by more than 48. Regenerate deliberately with `ZSR_UPDATE_GOLDENS=1` or `scripts/update-render-goldens.ps1`. The whole `zsr_gpu_tests` executable is labelled `gpu;golden` (labels are per executable, R18).
- **P19 Benchmark:** GPU timestamp queries per pass, logged as `ZSR_BENCH ...`. The threshold (p95 ≤ 2.0 ms at 3840×2160, 65536 bins, all effects on) is enforced only with `ZSR_BENCH_ENFORCE=1` on a hardware adapter. CI on WARP reports only.
- **P20 CI:** extend `.github/workflows/engine.yml` (one runner, one vcpkg restore) rather than adding `render.yml`. It builds and tests the superbuild, then installs the engine component and builds and tests `render/` standalone. Uploading the artifact stays `continue-on-error`, and nothing depends on it. CI is first run at the end of Task 1 (push `phase1b`, draft PR) and checked again after Tasks 7 and 10 (R16).
- **P21 Light theme** changes only the spectrum background (`#F8FAFC`), axis text and card colours. The waterfall stays on Night in both themes, because it is data.
- **P22 Spectrum vertical range** is `[min - 0.1·(max-min), max + 0.25·(max-min)]` of the active levels, so the noise floor and the peaks both have headroom.

## Spec issues found (for the owner)

- §7.1's "up to 524,288 bins" stored raw in an `R16_FLOAT` history texture exceeds D3D11's 16384 texture width and would take 2 GiB. It is resolved by P4 and P5.
- §7.2 describes Aurora as "deep navy → teal → cyan → violet → magenta → warm white" (6 colours). §10 says Aurora uses the brand ramp (Night, Deep, cyan, violet, magenta, warm white), and the controller fixed `#0B1020 → #22D3EE → #8B5CF6 → #F472B6 → #FFF7ED` (5 colours, no teal). The plan follows the controller's ramp.
- §12's "frame-time benchmark in CI": CI runners have no GPU, so the benchmark is report-only on WARP (P19).
- §7.2 "Bloom … off on battery" is a host policy (P17).

---

## ABI reference (`render/include/zeesdr_render.h`, `ZSR_ABI_VERSION 1`)

Tasks implement these declarations exactly. Each task's Interfaces block names the ones it adds. The header's top comment (Task 1) states the contracts below verbatim in substance.

```c
#define ZSR_ABI_VERSION 1u      /* ZSR_API: empty when ZSR_STATIC, dllexport when ZEESDR_BUILDING_RENDER, else dllimport */
typedef struct zsr_renderer zsr_renderer;            /* opaque */
struct zse_fft_ring;                                  /* engine/zeesdr/fft/fft_ring.h */
typedef enum { ZSR_OK = 0, ZSR_ERR_INVALID_ARG, ZSR_ERR_STATE, ZSR_ERR_DEVICE, ZSR_ERR_DEVICE_LOST, ZSR_ERR_PARSE,
               ZSR_ERR_IO, ZSR_ERR_BUFFER_TOO_SMALL, ZSR_ERR_NOT_FOUND, ZSR_ERR_INTERNAL } zsr_status;
typedef enum { ZSR_TARGET_HWND = 1, ZSR_TARGET_SWAPCHAIN_PANEL = 2, ZSR_TARGET_OFFSCREEN = 3 } zsr_target_kind;
#define ZSR_ADAPTER_DEFAULT (-1)
#define ZSR_ADAPTER_WARP (-2)
#define ZSR_CREATE_DEBUG_LAYER 0x1u
typedef enum { ZSR_REQ_VIEW = 1, ZSR_REQ_TUNE = 2, ZSR_REQ_VFO_OFFSET = 3, ZSR_REQ_VFO_BANDWIDTH = 4, ZSR_REQ_SPLIT = 5,
               ZSR_REQ_CURSOR = 6, ZSR_REQ_DEVICE_LOST = 7 } zsr_request_kind;
typedef enum { ZSR_CURSOR_ARROW = 0, ZSR_CURSOR_CROSS, ZSR_CURSOR_SIZE_WE, ZSR_CURSOR_SIZE_NS, ZSR_CURSOR_HAND,
               ZSR_CURSOR_GRAB } zsr_cursor;
typedef struct zsr_request {
    uint32_t struct_size; int32_t kind;
    double a, b;   /* VIEW a=offsetHz b=spanHz (as zse_set_view) | TUNE a=absolute Hz (zse_tune_vfo(vfo, a)) |
                      VFO_OFFSET a=reference-point offsetHz (zse_vfo_set_offset) | VFO_BANDWIDTH a=bandwidthHz,
                      b=offsetHz (also call zse_vfo_set_offset when b differs from the VFO's offsetHz) |
                      SPLIT a=spectrum fraction | CURSOR a=zsr_cursor | DEVICE_LOST (none) */
    char vfo[128]; /* UTF-8 VFO name for TUNE/VFO_*; "" in TUNE = retune the centre. Names are at most 127 bytes;
                      a VFO whose name had to be truncated is drawn but never sends requests (R27) */
} zsr_request;     /* valid only during the callback: copy it */
typedef void (*zsr_callback)(const zsr_request* req, void* user);
typedef struct zsr_create_desc {
    uint32_t struct_size; int32_t target_kind;
    void* target;            /* HWND | ISwapChainPanelNative* or any IUnknown* of the panel (QI'd) | NULL offscreen */
    int32_t width_px, height_px; float dpi_scale;
    int32_t adapter;         /* ZSR_ADAPTER_DEFAULT, ZSR_ADAPTER_WARP or a DXGI adapter index */
    uint32_t flags; zsr_callback callback; void* user;
} zsr_create_desc;
ZSR_API uint32_t   zsr_abi_version(void);
ZSR_API const char* zsr_last_error(void);
ZSR_API zsr_status zsr_create(const zsr_create_desc* desc, zsr_renderer** out);
ZSR_API void       zsr_destroy(zsr_renderer* r);                 /* NULL ok */
ZSR_API zsr_status zsr_resize(zsr_renderer* r, int32_t width_px, int32_t height_px, float dpi_scale);
ZSR_API zsr_status zsr_set_visible(zsr_renderer* r, int32_t visible);
ZSR_API zsr_status zsr_recover(zsr_renderer* r);
ZSR_API zsr_status zsr_render_frame(zsr_renderer* r, int64_t now_ns);   /* offscreen only */
ZSR_API zsr_status zsr_read_pixels(zsr_renderer* r, uint8_t* bgra, size_t cap, size_t* needed,
                                   int32_t* width, int32_t* height);    /* offscreen only, last frame, top-down */
ZSR_API zsr_status zsr_attach_ring(zsr_renderer* r, const struct zse_fft_ring* ring);   /* NULL detaches */
ZSR_API zsr_status zsr_set_center_frequency(zsr_renderer* r, double hz, int32_t locked);
ZSR_API zsr_status zsr_set_sample_rate(zsr_renderer* r, double effective_hz);
ZSR_API zsr_status zsr_set_view(zsr_renderer* r, double offset_hz, double span_hz, int32_t animate);
ZSR_API zsr_status zsr_set_vfos_json(zsr_renderer* r, const char* json);         /* zse_list_vfos array */
ZSR_API zsr_status zsr_apply_vfo_event_json(zsr_renderer* r, const char* json);  /* VFO_CHANGED payload */
ZSR_API zsr_status zsr_set_vfo_label(zsr_renderer* r, const char* vfo, const char* label);  /* chip, e.g. "WFM" */
ZSR_API zsr_status zsr_set_bookmarks_json(zsr_renderer* r, const char* json);
ZSR_API zsr_status zsr_set_band_plan_json(zsr_renderer* r, const char* json);
#define ZSR_REDUCE_PEAK 0
#define ZSR_REDUCE_AVERAGE 1
#define ZSR_THEME_DARK 0
#define ZSR_THEME_LIGHT 1
#define ZSR_FEAT_GLOW 0x001u
#define ZSR_FEAT_FILL 0x002u
#define ZSR_FEAT_PEAK_HOLD 0x004u
#define ZSR_FEAT_PERSISTENCE 0x008u
#define ZSR_FEAT_BLOOM 0x010u
#define ZSR_FEAT_TIME_TICKS 0x020u
#define ZSR_FEAT_VIGNETTE 0x040u
#define ZSR_FEAT_BAND_STRIP 0x080u
#define ZSR_FEAT_BOOKMARKS 0x100u
#define ZSR_FEAT_CROSSHAIR 0x200u
typedef struct zsr_display_settings {
    uint32_t struct_size; int32_t palette; int32_t auto_levels; float min_db, max_db; float contrast;
    int32_t reduction; float split; uint32_t features; float spectrum_averaging; float peak_hold_decay_db_s;
    int32_t max_fps;         /* 0 = every vblank; else present every min(ceil(refresh/max_fps), 4) vblanks, so the
                                lowest effective cap is refresh/4 */
    int32_t theme;
} zsr_display_settings;
ZSR_API zsr_status zsr_display_defaults(zsr_display_settings* out);
ZSR_API zsr_status zsr_set_display(zsr_renderer* r, const zsr_display_settings* s);
ZSR_API zsr_status zsr_palette_count(zsr_renderer* r, int32_t* count);
ZSR_API zsr_status zsr_palette_name(zsr_renderer* r, int32_t index, char* buf, size_t cap, size_t* needed);
ZSR_API zsr_status zsr_import_palette_json(zsr_renderer* r, const char* json, int32_t* out_index);
typedef enum { ZSR_PTR_DOWN = 1, ZSR_PTR_MOVE, ZSR_PTR_UP, ZSR_PTR_LEAVE, ZSR_PTR_WHEEL, ZSR_PTR_HWHEEL,
               ZSR_PTR_CANCEL } zsr_pointer_kind;
typedef enum { ZSR_DEV_MOUSE = 0, ZSR_DEV_TOUCH, ZSR_DEV_PEN, ZSR_DEV_TOUCHPAD } zsr_device;
#define ZSR_MOD_SHIFT 0x1u
#define ZSR_MOD_CTRL 0x2u
#define ZSR_MOD_ALT 0x4u
typedef struct zsr_pointer_event {
    uint32_t struct_size; int32_t kind; int32_t device; uint32_t pointer_id; float x, y;
    int32_t button;          /* 0 left, 1 right, 2 middle */
    uint32_t modifiers; float wheel_delta;   /* WHEEL_DELTA units: 120 = one notch, positive = away from the user */
    int64_t time_us;         /* host clock, monotonic */
} zsr_pointer_event;
ZSR_API zsr_status zsr_pointer(zsr_renderer* r, const zsr_pointer_event* e);
ZSR_API zsr_status zsr_manipulation(zsr_renderer* r, float scale, float translate_x_px, float center_x_px,
                                    float center_y_px);   /* pinch / two-finger pan delta since the previous call */
ZSR_API zsr_status zsr_key(zsr_renderer* r, int32_t virtual_key, int32_t down, uint32_t modifiers);
typedef struct zsr_cursor_readout {
    uint32_t struct_size; int32_t region;    /* 0 none, 1 spectrum, 2 waterfall */
    double hz; float db; float seconds_ago;  /* seconds_ago only in the waterfall */
} zsr_cursor_readout;
ZSR_API zsr_status zsr_get_cursor_readout(zsr_renderer* r, zsr_cursor_readout* out);
ZSR_API zsr_status zsr_snapshot_png(zsr_renderer* r, const char* path_utf8);
typedef struct zsr_stats {
    uint32_t struct_size; int32_t adapter_is_warp;
    uint64_t frames_rendered, fft_frames_ingested, fft_frames_dropped;
    float gpu_ms_last, gpu_ms_p50, gpu_ms_p95, gpu_ms_p99;     /* last 240 frames; -1 until available */
    float frame_interval_ms_p50, frame_interval_ms_p99, render_thread_cpu_pct, refresh_hz;
    int64_t present_count_delta, present_refresh_count_delta;  /* DXGI frame statistics over the last 10 s; -1 if unavailable */
    uint32_t history_width, history_rows;
} zsr_stats;
ZSR_API zsr_status zsr_get_stats(zsr_renderer* r, zsr_stats* out);
```

Header contracts (top comment):
- **Threading:** `zsr_create`/`zsr_destroy`/`zsr_recover` run on the creating thread. For panel targets that must be the panel's UI thread, because `SetSwapChain` is called there. Every other function may be called from any thread and only latches state under a short lock, except: `zsr_resize`, which waits up to 100 ms for the first present at the new size (spike R4); `zsr_snapshot_png`, which blocks until the file is written (HWND/panel: handed to the render thread, waits up to 5 s; offscreen: rendered synchronously on the calling thread at the `now_ns` of the last `zsr_render_frame`); and `zsr_render_frame`/`zsr_read_pixels`, offscreen only. On an offscreen renderer, `zsr_render_frame`, `zsr_read_pixels` and `zsr_snapshot_png` are called by one thread at a time.
- **Callback:** runs on the render thread (offscreen: the `zsr_render_frame` caller) with no renderer lock held. It may call any `zsr_*` except `zsr_destroy`, `zsr_resize`, `zsr_snapshot_png`, `zsr_recover` and `zsr_render_frame`, which return `ZSR_ERR_STATE` there (`zsr_destroy` logs it and returns). It must not block. It should post `zse_*` work to a worker, because those can block for seconds. `zsr_destroy` waits for an in-flight callback, and after it returns the callback is never called again.
- **Ownership:** the renderer never keeps a pointer to caller strings or structs past the call, except `zse_fft_ring*`. The engine never frees that one (fft_ring.h: retired rings are leaked deliberately).
- **Structs:** `struct_size` must be at least the v1 size, otherwise the call returns `ZSR_ERR_INVALID_ARG`. Larger sizes are accepted, so future fields can be appended.
- **Errors:** every call except `zsr_abi_version`/`zsr_last_error` sets the thread's last error (`""` on success). C#: `nint` + `Marshal.PtrToStringUTF8`, as for the engine.

---

## File Structure

```
CMakeLists.txt  CMakePresets.json                      CREATE  superbuild: engine + render (P1)
engine/vcpkg.json                                     MODIFY  + "nlohmann-json" (P2)
palettes/{aurora,ember,ocean,viridis,turbo,grayscale,cividis}.json   CREATE  built-in palettes (P10)
render/
  CMakeLists.txt CMakePresets.json vcpkg.json vcpkg-configuration.json  CREATE  standalone-capable project
  cmake/zsr_shaders.cmake  cmake/zsr_testing.cmake  cmake/embed_palettes.cmake  CREATE
  include/zeesdr_render.h                             CREATE  C ABI
  src/abi/render_abi.cpp                              CREATE  zsr_* exports -> gpu::Renderer
  src/core/  clock.h view.h/.cpp motion.h/.cpp layout.h/.cpp passband.h/.cpp format.h/.cpp
             auto_levels.h/.cpp palette.h/.cpp json_guard.h/.cpp host_data.h/.cpp ring_reader.h/.cpp
             interaction.h/.cpp                       CREATE  pure C++ (zsr_core static lib)
  src/gpu/   device.h/.cpp target.h/.cpp png_wic.h/.cpp constants.h history.h/.cpp waterfall_pass.h/.cpp
             spectrum_pass.h/.cpp post_pass.h/.cpp text_layer.h/.cpp snapshot.h/.cpp gpu_timer.h/.cpp
             renderer.h/.cpp                          CREATE  D3D11/D2D/WIC (zsr_gpu static lib)
  shaders/   common.hlsli fullscreen_vs.hlsl clear_ps.hlsl history_ingest_cs.hlsl history_pyramid_cs.hlsl
             waterfall_ps.hlsl spectrum_accum_cs.hlsl spectrum_columns_cs.hlsl spectrum_ps.hlsl
             persistence_cs.hlsl blur_ps.hlsl composite_ps.hlsl   CREATE
  tests/     CMakeLists.txt abi_c_compile.c support/{no_crash_dialogs.cpp,fake_ring.h,scene.h/.cpp,
             golden.h/.cpp,offscreen.h} golden/*.png test_*.cpp    CREATE
tools/zeesdr-waterfall-demo/  CMakeLists.txt main.cpp engine_bridge.h/.cpp demo.manifest
             data/sample_bandplan.json data/sample_bookmarks.json  CREATE
scripts/update-render-goldens.ps1                     CREATE
.github/workflows/engine.yml                          MODIFY  superbuild + standalone render (P20)
.gitattributes                                        MODIFY  *.png binary
README.md docs/superpowers/phase1b-handoff.md docs/superpowers/plans/ROADMAP.md   MODIFY/CREATE (Task 16)
```

Libraries: `zsr_shaders` (INTERFACE, include dir `${CMAKE_CURRENT_BINARY_DIR}/shaders`, owns every `zsr_add_shader` custom command), `zsr_core` (STATIC, `src/core`, links nlohmann only), `zsr_gpu` (STATIC, `src/gpu`, links `zsr_core` + `zsr_shaders` + the Windows SDK libs), `zeesdr_render` (SHARED, `src/abi/render_abi.cpp` + `zsr_gpu`, defines `ZEESDR_BUILDING_RENDER`). `zsr_abi_static` (STATIC, the same `render_abi.cpp` compiled with `ZSR_STATIC`, so `ZSR_API` expands to nothing) is linked by `zsr_gpu_tests`, which use the ABI and the internal seams together through `gpu::Renderer* zsr::internalRenderer(zsr_renderer*)`. `zsr_abi_tests` link only the DLL.

---

### Task 1: Superbuild, render skeleton, shader pipeline, CI

**Files:**
- Create: `CMakeLists.txt`, `CMakePresets.json`, `render/CMakeLists.txt`, `render/CMakePresets.json`, `render/vcpkg.json`, `render/vcpkg-configuration.json`, `render/cmake/zsr_shaders.cmake`, `render/cmake/zsr_testing.cmake`, `render/include/zeesdr_render.h`, `render/src/abi/render_abi.cpp`, `render/shaders/common.hlsli`, `render/shaders/fullscreen_vs.hlsl`, `render/shaders/clear_ps.hlsl`, `render/tests/CMakeLists.txt`, `render/tests/support/no_crash_dialogs.cpp`, `render/tests/abi_c_compile.c`, `render/tests/test_abi_basics.cpp`, `render/tests/test_shaders.cpp`, `render/tests/check_dependents.cmake`
- Modify: `engine/vcpkg.json`, `.github/workflows/engine.yml`, `README.md` (one line: `check-no-imgui.ps1 -BuildDir build/all-x64-*` works for superbuilds; its stale-database hint names the engine preset)

**Interfaces:**
- Produces: the root presets `all-x64-debug` and `all-x64-release` (`binaryDir ${sourceDir}/build/${presetName}`; the `engine/CMakePresets.json` base settings plus `VCPKG_MANIFEST_DIR=${sourceDir}/engine`). The root `CMakeLists.txt` sets `CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin`, `CMAKE_CXX_SCAN_FOR_MODULES OFF`, `CMAKE_EXPORT_COMPILE_COMMANDS ON` and `enable_testing()`, then calls `add_subdirectory(engine)` and `add_subdirectory(render)`.
- `render/CMakeLists.txt` stands alone too (R7): `cmake_minimum_required(VERSION 3.28)`, `project(zeesdr_render VERSION 0.1.0 LANGUAGES C CXX)`, `set(CMAKE_CXX_SCAN_FOR_MODULES OFF)`, and `if(PROJECT_IS_TOP_LEVEL) set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin) enable_testing() endif()`, so the standalone test exes sit next to `zeesdr_render.dll`.
- `zsr_shaders` (INTERFACE target, include dir `${CMAKE_CURRENT_BINARY_DIR}/shaders`) owns the shader headers: `zsr_add_shader(zsr_shaders …)` (R19).
- `render/CMakePresets.json`: `render-x64-debug` and `render-x64-release` (`binaryDir ${sourceDir}/../build/${presetName}`, vcpkg toolchain, manifest `render/vcpkg.json` = `gtest`, `nlohmann-json`, same `builtin-baseline` as the engine). `CMAKE_PREFIX_PATH` comes from the command line.
- `render/CMakeLists.txt`: `if(NOT TARGET zeesdr::abi) find_package(ZeeSDREngine 0.1 CONFIG REQUIRED) endif()`, then `add_library(zsr_engine_headers INTERFACE)` + `target_link_libraries(zsr_engine_headers INTERFACE $<COMPILE_ONLY:zeesdr::abi>)`, and `option(ZSR_BUILD_DEMO ... )`, which defaults to ON only `if(TARGET zeesdr_test_support)`.
- CMake functions:
  - `zsr_add_shader(<target> FILE <hlsl> ENTRY <entry> PROFILE <vs_5_0|ps_5_0|cs_5_0> VAR <g_name>)` writes `${CMAKE_CURRENT_BINARY_DIR}/shaders/<g_name>.h` with `fxc /nologo /O3 /WX /Ges /T <profile> /E <entry> /Vn <g_name> /Fh <out> <hlsl>` and `DEPENDS` on the file plus `common.hlsli`. fxc is found by `find_program(ZSR_FXC fxc.exe HINTS "$ENV{WindowsSdkVerBinPath}x64" REQUIRED)`.
  - `zsr_add_gtest(<target> [LABELS ...] [TIMEOUT <s>=120])` wraps `gtest_discover_tests(... DISCOVERY_MODE PRE_TEST DISCOVERY_TIMEOUT 60 PROPERTIES TIMEOUT <s> LABELS <labels>)` and links `no_crash_dialogs.cpp`.
- ABI added: `ZSR_ABI_VERSION`, `ZSR_API`, `zsr_status`, `zsr_abi_version`, `zsr_last_error`, plus the full header top comment. The header contains only these plus the contract comment. Later tasks append.

- [ ] **Step 1: Write failing tests.**
  - `test_abi_basics.cpp` (exe `zsr_abi_tests`, links `zeesdr_render`): `Abi.VersionIs1` (`zsr_abi_version() == 1u && ZSR_ABI_VERSION == 1u`) and `Abi.LastErrorEmptyInitially` (`std::string(zsr_last_error()) == ""`).
  - `abi_c_compile.c` (C11, in the same exe): includes `zeesdr_render.h`, `_Static_assert(ZSR_OK == 0, "")`, and a function returning `zsr_abi_version()`.
  - `Shaders.BytecodeEmbedded` in `render/tests/test_shaders.cpp` (in `zsr_abi_tests`, linking `zsr_shaders`; Task 2 moves the file to `zsr_unit_tests`): `g_fullscreen_vs` and `g_clear_ps` start with the bytes `'D','X','B','C'`, and each is more than 100 bytes.
  - CTest `Render.NoForbiddenImports`, a plain `add_test` running `cmake -DDLL=$<TARGET_FILE:zeesdr_render> -DDUMPBIN=${ZSR_DUMPBIN} -P check_dependents.cmake` with `TIMEOUT 60`. `ZSR_DUMPBIN` comes from `find_program(ZSR_DUMPBIN dumpbin)` at configure time (R21). The script fails if `DUMPBIN` is empty or missing, runs `execute_process(COMMAND ${DUMPBIN} /dependents ${DLL})`, lowercases the output with `string(TOLOWER)` (CMake regex has no case-insensitive flag), fails if the output lacks `image has the following dependencies`, and fails if it contains `zeesdr_core.dll` or `d3dcompiler`.
- [ ] **Step 2: Run** `cmake --preset all-x64-debug` and `cmake --build build/all-x64-debug` → FAIL (`render/` missing).
- [ ] **Step 3: Implement** the files above. `common.hlsli` declares the brand colours as `static const float3` (sRGB 0..1). `fullscreen_vs` is a vertex-ID triangle, and `clear_ps` returns Night. The root `CMakeLists.txt` comment documents P1.
- [ ] **Step 4: Run** `ctest --test-dir build/all-x64-debug --output-on-failure -R "^(Abi\.(VersionIs1|LastErrorEmptyInitially)|Shaders\.|Render\.)"`, which should PASS. Then run the full `ctest`: every engine test passes as before, and `RtlSdrSource.LiveReceives` is skipped. Run `scripts/check-no-imgui.ps1 -BuildDir build/all-x64-debug`, which exits 0.
- [ ] **Step 5: Standalone check.** Run `cmake --install build/all-x64-debug --prefix build/stage-engine --component engine`, then `cmake --preset render-x64-debug -S render -DCMAKE_PREFIX_PATH=<abs>/build/stage-engine`, `cmake --build build/render-x64-debug` and `ctest --test-dir build/render-x64-debug --output-on-failure`. All of it should PASS (the demo is not built).
- [ ] **Step 6: CI.** In `engine.yml`:
  - Configure with `cmake --preset all-x64-release` and build/test `build/all-x64-release`, with env `ZSR_TEST_ADAPTER: warp` and `ZSR_BENCH_FRAMES: 60`.
  - Run check-no-imgui with `-BuildDir build/all-x64-release`.
  - Add the steps "Install engine package", "Configure render (standalone)", "Build render (standalone)" and "Test render (standalone)", mirroring Step 5 with `render-x64-release`.
  - Stage from `build/all-x64-release/bin` and add `zeesdr_render.dll` and `zeesdr-waterfall-demo.exe` when present (`Test-Path`).
  - Add `'CMakePresets.json', 'render/vcpkg.json', 'render/vcpkg-configuration.json'` to the three cache-key `hashFiles` lists.
  - Add an `if: failure()`, `continue-on-error: true` step that uploads `build/all-x64-release/golden_out/**` (actual and diff PNGs) with the same SHA-pinned upload action (R37).
  - Set `timeout-minutes: 90`. Keep every action SHA-pinned and the upload `continue-on-error`.
- [ ] **Step 7: Commit:** `build: superbuild with render/ skeleton, fxc shader pipeline, zsr ABI v1 stub, CI`
- [ ] **Step 8: First CI run (R16).** Push `phase1b` (never `main`, never force) and open a draft PR to `main`. Watch it with `gh run watch`. Both the superbuild and the standalone jobs must pass before Task 2 starts. Fix failures in a follow-up commit.

### Task 2: View maths and motion

**Files:**
- Create: `render/src/core/view.h/.cpp`, `render/src/core/motion.h/.cpp`, `render/src/core/clock.h/.cpp`
- Modify: `render/CMakeLists.txt` (new `zsr_core` STATIC library), `render/tests/CMakeLists.txt` (new `zsr_unit_tests` exe; move `test_shaders.cpp` from `zsr_abi_tests` into it, linking `zsr_shaders`)
- Test: `render/tests/test_view.cpp`, `render/tests/test_motion.cpp` (exe `zsr_unit_tests`, links `zsr_core`, label `unit`)

**Interfaces:**
- Produces (namespace `zsr`):
  ```cpp
  struct View { double offsetHz; double spanHz; };      // relative to the centre frequency, as zse_set_view
  View   clampView(View v, double bandSpanHz, double minSpan);   // engine rule (zse_set_view): non-finite or
         // span <= 0 or span >= band -> {0, band}; else span = max(span, minSpan), offset clamped so
         // [offset - span/2, offset + span/2] lies inside [-band/2, band/2]
  double hzToPx(double offsetHz, const View& v, double widthPx);  // x = (offsetHz - (v.offsetHz - v.spanHz/2)) / v.spanHz * widthPx
  double pxToHz(double xPx, const View& v, double widthPx);       // inverse
  double minSpanHz(double bandSpanHz, uint32_t bins);             // max(16 * band / bins, 100); bins == 0 -> 100
  double wheelZoomFactor(double wheelDelta);                      // pow(0.8, wheelDelta / 120)
  View   zoomAround(const View& v, double cursorPx, double widthPx, double factor, double bandSpanHz, double minSpan);
  View   panByPx(const View& v, double dxPx, double widthPx, double bandSpanHz, double minSpan);  // +dx drags content right (offset decreases)
  class Spring { public: explicit Spring(double omega = 34.0); void reset(double x); void setTarget(double t);
                 double step(double dtSec); double value() const; double target() const; bool settled() const; };
                 // critically damped; settled(): |x - target| <= 1e-4 * max(1, |target|) and |v| small; snaps to target when settled
  class ViewAnimator { public: void reset(View v);
                       void setTarget(View v, std::optional<double> anchorFraction = std::nullopt);
                       View step(double dtSec); View current() const; View target() const; bool settled() const; };
      // without an anchor: independent springs on offsetHz and log(spanHz).
      // with anchorFraction a in [0,1] (R33): only log(span) springs; the anchor frequency
      // fA = target.offsetHz - target.spanHz/2 + a * target.spanHz (equal to the current view's frequency at a, by the
      // caller's construction) stays at screen fraction a: offset(t) = fA - (a - 0.5) * span(t). A later
      // setTarget without an anchor springs from the current view.
  class Inertia { public: void addSample(double tSec, double xPx); void release(double tSec); double step(double dtSec);
                  bool active() const; void stop(); };  // P14 constants: window 0.1 s, tau 0.325 s, stop < 20 px/s
  int64_t qpcToNs(int64_t counter, int64_t freq);  // (counter/freq)*1e9 + (counter%freq)*1e9/freq, exactly as
                                                   // engine/zeesdr/fft/fft_ring.cpp nowNs() (R39)
  int64_t qpcNowNs();                              // qpcToNs(QueryPerformanceCounter, QueryPerformanceFrequency)
  ```

- [ ] **Step 1: Write failing tests** (band 2.048e6, width 1000).
  - `View.HzPxRoundTrip`: `pxToHz(hzToPx(f)) == f` within 1e-6 for f in {-1e6, 0, 123456.7}.
  - `View.ClampMatchesEngineRule`: span 3e6 → {0, 2.048e6}; {offset 1e6, span 0.5e6} → offset 0.774e6; NaN span → full band; span 10 → minSpan (with bins 65536, minSpan = 500.0).
  - `View.ZoomAroundKeepsCursorFrequency`: from the full band, cursor 750, factor `wheelZoomFactor(120)`, gives span 1.6384e6 and `pxToHz(750)` unchanged within 1e-3 Hz. Zooming in at x=990 near the edge stays clamped inside the band.
  - `View.PanClampsAtBandEdge`: from {offset 0.9e6, span 0.2e6}, `panByPx(-500)` (drag left, offset increases) gives offset 0.924e6 (= 1.024e6 − 0.1e6), not 1.0e6. From the full band any pan leaves offset 0.
  - `View.WheelFactor`: `wheelZoomFactor(-240) == 1.5625`.
  - `Spring.SettlesWithin180ms`: 0→1 stepped at 1 ms gives |x-1| < 0.02 at t = 0.18 s.
  - `Spring.NoOvershoot`: max x ≤ 1 + 1e-9.
  - `Spring.RetargetIsContinuous`: no jump in value when the target changes mid-flight.
  - `ViewAnimator.SpanAnimatesInLogSpace`: from span 2e6 to 0.5e6, at the step where the spring has covered half of the log distance the span is 1e6 ± 1 % (the geometric mean), not 1.25e6.
  - `ViewAnimator.AnchorKeepsCursorFrequency`: reset {0, 2.048e6}; target = `zoomAround` at cursor 750/1000 with factor 0.8 and `anchorFraction 0.75`. At every 1 ms step for 300 ms, the frequency at fraction 0.75 of `current()` equals the start value within 1e-3 Hz, and the span moves monotonically to 1.6384e6.
  - `Inertia.VelocityFromLast100ms`: samples every 10 ms at 1000 px/s give `step` totals summing to (1000 − 20) · 0.325 = 318.5 ± 4 px (the motion stops at 20 px/s).
  - `Inertia.DecaysAndStops`: `active()` is false after 3 s.
  - `Inertia.NoFlingWhenHeldStill`: last move 150 ms before `release` gives 0 motion.
  - `Clock.MatchesEngineFormula`: `qpcToNs(c, f)` equals the engine expression `(c / f) * 1000000000LL + (c % f) * 1000000000LL / f` exactly for `c` ∈ {0, 1, 9999999, 10000000, 2^62 / 3, INT64_MAX / 2} and `f` ∈ {10'000'000, 3'579'545}. Two `qpcNowNs()` calls are monotonic.
- [ ] **Step 2: Run** `ctest ... -R "^(View|Spring|ViewAnimator|Inertia|Clock)\."` → FAIL.
- [ ] **Step 3: Implement.** Use the analytic critically damped step, `x(t) = target + (c1 + c2 t) e^{-ωt}`, so it is exact for any dt.
- [ ] **Step 4: Run** → PASS.
- [ ] **Step 5: Commit:** `feat(render): view mapping, zoom/pan clamping, springs and inertia`

### Task 3: Layout, VFO passband geometry, ticks and formatting

**Files:**
- Create: `render/src/core/layout.h/.cpp`, `render/src/core/passband.h/.cpp`, `render/src/core/format.h/.cpp`
- Modify: `render/CMakeLists.txt` (`zsr_core` sources), `render/tests/CMakeLists.txt` (test sources)
- Test: `render/tests/test_layout.cpp`, `render/tests/test_passband.cpp`, `render/tests/test_format.cpp` (`zsr_unit_tests`)

**Interfaces:**
- Produces:
  ```cpp
  struct Rect { float x, y, w, h; bool contains(float px, float py) const; float right() const; float bottom() const; };
  struct Layout { Rect spectrum, freqAxis, bandStrip, waterfall, splitterHit; };
  struct PlacedRects { Rect vfoChip, hoverCard, tuneButton; std::vector<Rect> bookmarkChips; };  // filled by TextLayer (Task 11), read by Interaction (Task 12)
  Layout computeLayout(int widthPx, int heightPx, float dpiScale, float split, bool bandStrip);
  // top to bottom (R25): axis = 20 DIP, strip = bandStrip ? 16 DIP : 0,
  // spectrum.h = split == 0 ? 0 : min(max(split * h, 48 DIP), max(0, h - axis - strip)); freqAxis 20 DIP; bandStrip;
  // waterfall.h = max(0, h - spectrum.h - axis - strip). In a window shorter than axis + strip, freqAxis and bandStrip
  // keep their heights (they may extend past the bottom) and the others are 0. splitterHit = +-4 DIP around the
  // spectrum bottom (empty when split == 0); all rects full width; no height is ever negative
  struct VfoGeom { double offsetHz, bandwidthHz; int reference; double minBw, maxBw; bool bandwidthLocked; };
  struct Passband { double lowHz, highHz; };            // relative to the centre
  Passband passbandOf(const VfoGeom&);                  // ref 0 [o, o+bw]; 1 [o-bw/2, o+bw/2]; 2 [o-bw, o]
  double   centerOffsetOf(const VfoGeom&);
  enum class Edge { Low, High };
  struct EdgeDrag { double offsetHz, bandwidthHz; };
  EdgeDrag dragEdge(const VfoGeom& start, Edge edge, double edgeHz);
  enum class VfoHit { None, Body, LowEdge, HighEdge };
  VfoHit hitTestVfo(const VfoGeom&, double xPx, const View&, double widthPx, double dpiScale);  // P14 zones
  struct Tick { double value; std::string label; };
  std::vector<Tick> frequencyTicks(double lowAbsHz, double highAbsHz, double widthPx, double minSpacingPx);
  std::vector<Tick> dbTicks(double minDb, double maxDb, double heightPx, double minSpacingPx);   // steps {1,2,5,10,20} dB
  double timeTickIntervalSec(double secondsPerPx, double minSpacingPx);  // from {1,2,5,10,15,30,60,120,300,600}
  std::string formatChipFrequency(double hz);     // MHz, 3 decimals; 6 decimals grouped "xxx yyy" if not a multiple of 1 kHz
  std::string formatBandwidth(double hz);         // "500 Hz", "12.5 kHz", "200 kHz", "2.4 MHz" (trailing .0 dropped)
  std::string formatReadoutFrequency(double hz, double hzPerPx);  // MHz, decimals for 10^ceil(log10(hzPerPx)) Hz resolution, grouped like the chip
  std::string formatSecondsAgo(double s);         // "0.4 s ago", "12 s ago" (>= 10 s: integer), "2 min 05 s ago" (>= 60 s)
  std::string formatChip(std::string_view label, double absHz, double bwHz);  // "WFM · 100.300 MHz · 200 kHz"; empty label omitted
  ```
- `dragEdge` rules follow the engine's `VfoRegistry::setBandwidth` (R11). VFO geometry semantics are the engine's: `bandwidthHz >= 0` (0 is a valid published state), `minBw`/`maxBw >= 0`, and `maxBw == 0` means unbounded.
  - Bandwidth clamp, defined once as `clampBw(raw) = maxBw > 0 ? std::clamp(max(raw, 0.0), std::min(minBw, maxBw), maxBw) : max(raw, 0.0)`. When `minBw > maxBw > 0` the lower bound becomes `maxBw`, so the clamp range is valid and the result is exactly `maxBw`.
  - Centre reference: `bw = clampBw(2·|edgeHz − centre|)`, offset unchanged.
  - Lower reference: the High edge sets `bw = clampBw(edgeHz − o)`, offset unchanged. The Low edge keeps the high edge fixed: `bw = clampBw(high − edgeHz)` and `o = high − bw`.
  - Upper reference mirrors lower: the Low edge sets `bw = clampBw(o − edgeHz)`, and the High edge keeps the low edge fixed (`bw = clampBw(edgeHz − low)`, `o = low + bw`).
  - A dragged edge crossing the fixed one gives `bw = clampBw(negative) = max(minBw-bound, 0)`, never a negative width.
  - `hitTestVfo`: a locked VFO or one with `bandwidthHz == 0` has no edge zones (a zero-width VFO is Body within ±6 DIP of its reference point). Tick step comes from {1, 2, 5}·10^k Hz, the smallest with step/span·width ≥ minSpacing. Tick labels are in MHz with `max(0, ceil(-log10(step/1e6)))` decimals.

- [ ] **Step 1: Write failing tests.**
  - `Layout.DefaultSplit`: 1000×800 at scale 1.0, split 0.3 with band strip gives spectrum h 240, freqAxis y 240 h 20, bandStrip y 260 h 16, waterfall y 276 h 524.
  - `Layout.HiddenSpectrum`: split 0 gives spectrum h 0 and an empty splitterHit.
  - `Layout.TinyWindowNeverNegative`: 10×10 with split 0.3 gives spectrum h 0 and waterfall h 0 (freqAxis and bandStrip keep 20/16). 1000×100 with split 0.3 gives spectrum h 64 (`min(max(30, 48), 100 − 36)`) and waterfall h 0.
  - `Layout.DpiScales`: scale 1.5 gives freqAxis h 30.
  - `Passband.ReferencePoints`: {o 10k, bw 3k} for ref 0/1/2 gives [10k, 13k] / [8.5k, 11.5k] / [7k, 10k].
  - `Passband.DragCentreEdgeSymmetric`: ref 1 bw 200k, High edge to +150k gives bw 300k, offset 0.
  - `Passband.DragLowerRefLowEdgeKeepsHighEdge`: ref 0 o 0 bw 3k, Low edge to −1k gives bw 4k, o −1k.
  - `Passband.DragClampsToMinMax`: ref 1, minBw 1000, maxBw 400000: High edge to +300k gives bw 400000. High edge to +100 Hz gives bw 1000. With minBw 5000 > maxBw 3000, any drag gives bw 3000.
  - `Passband.DragUnboundedWhenMaxBwZero`: ref 1, minBw 0, maxBw 0, bw 0: High edge to +250k gives bw 500000. Crossing to the other side gives `2·|edge − centre|` (still ≥ 0). Ref 0 Low edge dragged past the high edge gives bw 0, o = high.
  - `Passband.ZeroWidthVfoHasNoEdges`: bw 0 gives Body within ±6 px of the reference point and None elsewhere.
  - `Passband.HitTestZones`: edges ±6 px, body between, a narrow VFO is Body only, a locked VFO has no edge hits.
  - `Format.FrequencyTicksNice`: 99e6–101e6, width 1000, minSpacing 90 gives step 200 kHz, first 99.0e6, labels `"99.0"`, `"99.2"`.
  - `Format.DbTicks`: −120…−20 over 200 px, minSpacing 30 gives step 20.
  - `Format.TimeTick`: 0.05 s/px with 80 px gives 5 s.
  - `Format.Chip`: `formatChipFrequency(100300000) == "100.300 MHz"`, `formatChipFrequency(145012500) == "145.012 500 MHz"`, `formatBandwidth(12500) == "12.5 kHz"`, `formatBandwidth(2400000) == "2.4 MHz"`, `formatChip("WFM", 100300000, 200000) == "WFM · 100.300 MHz · 200 kHz"`.
  - `Format.SecondsAgo`: 0.42 → `"0.4 s ago"`, 125 → `"2 min 05 s ago"`.
- [ ] **Step 2: Run** `ctest ... -R "^(Layout|Passband|Format)\."` → FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** → PASS.
- [ ] **Step 5: Commit:** `feat(render): layout, reference-point passband geometry, ticks and labels`

### Task 4: Palettes and auto-levels

**Files:**
- Create: `palettes/*.json` (7 files), `render/cmake/embed_palettes.cmake`, `render/src/core/json_guard.h/.cpp`, `render/src/core/palette.h/.cpp`, `render/src/core/auto_levels.h/.cpp`
- Modify: `render/CMakeLists.txt` (include `embed_palettes.cmake`, `zsr_core` sources), `render/tests/CMakeLists.txt`
- Test: `render/tests/test_palette.cpp`, `render/tests/test_auto_levels.cpp` (`zsr_unit_tests`)

**Interfaces:**
- Produces:
  ```cpp
  bool checkJsonInput(std::string_view json, size_t maxBytes, int maxDepth, std::string& err);  // size, UTF-8, bracket depth pre-scan (string-aware)
  struct ColorStop { float pos; uint8_t r, g, b; };
  struct Palette { std::string name; std::vector<ColorStop> stops; };
  std::array<uint32_t, 256> buildLut(const Palette&);    // 0xAABBGGRR, alpha 255; entry i at t = i/255
  bool parsePaletteJson(std::string_view json, Palette& out, std::string& err);
  const std::vector<Palette>& builtinPalettes();         // P10 order, parsed once from the embedded palettes/*.json
  struct Levels { float minDb, maxDb; };
  float percentile(std::span<const float> v, double p, std::vector<float>& scratch);  // non-finite ignored; empty -> NaN
  class AutoLevels { public: void update(std::span<const float> visibleBins, double dtSec); Levels levels() const;
                     bool valid() const; void reset(); };   // P9
  ```
- Accepted palette JSON:
  - ZeeSDR: `{"name": "...", "stops": [{"pos": 0.0, "color": "#RRGGBB"}, ...]}`, or `{"name", "colors": ["#..", ...]}` with the colours evenly spaced.
  - SDR++ colormap: `{"name", "author", "map": ["#RRGGBB", ...]}`, evenly spaced.
  - Limits: 1 MiB, depth 8, name 1–64 bytes (a missing name becomes "Imported"), 2–1024 stops, `#RRGGBB` or `#RRGGBBAA` (alpha ignored), and positions finite, strictly increasing, first 0 and last 1.
- Built-in stops (positions evenly spaced unless given):
  - Aurora: `#0B1020@0, #22D3EE@0.35, #8B5CF6@0.6, #F472B6@0.82, #FFF7ED@1`
  - Ember: `#0B1020, #4A0E0E, #9A1F0A, #E8590C, #FFB347, #FFF7ED`
  - Ocean: `#0B1020, #0B2A4A, #0E5A8A, #1C9BC4, #7FDBEA, #F0FFFF`
  - Viridis: `#440154, #472D7B, #3B528B, #2C728E, #21918C, #28AE80, #5EC962, #ADDC30, #FDE725`
  - Turbo: `#30123B, #4662D7, #36AAF9, #1AE4B6, #72FE5E, #C7EF34, #FABA39, #F66B19, #7A0403`
  - Grayscale: `#000000, #FFFFFF`
  - Cividis: `#00204D, #123570, #3B496C, #575C6D, #707173, #8A8779, #A69D75, #C4B56C, #E4CF5B, #FFEA46`
- `embed_palettes.cmake` generates `${CMAKE_CURRENT_BINARY_DIR}/builtin_palettes.inc` (an array of raw string literals in P10 order) at configure time, with `CMAKE_CONFIGURE_DEPENDS` on each JSON file.

- [ ] **Step 1: Write failing tests.**
  - `Palette.BuiltinsParse`: 7 palettes in P10 order, names `Aurora…Cividis`.
  - `Palette.AuroraLutEndpoints`: `lut[0]` = #0B1020, `lut[255]` = #FFF7ED, `lut[89]` within ±2 per channel of #22D3EE.
  - `Palette.SdrppColormapImported`: `{"name":"Classic","author":"Ryzerth","map":["#000020","#000030","#FFFFFF"]}` gives 3 stops at 0, 0.5, 1.
  - `Palette.ColorsEvenlySpaced`: `{"name":"T","colors":["#000000","#808080","#FFFFFF","#FF0000","#00FF00"]}` gives stops at 0, 0.25, 0.5, 0.75, 1.
  - `Palette.RejectsHostileInput`, each returning false with a non-empty error: 1 stop; `"#12345"`; decreasing pos; `"pos":"x"`; nesting 10,000 `[` deep (no crash, rejected by the pre-scan); 2 MiB of whitespace; bytes `\xC3\x28`; first pos 0.1.
  - `AutoLevels.Percentile`: 0..999 at p20 gives 199.8 ± 1e-3.
  - `AutoLevels.FirstUpdateInitialises`: 10,000 bins uniform in [−105, −95] (seeded) plus 1 % at −40 gives `minDb ≈ p20 − 1 ≈ −104 ± 0.5` and `maxDb ≥ minDb + 25`.
  - `AutoLevels.FloorTimeConstant`: after a step of the floor from −100 to −80, 1.0 s of 20 ms updates moves the floor 63 % ± 3 %.
  - `AutoLevels.PeakFastUpSlowDown`: a peak step from −60 to −40 moves the tracked peak 63 % ± 3 % in 0.25 s. A step from −40 back to −60 moves it only 63 % ± 3 % in 2.0 s (less than 15 % after 0.25 s).
  - `AutoLevels.IgnoresNonFinite`: the FirstUpdate data plus 20 % NaN and ±inf values gives the same levels within 0.5 dB. All-NaN input leaves `valid() == false`.
  - `AutoLevels.StridedSamplingOver16384`: 524,288 bins finish in under 20 ms in Release only. It does `GTEST_SKIP` in Debug, which is an expected skip (listed in Task 16).
- [ ] **Step 2: Run** `ctest ... -R "^(Palette|AutoLevels)\."` → FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** → PASS.
- [ ] **Step 5: Commit:** `feat(render): built-in palettes, JSON and SDR++ colormap import, percentile auto-levels`

### Task 5: FFT ring reader and host data

**Files:**
- Create: `render/src/core/ring_reader.h/.cpp`, `render/src/core/host_data.h/.cpp`, `render/tests/support/fake_ring.h`
- Modify: `render/CMakeLists.txt` (`zsr_core` sources, link `zsr_engine_headers`), `render/tests/CMakeLists.txt`
- Test: `render/tests/test_ring_reader.cpp`, `render/tests/test_host_data.cpp` (`zsr_unit_tests`)

**Interfaces:**
- Consumes: `zse_fft_ring`, `zse_fft_slot`, `zse_fft_slot_data` (C part of `fft_ring.h`, via `zsr_engine_headers`); `VfoGeom` (Task 3); `checkJsonInput` (Task 4).
- Produces:
  ```cpp
  struct FrameView { const float* data; uint32_t bins; double centerHz, spanHz; int64_t timestampNs; int64_t seq; };
  class RingReader { public:
    bool attach(const zse_fft_ring* ring, std::string& err);  // nullptr detaches; checks magic ZSE_FFT_MAGIC, version 1,
        // slot_count > 0, 0 < max_bins <= 524288, slot_stride >= 64 + max_bins*4. The reader starts "unstarted".
    bool attached() const;
    size_t poll(const std::function<void(const FrameView&)>& fn, size_t maxFrames = 32);  // oldest first; copies each
        // frame (seqlock protocol of fft_ring.h) into an internal buffer before fn; FrameView::data is valid only inside fn
    bool generationChanged() const;  uint64_t dropped() const; };
  struct VfoInfo { std::string name; VfoGeom geom; bool selected; std::string label; bool nameTruncated; };
  bool parseVfoList(std::string_view json, std::vector<VfoInfo>& out, std::string& err);
  bool applyVfoEvent(std::string_view json, std::vector<VfoInfo>& vfos, std::string& err); // upsert by name (label kept) or {"name","removed":true}
  struct Bookmark { std::string name; double hz; uint32_t rgba; };     // default colour Signal cyan
  bool parseBookmarks(std::string_view json, std::vector<Bookmark>& out, std::string& err);
  struct BandSegment { std::string name, type, hint; double startHz, endHz; };
  bool parseBandPlan(std::string_view json, std::vector<BandSegment>& out, std::string& err);  // P16
  uint32_t vfoAccent(size_t index);   // cycle #22D3EE, #F472B6, #8B5CF6, #FBBF24, #34D399, #FB7185
  uint32_t bandTypeColor(std::string_view type);  // amateur #8B5CF6, broadcast #22D3EE, aviation #F472B6,
                                                  // marine #2DD4BF, military #F59E0B, reserved/unused #64748B, other #94A3B8
  ```
- Frame numbering (R6): the engine numbers frames for the life of the process, also across reallocations. A new allocation has `write_seq = -1` until its first frame, which may be numbered, say, 5000.
  - **Unstarted:** `poll` does nothing while `write_seq < 0`. The first time it sees `write_seq >= 0` it sets `next = max(write_seq − slot_count + 1, 0)` and counts nothing as dropped. During this first catch-up, frames that fail the seqlock check because their slot was never written in this allocation (`seq == 0`, or a seq that doesn't match) are skipped silently.
  - **Started:** if `write_seq − next + 1 > maxFrames`, then `next` jumps to `write_seq − maxFrames + 1`, and the jump distance is added to `dropped()`. A frame rejected by the seqlock re-check after `next` (overwritten while being read) also counts as dropped. A slot that is still being written (odd seq) ends the poll without a drop, and it is retried on the next poll.
  - `attach` always resets to unstarted, so re-attaching after `FFT_RING_CHANGED` never counts the renumbering as a drop.
- `FakeRing` (test support): `FakeRing(uint32_t maxBins, uint32_t slotCount = 32, int64_t firstSeq = 0)` (R1, R6) allocates a 64-byte-aligned block with the fft_ring.h layout, with `slot_count = slotCount`. Its methods:
  - `write(std::span<const float>, double centerHz, double spanHz, int64_t tsNs)` follows the documented writer protocol, numbering frames from `firstSeq`.
  - `beginTornWrite(...)` leaves seq odd.
  - `bumpGeneration()` and `header()`.
  - Scene tests use `slotCount >= rows`. The lap/drop tests keep the 32-slot default.
- Atomic reads of `seq`/`write_seq`/`generation` use `std::atomic_ref<int64_t>` / `std::atomic_ref<uint32_t>` on a `const_cast` reference. The comment says this is loads only.
- Host-data limits: 1 MiB, depth 16, VFOs ≤ 16, bookmarks ≤ 4096, bands ≤ 2048. Names are truncated to at most 127 bytes at a UTF-8 boundary (fits `zsr_request.vfo[128]`, R27). `VfoInfo` gets `bool nameTruncated`, and the renderer never sends requests for such a VFO. Errors: non-finite numbers, `start >= end`, `reference` outside 0..2, and `bandwidthHz < 0`, `minBw < 0` or `maxBw < 0`. **`bandwidthHz == 0` and `maxBw == 0` are valid** (engine defaults; maxBw 0 = unbounded, R11). On error the output is unchanged.

- [ ] **Step 1: Write failing tests.**
  - `RingReader.DeliversInOrder`: write 3 frames, poll gives seq 0, 1, 2 with matching data.
  - `RingReader.EmptyRingDeliversNothing`: `write_seq == -1`.
  - `RingReader.LappedCountsDropped`: attach, write 1 frame, poll (delivers seq 0; the reader is now started). Write 40 more (seq 1..40) and poll: delivers seq 9..40 (32 frames), `dropped() == 8`.
  - `RingReader.FirstPollAfterBacklogCountsNoDrops`: attach to an empty ring, write 40 frames, first poll delivers seq 8..39, `dropped() == 0`.
  - `RingReader.ReattachAfterReallocationCountsNoDrops`: `FakeRing(4096, 32, 5000)`, attach while `write_seq == -1` (poll delivers nothing), write 3 frames, poll delivers seq 5000, 5001, 5002, and `dropped() == 0`.
  - `RingReader.TornFrameSkipped`: frames 0, 1 complete, then `beginTornWrite` for frame 2. Poll delivers 0 and 1 only. After the write completes, the next poll delivers 2, `dropped() == 0`.
  - `RingReader.GenerationChangeDetected`: false after attach, true after `bumpGeneration()`, false again after re-attaching to the new header.
  - `RingReader.RejectsBadHeader`: magic, version, `max_bins` 1<<20.
  - `RingReader.BinsAboveMaxRejected`: a slot whose `bins` field is `max_bins + 1` is not delivered.
  - `HostData.ParsesEngineVfoList`, using the exact `zse_list_vfos` example shape.
  - `HostData.AcceptsEngineDefaultVfo`: `{"name":"Radio","offsetHz":0,"bandwidthHz":0,"minBw":0,"maxBw":0,"snapInterval":0,"reference":1,"bandwidthLocked":false,"selected":true}` parses (R11).
  - `HostData.LongNameTruncatedAndFlagged`: a 200-byte name made of 2-byte UTF-8 characters is truncated to 126 bytes (UTF-8 boundary ≤ 127), and `nameTruncated == true`.
  - `HostData.VfoEventUpsertAndRemove`: an event for a new name appends it, an event for an existing name replaces its geometry, and `{"name":"Radio","removed":true}` removes it. Removing an unknown name is a no-op returning true.
  - `HostData.LabelSurvivesUpdate`.
  - `HostData.BandPlanSdrppFormat`: 2 m band 144e6–148e6 type `amateur` with a hint.
  - `HostData.BookmarkDefaultColor`.
  - `HostData.RejectsHostileInput`: depth 10,000, 2 MiB, `"start": 1e400`, start ≥ end, reference 3, `bandwidthHz` −1, 17 VFOs, invalid UTF-8. Each returns false with a message and leaves the output unchanged.
- [ ] **Step 2: Run** `ctest ... -R "^(RingReader|HostData)\."` → FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** → PASS.
- [ ] **Step 5: Commit:** `feat(render): seqlock FFT ring reader and host data parsing`

### Task 6: Device, targets, render thread, lifecycle ABI, golden harness

**Files:**
- Create: `render/src/gpu/device.h/.cpp`, `render/src/gpu/target.h/.cpp`, `render/src/gpu/png_wic.h/.cpp`, `render/src/gpu/constants.h`, `render/src/gpu/renderer.h/.cpp`, `render/tests/support/golden.h/.cpp`, `render/tests/support/offscreen.h`, `render/tests/support/scene.h/.cpp`, `scripts/update-render-goldens.ps1`
- Modify: `render/include/zeesdr_render.h`, `render/src/abi/render_abi.cpp`, `.gitattributes` (`*.png binary`), `render/CMakeLists.txt` (new `zsr_gpu` STATIC and `zsr_abi_static` STATIC libraries; `zeesdr_render` links `zsr_gpu`), `render/tests/CMakeLists.txt` (new `zsr_gpu_tests` exe linking `zsr_gpu` + `zsr_abi_static`, labels `gpu;golden`, compile definition `ZSR_GOLDEN_DIR="${CMAKE_CURRENT_SOURCE_DIR}/golden"`)
- Test: `render/tests/test_device.cpp` (exe `zsr_gpu_tests`, links `zsr_gpu` + `zsr_abi_static`, labels `gpu;golden` for the whole exe, R18), `render/tests/test_abi_lifecycle.cpp` (`zsr_abi_tests`)

**Interfaces:**
- ABI added: `zsr_renderer`, `zsr_target_kind`, `ZSR_ADAPTER_*`, `ZSR_CREATE_DEBUG_LAYER`, `zsr_request(_kind)`, `zsr_cursor`, `zsr_callback`, `zsr_create_desc`, `zsr_create`, `zsr_destroy`, `zsr_resize`, `zsr_set_visible`, `zsr_recover`, `zsr_render_frame`, `zsr_read_pixels`, `zsr_attach_ring`, `zsr_set_center_frequency`, `zsr_set_sample_rate`, `zsr_set_view` (`animate` accepted but ignored until Task 12), `zsr_stats` + `zsr_get_stats` (counts only; GPU fields −1 until Task 14).
- Produces (namespace `zsr::gpu`):
  ```cpp
  struct DeviceBundle { ComPtr<ID3D11Device> dev; ComPtr<ID3D11DeviceContext> ctx; ComPtr<ID2D1Factory1> d2dFactory;
                        ComPtr<ID2D1Device> d2d; ComPtr<IDWriteFactory> dwrite; bool warp; };
  HRESULT createDevice(int adapter, bool debugLayer, DeviceBundle& out);  // FL 11_0, BGRA_SUPPORT
  class Target { public: virtual ~Target(); virtual HRESULT resize(int w, int h, float scale) = 0;
                 virtual ID3D11Texture2D* backbuffer() = 0; virtual HRESULT present(int syncInterval) = 0;
                 virtual HANDLE waitable() = 0; /* null offscreen */ int width() const; int height() const; float scale() const; };
  std::unique_ptr<Target> makeHwndTarget(DeviceBundle&, HWND, int w, int h, HRESULT& hr);    // CreateSwapChainForHwnd
  std::unique_ptr<Target> makePanelTarget(DeviceBundle&, IUnknown* panel, int w, int h, float scale, HRESULT& hr);
      // QI for ISwapChainPanelNative IID 63aad0b8-7c24-40ff-85a8-640d944cc325 (declared locally; spike pitfall 1),
      // CreateSwapChainForComposition, SetSwapChain, SetMatrixTransform(1/scale) on every resize (spike R2)
  std::unique_ptr<Target> makeOffscreenTarget(DeviceBundle&, int w, int h, HRESULT& hr);  // BGRA texture + staging readback
  // swap chains: FLIP_SEQUENTIAL, 2 buffers, B8G8R8A8_UNORM, FRAME_LATENCY_WAITABLE_OBJECT, SetMaximumFrameLatency(1);
  // ResizeBuffers on the render thread after ClearState and releasing views (spike R4); sizes clamped to [1, 16384]
  HRESULT encodePngBgra(const std::wstring& path, const uint8_t* bgra, int w, int h, int stride);  // verifies the returned GUID (pitfall 7)
  HRESULT decodePngBgra(const std::wstring& path, std::vector<uint8_t>& bgra, int& w, int& h);
  struct RenderOptions { bool drawText = true; uint32_t defaultFeatures = /* Task 8 default set */ 0; };
      // drawText false for goldens (P18). Until Task 8 adds zsr_display_settings the renderer draws no optional
      // extras at all (features = 0, split 0.3).
  class Renderer;   // owns DeviceBundle, Target, the render thread (offscreen: none), the pending-state latch,
                    // the input queue, RingReader and the callback; every zsr_* maps to one public method.
                    // Test seams: setOptions(RenderOptions), debugSimulateDeviceLoss(), setSplit(float) (until Task 8).
  gpu::Renderer* zsr::internalRenderer(zsr_renderer*);   // test seam, declared in renderer.h
  ```
- Render thread loop (P11, R14), per iteration:
  1. If the previous iteration presented, wait on the waitable (1000 ms timeout). Otherwise wait on the wake event (auto-reset; `SetEvent` from every state setter and input call) with a 50 ms timeout.
  2. Latch the pending state and poll the ring.
  3. If dirty, render and `Present(k, 0)` (`k = 1` until Task 8's `max_fps`) and note "presented". If not dirty, don't present.
  4. The thread calls `AvSetMmThreadCharacteristicsW(L"Games")` once at start. `DXGI_ERROR_DEVICE_REMOVED`/`RESET` from Present/ResizeBuffers stops rendering and queues `ZSR_REQ_DEVICE_LOST` once (P13). `zsr_recover` recreates the device, target and all GPU resources on the calling thread, then restarts the loop.
- Golden support:
  ```cpp
  struct Image { int w, h; std::vector<uint8_t> bgra; };
  struct CompareResult { double fractionOver; int maxDelta; };
  CompareResult compareImages(const Image& actual, const Image& expected, int channelTolerance);
  void expectMatchesGolden(const Image& actual, const std::string& name);  // P18; ZSR_GOLDEN_DIR = render/tests/golden;
      // ZSR_UPDATE_GOLDENS=1 writes and passes; missing reference fails "missing reference: run scripts/update-render-goldens.ps1";
      // on mismatch writes <build>/golden_out/<name>.actual.png and <name>.diff.png
  struct Offscreen { zsr_renderer* r; explicit Offscreen(int w = 640, int h = 400, float scale = 1.0f); ~Offscreen();
                     void drain(int64_t nowNs);   // zsr_render_frame(nowNs) until fft_frames_ingested stops rising
                                                  // (at most 64 calls; fails the test if it never settles) (R1)
                     Image frame(int64_t nowNs);  // one zsr_render_frame + zsr_read_pixels
                     Layout layout() const; };    // computeLayout for the current size/split/band strip
      // adapter from ZSR_TEST_ADAPTER (default WARP). Defaults (R2): RenderOptions.drawText = false, display
      // features = 0 (via setOptions now; via zsr_set_display once Task 8 exists). Tests turn on what they exercise.
  Image crop(const Image&, const Rect&);   // goldens compare their own layout rect (R2)
  ```
- Scene support: `void feedSceneA(FakeRing&, int rows, uint32_t bins = 4096, double centerHz = 100e6, int firstRow = 0)` (R1, R26). Rows `firstRow .. firstRow + rows − 1`. Span 2.048e6, timestamps every 50 ms from 1e12 ns + row·50 ms. The ring must have `slotCount >= rows` (create `FakeRing(bins, rows)`), and the test calls `drain` before the measured frame. Noise `-100 + 6·(u-0.5)` from splitmix64 seeded with `row*1315423911 + bin`. Carriers: −45 dB at +300 kHz (2 bins), −60 dB over a 20 kHz band at −500 kHz, −72 dB at +700 kHz (1 bin), and a carrier drifting +1 bin per row from −200 kHz at −55 dB.

- [ ] **Step 1: Write failing tests.**
  - `Device.WarpCreates`: FL ≥ 11_0, `warp == true`.
  - `Target.OffscreenClearsToNight`: 64×64 frame with split 0 (`setSplit(0)` now, `zsr_set_display` from Task 8 on) and features 0, no ring attached. Every pixel (B, G, R) = (0x20, 0x10, 0x0B) ± 1. This stays true after Tasks 7–14, because no default pass draws anything without data or features (R2).
  - `Target.HwndPresents`: hidden window, 320×200, WARP; within 5 s `frames_rendered >= 1` and no error. If `DwmIsCompositionEnabled` reports FALSE (possible on the CI runner) and swap-chain creation fails, the test does `GTEST_SKIP() << "DWM composition disabled"`. Any other failure fails (R16).
  - `Target.PanelFakeReceivesSwapChain`: a test COM class implementing `ISwapChainPanelNative` records `SetSwapChain`. Non-null at create, null after `zsr_destroy`.
  - `Target.PanelRejectsWrongInterface`: plain `IUnknown` gives `ZSR_ERR_INVALID_ARG`, last error mentions `ISwapChainPanelNative`.
  - `Target.ZeroSizePausesRendering`: resize to 0×0 gives `ZSR_OK`, and `frames_rendered` doesn't advance in 300 ms. Resizing back resumes it.
  - `Target.OversizeClamped`: resize 20000×100 gives `ZSR_OK`, and the read-back width is 16384.
  - `Device.SimulatedLossRecovers`: offscreen 64×64, split 0, features 0. `debugSimulateDeviceLoss()` triggers exactly one `ZSR_REQ_DEVICE_LOST` callback, and `zsr_render_frame` then returns `ZSR_ERR_DEVICE_LOST`. `zsr_recover` gives `ZSR_OK`, and the next frame clears to Night ± 1.
  - `Device.IdleLoopWakesWithin50ms` (R14): HWND target (same DWM skip rule). After the renderer idles for 300 ms (nothing dirty, so no presents), `zsr_set_view` makes `frames_rendered` advance within 100 ms.
  - `Abi.CreateRejectsBadDesc`: NULL, small `struct_size`, kind 9, HWND NULL, offscreen 0×0.
  - `Abi.OffscreenOnlyCalls`: `zsr_render_frame` on an HWND renderer gives `ZSR_ERR_STATE`.
  - `Abi.ReadPixelsBufferContract`: after one `zsr_render_frame`, NULL buf gives `ZSR_ERR_BUFFER_TOO_SMALL` with `needed == w*h*4`. Before any frame, `zsr_read_pixels` gives `ZSR_ERR_STATE`.
  - `Abi.DestroyFromCallbackIsStateError` (in `test_device.cpp`, so it can use the seam): `debugSimulateDeviceLoss()` triggers the callback, the callback calls `zsr_destroy` (logged, no-op) and `zsr_resize` (`ZSR_ERR_STATE`), and the test then destroys normally.
  - `Abi.SetViewValidates`: NaN or span ≤ 0 gives `ZSR_ERR_INVALID_ARG`.
  - `Golden.CompareMath`: identical gives 0. One pixel off by 50 in 100×100 gives fraction 1e-4 and max 50.
  - `Golden.PngRoundTrip`, through `encodePngBgra`/`decodePngBgra` in a temp dir with a non-ASCII name (`"zsr_ü_测试"`).
- [ ] **Step 2: Run** `ctest ... -R "^(Device|Target|Abi|Golden)\." -E "^Abi\.InTree"` → FAIL.
- [ ] **Step 3: Implement.** The render passes are a single clear to Night for now. `update-render-goldens.ps1 [-Preset all-x64-debug] [-Filter <regex>]` (R18):
  1. Sets `ZSR_UPDATE_GOLDENS=1` and runs `ctest --test-dir build/<preset> -L golden -R <filter> --output-on-failure`.
  2. Exits non-zero if ctest fails or its output contains `No tests were found`.
  3. Then runs `git status --short render/tests/golden`.
- [ ] **Step 4: Run** → PASS. Also run the full render suite 3× with `ctest --repeat until-fail:3 -L gpu`, which shows the thread start and stop paths are not flaky.
- [ ] **Step 5: Commit:** `feat(render): D3D11 device, HWND/panel/offscreen targets, render thread, device-loss recovery, golden harness`

### Task 7: Waterfall history and waterfall pass

**Files:**
- Create: `render/src/gpu/history.h/.cpp`, `render/src/gpu/waterfall_pass.h/.cpp`, `render/shaders/history_ingest_cs.hlsl`, `render/shaders/history_pyramid_cs.hlsl`, `render/shaders/waterfall_ps.hlsl`
- Modify: `render/src/gpu/renderer.cpp`, `render/CMakeLists.txt` (shaders)
- Test: `render/tests/test_waterfall.cpp` (`zsr_gpu_tests`, labels `gpu;golden`), goldens `waterfall_aurora.png`, `waterfall_retuned.png`

**Interfaces:**
- Consumes: `RingReader`/`FrameView` (Task 5), `View`/`clampView`/`minSpanHz` (Task 2), `Layout` (Task 3), `buildLut`/`builtinPalettes` (Task 4).
- Produces:
  ```cpp
  constexpr uint32_t kMaxHistoryWidth = 16384;
  class History { public:
    HRESULT ensure(ID3D11Device*, uint32_t bins, uint32_t rows);   // reallocates (and clears) when width/rows change (P4, P6)
    void    ingest(ID3D11DeviceContext*, const FrameView&, int reduction);  // uploads floats (dynamic StructuredBuffer<float>,
            // max_bins), dispatches history_ingest_cs (row write, reduction when bins > width) + history_pyramid_cs for the row
    void    rebuildPyramid(ID3D11DeviceContext*, int reduction);  // all rows, on reduction change (P5)
    void    setCenter(double centerHz);    // re-uploads per-row offsets (P7) relative to the display centre (P7a)
    void    clear();                       // marks every row invalid (Night); head becomes invalid
    uint32_t width() const, rows() const;
    int64_t head() const;                  // index of the NEWEST WRITTEN row, -1 while empty (R9; P8 relies on it)
    int64_t rowTimestampNs(uint32_t ageRows) const;   // ageRows 0 = head
    double  rowIntervalSec() const;        // P8 EMA
    ID3D11ShaderResourceView* level(int i) const; int levels() const; ID3D11ShaderResourceView* rowMeta() const;
    ID3D11ShaderResourceView* latestFrame() const;    // the full-resolution dynamic StructuredBuffer<float> of the last
    uint32_t latestBins() const; };                   // ingested frame (R8); valid until the next ingest (WRITE_DISCARD)
  class WaterfallPass { public: HRESULT init(ID3D11Device*); void draw(ID3D11DeviceContext*, const History&,
       const View&, double bandCenterHz, const Rect& waterfall, float minDb, float maxDb, float contrast,
       ID3D11ShaderResourceView* lut, int64_t nowNs); };
  ```
- `waterfall_ps` algorithm (bodies are left to the implementer):
  - For each pixel, compute the frequency interval of the pixel column.
  - For each history row: compute the row's column coordinate from its meta (offset relative to the current centre, span), and `cpp = pixelHz / rowSpan * width`. Use level `clamp(floor(log2(cpp)), 0, levels-1)`. Level 0 with `cpp < 1` uses linear interpolation between columns; higher levels combine 2 texels with max (peak) or mean (average).
  - Outside a row's band, or on an invalid row, output Night.
  - Vertical: `R(y)` per P8, blended linearly between the two rows.
  - Colour: `t = saturate((db - min) / (max - min))`, then `t = pow(t, contrast)`, then sample the LUT.
  - Levels come from manual settings until Task 8. Default: −110 / −30.
- Compute writes: `history_ingest_cs` and `history_pyramid_cs` only **write** UAVs. They read the frame buffer and the previous pyramid level through SRVs, and never load from an R16_FLOAT UAV (FL 11_0 typed-UAV-load rule, R13).
- Renderer:
  - On `generationChanged()`, or a frame whose `bins` differs from the history's bins (the engine changes `bins` without reallocating when the FFT shrinks), call `History::clear()` + `ensure()` (Review Focus 1). `zsr_attach_ring` replaces the reader.
  - Each ingested frame is handed to later passes through `latestFrame()` before the next `ingest` overwrites it (Task 9 calls `SpectrumPass::accumulate` there).
  - Display centre and band span follow P7a (R10): the host-set values from `zsr_set_center_frequency`/`zsr_set_sample_rate` once set, else the latest frame's `center_hz`/`sample_rate`. A change of the display centre calls `History::setCenter`.

- [ ] **Step 1: Write failing tests.** Setup for every test: Offscreen 640×400, split 0.3, features 0, drawText false. The scene ring is `FakeRing(bins, rows)` (slots ≥ rows), and the test calls `drain` before the measured frame (R1). Frames are rendered at `now = lastTs + 100 ms`, so `p = 1`. Goldens compare `crop(img, layout().waterfall)` only (R2).
  - `Waterfall.GoldenAurora`: `feedSceneA` 300 rows, `expectMatchesGolden(crop, "waterfall_aurora")`. `history` has 300 valid rows (the 300th row from the top is a scene row, row 301 is Night).
  - `Waterfall.NewestRowAtTop`: with `head()` = the newest written row (R9), the pixel at the +300 kHz column, first waterfall row, is brighter than noise by a luminance difference > 0.3. No Night row appears at the top.
  - `Waterfall.SubRowScroll`: at `p = 0.5` the image equals neither `p = 0` nor `p = 1`, and the top row's luminance lies between them.
  - `Waterfall.StopsScrollingWhenFramesStop`: frames at now+1 s and now+10 s are identical (`fractionOver == 0`).
  - `History.BinCountChangeResetsHistory`: 4096-bin frames, then `bumpGeneration` + re-attach to a new 1024-bin ring gives history width 1024 and invalid rows below the new ones (Night pixels). The debug-layer leg creates the renderer with `ZSR_CREATE_DEBUG_LAYER` and asserts no D3D error. `d3d11_3SDKLayers.dll` is absent locally and on CI, so that leg logs `[debug layer unavailable]` and skips (R23). That is an expected skip, and the leg is in the [HW] batch.
  - `History.BinCountChangeWithoutReallocation` (R23): the same FakeRing (same generation, `maxBins` 4096) writes 4096-bin frames, then 1024-bin frames. History width becomes 1024, the old rows are cleared, and there's no read past the new width.
  - `History.WideFftDecimatedTo16384`: 65536-bin frames give `history_width == 16384`.
  - `Waterfall.PeakKeepsOneBinCarrier`: at 65536 bins, full span, 640 px, a 1-bin −50 dB carrier column has luminance > noise + 0.25 with peak reduction, and less than that with average (the internal setter `setReduction` until Task 8).
  - `Waterfall.GoldenRetuned` (R10): `feedSceneA(ring, 150, 4096, 100e6, 0)`, drain, `zsr_set_center_frequency(100.5e6, 0)`, `feedSceneA(ring, 150, 4096, 100.5e6, 150)`, drain. The result is `waterfall_retuned`: the old rows are shifted 500 kHz left, and the right part of them is Night.
  - `Waterfall.DisplayCentreFallsBackToFrame` (R10): with no `zsr_set_center_frequency` call, frames at centre 100.5e6 render the +300 kHz carrier at the same x as `GoldenAurora`.
- [ ] **Step 2: Run** `ctest ... -R "^(Waterfall|History)\."` → FAIL (missing goldens for golden tests, the rest fail).
- [ ] **Step 3: Implement.** Generate the goldens with `scripts/update-render-goldens.ps1 -Filter "^(Waterfall|History)\."`, **open each PNG with the Read tool**, and check it shows what the test describes before committing it.
- [ ] **Step 4: Run** → PASS (without the update env). Rerun Task 6's `Target.OffscreenClearsToNight` and `Device.SimulatedLossRecovers`, which still pass.
- [ ] **Step 5: Commit:** `feat(render): R16_FLOAT history ring with compute ingest, reduction pyramid, sub-row scrolling waterfall`
- [ ] **Step 6: CI check (R16).** Push `phase1b` and watch the run. The waterfall goldens must pass on the CI WARP (OS 26100) within the P18 tolerance. If they fail, download the `golden_out` upload, compare, and fix the cause. Regenerate only if the difference is WARP rasterisation noise, and say so in the commit message.

### Task 8: Display settings, palette ABI, auto-levels wiring, frame cap

**Files:**
- Modify: `render/include/zeesdr_render.h`, `render/src/abi/render_abi.cpp`, `render/src/gpu/renderer.h/.cpp`
- Test: `render/tests/test_abi_display.cpp` (`zsr_abi_tests`), `render/tests/test_levels_gpu.cpp` (`zsr_gpu_tests`, `gpu;golden`), golden `waterfall_autolevels.png`

**Interfaces:**
- ABI added: `ZSR_REDUCE_*`, `ZSR_THEME_*`, `ZSR_FEAT_*`, `zsr_display_settings`, `zsr_display_defaults`, `zsr_set_display`, `zsr_palette_count`, `zsr_palette_name`, `zsr_import_palette_json`.
- Defaults: palette 0 (Aurora), auto_levels 1, min −110, max −30, contrast 1.0, reduction PEAK, split 0.3, features `GLOW|FILL|PEAK_HOLD|TIME_TICKS|VIGNETTE|BAND_STRIP|BOOKMARKS|CROSSHAIR`, spectrum_averaging 0.3, peak_hold_decay_db_s 10, max_fps 0, theme DARK.
- Validation fails with `ZSR_ERR_INVALID_ARG` and applies nothing: palette outside `[0, count)`, `min >= max` or non-finite, contrast outside [0.25, 4], split neither 0 nor in [0.1, 0.8], averaging outside [0, 0.95], decay outside [0, 200], max_fps outside [0, 1000], theme not 0/1, unknown feature bits.
- At most 32 imported palettes per renderer. The 33rd gives `ZSR_ERR_STATE`. Imports are not persisted (the host re-imports).
- Auto-levels: `AutoLevels::update` runs on each ingested frame over the bins inside the current view. Its `Levels` replace min/max when `auto_levels == 1`.
- A reduction change calls `History::rebuildPyramid`, which rebuilds levels ≥ 1 from level 0. For FFTs above 16384 bins, level 0 was reduced at ingest with the old mode, so only rows ingested after the change are exact (R29). The handoff documents this.
- `max_fps` (R14): `k = max_fps == 0 ? 1 : min(ceil(refresh / max_fps), 4)`, and the loop calls `Present(k, 0)`. The refresh rate comes from `DwmGetCompositionTimingInfo` (60 Hz if it fails). The waitable is waited on only after an iteration that presented (Task 6 loop).
- Internal accessor (R15): `const zsr_display_settings& gpu::Renderer::displaySettings() const` returns the latched settings for tests.
- `Offscreen` (test support) now applies its defaults through `zsr_set_display` (`zsr_display_defaults`, then `features = 0`, R2), and the `setSplit` seam from Task 6 is removed in favour of `split`.

- [ ] **Step 1: Write failing tests.** Golden and pixel tests use the Offscreen defaults (features 0, drawText false) and compare `crop(img, layout().waterfall)`.
  - `AbiDisplay.DefaultsAsDocumented`: every default field.
  - `AbiDisplay.RejectsInvalid`: one case per rule, each returning `ZSR_ERR_INVALID_ARG` with a last error that names the field.
  - `Levels.RejectedDisplayLeavesStateUnchanged` (R15, in `zsr_gpu_tests`): set valid settings S, then for each invalid case (a copy of S with one bad field, plus one case with a valid palette change *and* a bad contrast) call `zsr_set_display`. Afterwards `internalRenderer(r)->displaySettings()` equals S field by field.
  - `AbiDisplay.PaletteNames`: count 7, `zsr_palette_name(0)` = `"Aurora"`, `(6)` = `"Cividis"`, buffer contract as in the engine.
  - `AbiDisplay.ImportReturnsNewIndex`: SDR++ colormap gives index 7, name `"Classic"`.
  - `AbiDisplay.ImportRejectsHostile`: gives `ZSR_ERR_PARSE` with a message, count still 7.
  - `Levels.PaletteChangeRecoloursWholeHistoryNextFrame`: same scene, Aurora then Grayscale. The next frame is grey over the whole waterfall (R == G == B ± 1 for all waterfall pixels), as in spike check (e).
  - `Levels.GoldenAutoLevels`: scene A with noise shifted to −80 gives `waterfall_autolevels`, with the noise floor dark like at −100.
  - `Levels.ReductionChangeRebuildsPyramid` (R29, with 16384 bins, so level 0 is raw): ingest scene rows with a 1-bin −50 dB carrier under AVERAGE, then switch to PEAK without new frames. At full span, 640 px, the carrier column of the *old* rows rises to luminance > noise + 0.25.
  - `Levels.ContrastChangesMidtones`: contrast 2.0 makes a −70 dB pixel (t = 0.5 at −110/−30 manual) darker than at 1.0, and leaves −110 and −30 pixels unchanged (± 1).
  - `Levels.MaxFpsSyncInterval` (R14): with a test hook reporting refresh 180 Hz, `max_fps` 90 gives k = 2, 60 gives 3, 30 gives 4 (capped), and 0 gives 1 (read through an internal `presentInterval()` accessor).
- [ ] **Step 2: Run** `ctest ... -R "^(AbiDisplay|Levels)\."` → FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** → PASS (golden checked by eye as in Task 7).
- [ ] **Step 5: Commit:** `feat(render): display settings and palette ABI, auto-levels, regular-cadence frame cap`

### Task 9: Spectrum pass

**Files:**
- Create: `render/src/gpu/spectrum_pass.h/.cpp`, `render/shaders/spectrum_accum_cs.hlsl`, `render/shaders/spectrum_columns_cs.hlsl`, `render/shaders/spectrum_ps.hlsl`, `render/shaders/persistence_cs.hlsl`
- Modify: `render/src/gpu/renderer.cpp`
- Test: `render/tests/test_spectrum.cpp` (`gpu;golden`), goldens `spectrum_default.png`, `spectrum_persistence.png`, `spectrum_light.png`

**Interfaces:**
- Consumes: `History::latestFrame()` / `latestBins()` (Task 7: the full-resolution frame buffer, valid until the next ingest) and `dbTicks`/`frequencyTicks` (Task 3).
- Produces:
  ```cpp
  class SpectrumPass { public: HRESULT init(ID3D11Device*); HRESULT ensure(ID3D11Device*, uint32_t bins, const Rect& spectrum);
    void accumulate(ID3D11DeviceContext*, ID3D11ShaderResourceView* frame, uint32_t bins, float averaging, float decayDbS, double dtSec);
        // per FFT frame, called by the renderer right after History::ingest with History::latestFrame() (R8)
    void columns(ID3D11DeviceContext*, const View&, double bandSpanHz, uint32_t bins, const Rect&);   // per display frame
    void updatePersistence(ID3D11DeviceContext*);       // per FFT frame when the feature is on
    void draw(ID3D11DeviceContext*, const Rect&, float lowDb, float highDb, uint32_t features, int reduction, int theme,
              ID3D11ShaderResourceView* lut, float dpiScale,
              std::span<const float> gridX, std::span<const float> gridY);   // grid pixel positions computed on the CPU
              // from frequencyTicks (min spacing 90 DIP) and dbTicks (30 DIP) (R26)
    void resetPersistence(); };
  ```
- Buffers (R13): avg and peak are `RWStructuredBuffer<float>` of `bins`, and the columns are a `RWStructuredBuffer<float4>`. Persistence is an **R32_FLOAT** `RWTexture2D<float>` (read-modify-write is legal on FL 11_0 only for R32 typed UAVs).
- Values:
  - avg/peak: on the first frame `avg = new`, then `avg = α·avg + (1-α)·new`, and `peak = max(peak - decay·dt, avg)`.
  - Columns: `float4(max, min, mean, peakMax)` per pixel; linear interpolation when there is less than 1 bin per px.
  - Line value: max (peak reduction) or mean (average reduction). The line is the distance-to-polyline over the neighbouring columns (x−1, x, x+1). Width 1.5 DIP, Signal cyan `#22D3EE` (dark) or `#0E7490` (light).
  - Glow: `0.35·exp(-(d/6 DIP)²)`.
  - Fill below the line: LUT colour at that pixel's dB level, alpha fading 0.55 → 0.15 from the line to the bottom.
  - Peak hold: 1 DIP, Warm white at alpha 0.5.
  - Grid: horizontal at dB ticks (min spacing 30 DIP) and vertical at frequency ticks (min spacing 90 DIP), white at alpha 0.06 (dark) or black at 0.08 (light).
  - Vertical range: P22.
  - Persistence: an R32_FLOAT texture the size of the spectrum. Each FFT frame multiplies it by 0.92 and adds 0.125 along the trace. It is drawn through the LUT with alpha `saturate(density)` and replaces the fill. A view change or resize resets it.
  - Background: Night (dark) or `#F8FAFC` (light, P21).

- [ ] **Step 1: Write failing tests.** Setup: Offscreen defaults (features 0, drawText false). Each test enables only the features it names. Scenes use `FakeRing(bins, rows)` + `drain` (R1). Spectrum goldens compare `crop(img, layout().spectrum)` only (R2). Tests that read dB from line y set `auto_levels = 0`, `min_db −110`, `max_db −30`, so the P22 range is fixed at [−118, −10] (R28).
  - `Spectrum.GoldenDefault`: features `GLOW|FILL|PEAK_HOLD`, scene A 60 rows, gives `spectrum_default`.
  - `Spectrum.LineCrossesCarrierPeak` (manual levels): in the +300 kHz column, a cyan-dominant pixel lies within 3 px of `y(−45 dB)`.
  - `Spectrum.PeakHoldDecays` (manual levels, `PEAK_HOLD`, decay 10 dB/s): after the carrier is removed, the peak line is at −45 dB, then 10 dB lower 1 s later (±1.5 dB, measured via line y).
  - `Spectrum.AveragingSmoothsNoise`: the standard deviation of line y across noise columns is lower with averaging 0.9 than with 0.
  - `Spectrum.GoldenPersistence`: feature `PERSISTENCE` only, 60 rows, gives `spectrum_persistence`. The trace region has non-background pixels, and the fill is absent.
  - `Spectrum.GoldenLightTheme`: theme LIGHT, `GLOW|FILL`, gives `spectrum_light`. The background pixel at the top-left of the spectrum is `#F8FAFC` ± 1.
  - `Spectrum.HiddenWhenSplitZero` (R22): split 0 with band strip gives `layout().freqAxis.y == 0` and `layout().waterfall.y == 36`, and no cyan-dominant pixel (G and B > R + 60) in rows 0–19.
  - `Spectrum.FullResolutionWhenZoomed`: 65536 bins zoomed to 2048 bins over 640 px resolves two 1-bin carriers 8 bins apart as two maxima.
- [ ] **Step 2: Run** `ctest ... -R "^Spectrum\."` → FAIL.
- [ ] **Step 3: Implement**, then generate the goldens with `scripts/update-render-goldens.ps1 -Filter "^Spectrum\."` and check each one by eye. The waterfall goldens from Tasks 7–8 must still pass unchanged (they crop the waterfall rect, and features 0 adds no extras there).
- [ ] **Step 4: Run** → PASS.
- [ ] **Step 5: Commit:** `feat(render): spectrum line with glow, gradient fill, averaging, peak hold, phosphor persistence`

### Task 10: Post-processing and overlays (no text)

**Files:**
- Create: `render/src/gpu/post_pass.h/.cpp`, `render/shaders/blur_ps.hlsl`, `render/shaders/composite_ps.hlsl`
- Modify: `render/include/zeesdr_render.h`, `render/src/abi/render_abi.cpp`, `render/src/gpu/renderer.cpp`
- Test: `render/tests/test_overlays.cpp` (`gpu;golden`), `render/tests/test_abi_hostdata.cpp` (`zsr_abi_tests`), goldens `overlay_vfo.png`, `overlay_bloom.png`, `overlay_bands.png`

**Interfaces:**
- ABI added: `zsr_set_vfos_json`, `zsr_apply_vfo_event_json`, `zsr_set_vfo_label`, `zsr_set_bookmarks_json`, `zsr_set_band_plan_json`. Each parses with Task 5's functions. A parse failure gives `ZSR_ERR_PARSE` (state unchanged), an unknown VFO in `zsr_set_vfo_label` gives `ZSR_ERR_NOT_FOUND`, and a label longer than 32 bytes gives `ZSR_ERR_INVALID_ARG`.
- Produces:
  ```cpp
  class PostPass { public: HRESULT ensure(ID3D11Device*, int w, int h);   // scene RT R16G16B16A16_FLOAT + 5-level half-res chain
    ID3D11RenderTargetView* sceneRtv();
    void blurChain(ID3D11DeviceContext*);                 // 13-tap downsample, tent upsample
    void composite(ID3D11DeviceContext*, ID3D11RenderTargetView* backbuffer, const CompositeInputs&); };
  struct VfoBand { float x0, x1, refX; uint32_t accent; bool selected, locked; };   // R26; x0 == x1 for a zero-width VFO
  struct Band { float x0, x1; uint32_t rgba; };
  struct CompositeInputs { Layout layout; uint32_t features; float dpiScale;
    std::vector<VfoBand> vfoBands /* <= 16 */; std::vector<Band> bandSegments;
    std::vector<float> bookmarkX; std::vector<uint32_t> bookmarkRgba; std::vector<float> tickRowsY; };
  ```
- A VFO with `bandwidthHz == 0` (the engine's default before a module sets it, R11) draws only its reference line, with no frosted fill, edges or handles.
- Composite, in order:
  1. Scene, plus bloom (when on): bright-pass luminance > 0.75, intensity 0.25.
  2. For each VFO across spectrum + freq axis + band strip + waterfall: frosted fill `lerp(base, blurLevel2, 0.85)·0.82 + accent·0.18`, with 1 DIP edge lines (accent at alpha 0.9).
  3. Selected VFO: a reference line, 1 DIP Warm white at alpha 0.8.
  4. Bandwidth handles: 2×24 DIP pills, centred vertically in the spectrum, on both edges (hidden when `bandwidthLocked`).
  5. Band-strip segments in `bandTypeColor` at alpha 0.7.
  6. Bookmarks: 1 DIP lines in the bookmark colour at alpha 0.5, spectrum only.
  7. Time-tick lines: 1 px white at alpha 0.07, at rows whose timestamp crosses a multiple of `timeTickIntervalSec`, using 80 DIP spacing.
  8. Bottom vignette over the lowest 20 % of the waterfall: `smoothstep` darkening to ×0.75 at the bottom edge.
  9. Splitter line: 1 DIP Deep `#141B33`.
- VFO accent = `vfoAccent(index in list order)`.

- [ ] **Step 1: Write failing tests.** Setup: Offscreen defaults (features 0, drawText false), scenes `FakeRing(bins, rows)` + `drain` (R1). Overlay goldens compare the whole frame, with only the features each test names (R2).
  - `Overlay.GoldenVfo`: features 0, scene A 120 rows, VFO JSON `[{"name":"Radio","offsetHz":300000,"bandwidthHz":200000,"minBw":1000,"maxBw":400000,"snapInterval":100000,"reference":1,"bandwidthLocked":false,"selected":true}]`, gives `overlay_vfo`.
  - `Overlay.ReferencePointDrawnFromOffset`: `reference` 0 with offset 300 kHz, bw 100 kHz puts the band's left edge at `hzToPx(300k)` ±1 px and the right edge at `hzToPx(400k)`.
  - `Overlay.ZeroWidthVfoDrawsReferenceLineOnly` (R11): `bandwidthHz 0, maxBw 0` gives a single 1-DIP column at `hzToPx(offset)` differing from a no-VFO render, and no other column differs.
  - `Overlay.LockedVfoHasNoHandles`: with `bandwidthLocked true`, the 2×24 DIP handle boxes at both edges equal a render where the handle drawing is skipped (pixel-identical). With `false` they differ.
  - `Overlay.GoldenBloom`: features `BLOOM`, gives `overlay_bloom`. Pixels 4 px beside the −45 dB carrier are brighter than without bloom.
  - `Overlay.GoldenBands`: features `BAND_STRIP`, `feedSceneA(ring, 120, 4096, 145e6)` + `zsr_set_center_frequency(145e6, 0)` (R26), band plan from `tools/zeesdr-waterfall-demo/data/sample_bandplan.json`, gives `overlay_bands`. The sample file, created here, has about 9 segments: 87.5–108 MHz broadcast, 118–137 aviation, 144.0–144.4 amateur ("2 m weak signal"), 144.4–146 amateur ("2 m", hint "hams use FM here, try NFM 12.5 kHz" from §7.3), 146–148 amateur, 156–162 marine, 430–440 amateur. So the 144.4 MHz boundary is visible in the 145 MHz view.
  - `Overlay.VignetteDarkensBottom`: features `VIGNETTE`. The mean luminance of the bottom waterfall row is ≤ 0.8 × that of the row at 70 % height, and rows above 80 % height are unchanged versus features 0.
  - `AbiHostData.VfoEventRemoves`: after `{"name":"Radio","removed":true}` no frosted band remains (the pixel equals a no-VFO render).
  - `AbiHostData.ParseErrorKeepsState`: set a valid VFO list, then pass invalid JSON. That gives `ZSR_ERR_PARSE`, and the frame still matches the valid-list render.
  - `AbiHostData.LabelUnknownVfo`.
- [ ] **Step 2: Run** `ctest ... -R "^(Overlay|AbiHostData)\."` → FAIL.
- [ ] **Step 3: Implement.** `sample_bookmarks.json` is created here too (3 bookmarks inside the demo synth band of Task 15: 99.9 MHz, 100.2 MHz, 100.35 MHz). Generate the goldens with `scripts/update-render-goldens.ps1 -Filter "^Overlay\."`.
- [ ] **Step 4: Run** → PASS (goldens checked by eye). Every Task 6–9 golden and pixel test still passes unchanged.
- [ ] **Step 5: Commit:** `feat(render): bloom, frosted VFO overlays, band strip, bookmarks, time ticks, vignette`
- [ ] **Step 6: CI check (R16).** Push `phase1b` and watch the run. All goldens pass on CI WARP, or the cause is fixed as in Task 7 Step 6.

### Task 11: Text layer and crosshair readout

**Files:**
- Create: `render/src/gpu/text_layer.h/.cpp`
- Modify: `render/include/zeesdr_render.h`, `render/src/abi/render_abi.cpp`, `render/src/gpu/renderer.cpp`, `render/src/gpu/history.h/.cpp` (1-texel readback)
- Test: `render/tests/test_text.cpp` (`gpu`)

**Interfaces:**
- ABI added: `zsr_pointer_kind`, `zsr_device`, `ZSR_MOD_*`, `zsr_pointer_event`, `zsr_pointer` (validated and queued; this task uses only the cursor position, MOVE/LEAVE), `zsr_cursor_readout`, `zsr_get_cursor_readout`.
- Produces:
  ```cpp
  class TextLayer { public: HRESULT init(const DeviceBundle&);  // resolves "Segoe UI Variable Text"/"Segoe UI" and "Cascadia Mono"/"Consolas"
    HRESULT bindTarget(ID3D11Texture2D* backbuffer);            // D2D bitmap on the DXGI surface; rebound after resize
    void draw(const TextFrame&);                                // BeginDraw/EndDraw; D2DERR_RECREATE_TARGET -> device lost path
    void drawAxes(ID2D1DeviceContext*, const Rect& freqAxis, const std::vector<Tick>& freqTicks, const Rect& timeColumn,
                  const std::vector<std::pair<float, std::string>>& timeLabels, int theme, float dpiScale);
        // the one implementation of frequency-axis and time labels; draw() uses it, and Task 13's snapshot reuses it (R38)
    std::wstring monoFamily() const; std::wstring uiFamily() const;
    // PlacedRects is declared in core/layout.h (Task 3) so core/interaction.h never includes gpu headers
    const PlacedRects& placed() const; };                          // last frame's hit rects (used by Interaction, Task 12)
  struct TextFrame { Layout layout; float dpiScale; int theme; std::vector<Tick> freqTicks, dbTicks;
    std::vector<std::pair<float, std::string>> timeLabels; struct Chip { float x; std::string text; uint32_t accent; };
    std::vector<Chip> vfoChips, bookmarkChips; std::vector<std::pair<Rect, std::string>> bandLabels;
    bool crosshair; float cx, cy; std::vector<std::string> readoutLines; bool hoverCard; std::string cardTitle, cardHint; };
  ```
- Text and styles:
  - Labels are 12 DIP (UI font). Numbers, the chip and the readout are 12 DIP Cascadia Mono. Text colour is `#E5E7EB` (dark) or `#1F2937` (light).
  - Layout cache: an LRU of 512 `IDWriteTextLayout`s keyed by (text, font, maxWidth).
  - Frequency labels are centred on their ticks in the freq axis and skipped on overlap. dB labels are left-aligned at x = 4 DIP. Time labels are local `HH:MM:SS` (QPC mapped to system time at start), at the left edge of their tick lines.
  - Band names are drawn inside segments only when they fit.
  - Bookmark chips sit in a row at waterfall.top + 4 DIP: radius 6 DIP, background Deep at alpha 0.85, 1 DIP border in the bookmark colour. They stagger into at most 2 rows, and the rest are hidden.
  - VFO chip text is `formatChip(label, centre + offsetHz, bw)`. It sits at the top of the spectrum, centred on the passband, with an accent border, and is clamped inside the spectrum rect.
  - Crosshair: 1 px lines, white at alpha 0.35. The readout card sits 12 DIP from the cursor and flips to stay inside the target. Its lines are `formatReadoutFrequency`, `"%.1f dB"` and `formatSecondsAgo` (waterfall only).
  - Hover card: band name, hint and a "Tune here" button.
- Readout: spectrum dB comes from the CPU copy of the latest frame (interpolated at the cursor frequency). Waterfall dB comes from a 1-texel `CopySubresourceRegion` of history level 0 into a staging texture, mapped on the next frame (1 frame latency, no stall). `seconds_ago = (now - rowTimestamp) / 1e9`.

- [ ] **Step 1: Write failing tests.** Setup: Offscreen with **`drawText = true` set explicitly** (the helper's default is false, R2) and `CROSSHAIR` where the readout card is checked. Scenes use `FakeRing(4096, 120)`, `feedSceneA` 120 rows and `drain` before measuring (R1).
  - `Text.FamiliesResolved`: mono ∈ {`Cascadia Mono`, `Consolas`}, UI ∈ {`Segoe UI Variable Text`, `Segoe UI`} (the Global's "Segoe UI Variable" is this family, R34).
  - `Text.FrequencyLabelsDrawn`: in each tick label's expected box (from `frequencyTicks`), more than 20 pixels have luminance > 0.6, and no such pixels exist with `drawText = false`.
  - `Text.ChipClampedInsideSpectrum`: a VFO at the band edge has its `placed().vfoChip` inside `layout.spectrum`.
  - `Text.ReadoutInWaterfall`: pointer MOVE (via `zsr_pointer`, kind MOVE) to the +300 kHz column, row 40 (120 rows ingested, so row 40 holds scene data), then 2 frames give region 2, `hz` within one px-width of 100.3e6, `db` within 3 dB of −45, and `seconds_ago` within 0.1 s of `40 · 0.05 + (now − lastTs)`.
  - `Text.ReadoutInSpectrum`: region 1, db within 3 dB.
  - `Text.ReadoutNoneOutside`: LEAVE gives region 0.
  - `Text.ResizeRebindsTarget`: resize and render twice, no error.
- [ ] **Step 2: Run** `ctest ... -R "^Text\."` → FAIL.
- [ ] **Step 3: Implement.** Pointer events are only queued and recorded as the cursor position here. Interaction comes in Task 12.
- [ ] **Step 4: Run** → PASS.
- [ ] **Step 5: Commit:** `feat(render): DirectWrite text layer, chips, axes, crosshair readout`

### Task 12: Interaction

**Files:**
- Create: `render/src/core/interaction.h/.cpp`
- Modify: `render/include/zeesdr_render.h`, `render/src/abi/render_abi.cpp`, `render/src/gpu/renderer.cpp`
- Test: `render/tests/test_interaction.cpp` (`zsr_unit_tests`), `render/tests/test_abi_input.cpp` (`zsr_abi_tests`)

**Interfaces:**
- ABI added: `zsr_manipulation`, `zsr_key`. `zsr_pointer` (Task 11) now drives `Interaction`, and `zsr_set_view(..., animate)` is honoured.
- Produces:
  ```cpp
  struct Request { int kind; std::string vfo; double a = 0, b = 0; };    // kind = zsr_request_kind
  struct InputContext { double centerHz, bandSpanHz; uint32_t bins; Layout layout; float dpiScale;
    const std::vector<VfoInfo>* vfos; const std::vector<Bookmark>* bookmarks; const std::vector<BandSegment>* bands;
    PlacedRects placed; double doubleClickSec; double doubleClickPx; float split; };
  class Interaction { public:
    void pointer(const zsr_pointer_event&, const InputContext&, std::vector<Request>& out);
    void manipulation(float scale, float dx, float cx, float cy, const InputContext&, std::vector<Request>& out);
    void key(int vk, bool down, uint32_t mods, const InputContext&, std::vector<Request>& out);
    void setHostView(View v, bool animate);          // never echoes a VIEW request
    void setHostVfos(const std::vector<VfoInfo>&);   // VFO offsets spring to new values (tune transitions)
    View tick(double nowSec, const InputContext&, std::vector<Request>& out);  // animations + inertia; at most one
         // VIEW request per tick, and always one with the final view when motion settles
    View view() const; double displayedVfoOffset(const std::string& name) const; float split() const;
    struct Hover { int region; float x, y; int bandIndex; bool overTuneButton; } hover() const; };
  ```
- Behaviour (P14, P15):
  - Wheel zooms around the cursor (animated). Shift+wheel and HWHEEL pan.
  - A left drag in empty spectrum or waterfall pans, with inertia on release (mouse/touchpad). Touch pans the same way.
  - A left drag on a VFO body emits `VFO_OFFSET`, at most once per tick plus the final value on UP. Dragging an edge emits `VFO_BANDWIDTH` (a = bw, b = offset from `dragEdge`), also coalesced. The renderer previews locally during either drag.
  - A double-click (in the spectrum or the waterfall, not on a chip or VFO edge) emits `TUNE` for the selected VFO (or `""`) with `a = centre + pxToHz(x)`.
  - A click on a bookmark chip emits `TUNE` with the bookmark's Hz. Hovering the band strip shows the card, and a click on "Tune here" emits `TUNE` with the band centre.
  - Dragging the splitter changes the split locally and emits `SPLIT` on UP. The split is clamped to [0.1, 0.8] (the range `zsr_set_display` accepts), so the host can echo it back unchanged.
  - Wheel and pinch zooms call `ViewAnimator::setTarget(target, anchorFraction = cursorX / width)` (R33), so the frequency under the cursor stays fixed during the animation, not only at its end.
  - A VFO with `nameTruncated` (Task 5, R27) is drawn and hit-tested for the hover cursor, but drags and double-clicks on it emit no request. A double-click falls back to the selected VFO only if that VFO's name isn't truncated, else it emits nothing.
  - `CURSOR` is emitted only on a change: SIZE_WE over VFO edges, GRAB while dragging, SIZE_NS over the splitter, HAND over chips and the button, CROSS elsewhere.
  - Keys: VK_LEFT/VK_RIGHT pan 10 %, VK_OEM_PLUS/VK_ADD zoom ×0.8, VK_OEM_MINUS/VK_SUBTRACT zoom ×1.25.
  - `manipulation`: scale around the centroid plus translate.
  - CANCEL ends a drag without inertia and without a final request.
- Renderer: Interaction runs on the render thread at frame start. The requests are delivered through the callback after the frame is submitted, with no lock held.

- [ ] **Step 1: Write failing tests.** Pure, with `InputContext` 1000×800, band 2.048e6, centre 100e6, bins 65536. Fixture VFO (R17): `{"name":"Radio","offsetHz":0,"bandwidthHz":200000,"minBw":1000,"maxBw":400000,"snapInterval":100000,"reference":1,"bandwidthLocked":false,"selected":true}`. The wheel and pinch tests start from the full band. The pan, fling and key-pan tests first call `setHostView({0, 0.5e6}, false)`, because at the full band every pan clamps to 0.
  - `Interaction.WheelZoomsAroundCursor`: WHEEL +120 at x=750, then ticks for 300 ms, gives `view().spanHz == 1.6384e6 ± 1` with the cursor frequency fixed (±1 Hz) **at every tick**, not only at the end (R33). The last VIEW request equals `view()`.
  - `Interaction.DragPansThenFlings`: view {0, 0.5e6}. DOWN at 500, MOVE to 400 over 100 ms in 10 ms steps, UP. At release the offset has moved by `+100 · 0.5e6/1000 = +50 kHz` (± 1 Hz). Motion continues (offset > +50 kHz after 100 ms of ticks), then settles, with at most one VIEW per tick.
  - `Interaction.SmallMoveIsNotDrag`: 3 px gives no VIEW.
  - `Interaction.DoubleClickTunesSelectedVfo`: two clicks at x=600 within 0.3 s give `TUNE{"Radio", 100e6 + pxToHz(600)}`.
  - `Interaction.DoubleClickNoVfoTunesCentre` (vfo `""`).
  - `Interaction.EdgeDragChangesBandwidth`: drag the High edge (from x = `hzToPx(+100k)`) right by 50 kHz worth of px (full band: 50000 · 1000 / 2.048e6 ≈ 24.4 px) gives a final `VFO_BANDWIDTH{a, b=0}` with `a` within ±4.1 kHz of 300000 (1 px of pointer rounding, 2.048 kHz, doubled for a centre-referenced edge). Dragging 300 kHz worth gives a = 400000 (maxBw clamp).
  - `Interaction.BodyDragMovesVfo`: 100 px gives `VFO_OFFSET{a = 100 · hzPerPx}`.
  - `Interaction.LockedBandwidthHasNoHandles`: with `bandwidthLocked true`, a DOWN at the high-edge x followed by a drag emits `VFO_OFFSET` (body), never `VFO_BANDWIDTH`.
  - `Interaction.TruncatedNameSendsNoRequests` (R27): a VFO with `nameTruncated` gives no request on body drag or double-click.
  - `Interaction.PinchZoomsAroundCentroid`: scale 2 at cx=250 halves the span and keeps the frequency at 250 fixed.
  - `Interaction.HostViewAnimatesWithoutEcho`: `setHostView(animate)` reaches the target within 180 ms ±2 % and emits no VIEW request.
  - `Interaction.VfoTuneTransitionSprings`: after `setHostVfos` with offset 300k, `displayedVfoOffset` is between 0 and 300k at 50 ms and within 2 % at 180 ms.
  - `Interaction.KeysPanAndZoom`: view {0, 0.5e6}. VK_RIGHT pans the offset by +50 kHz (10 % of span; direction: content moves left, offset increases), and VK_LEFT returns it. VK_ADD gives span 0.4e6 around the view centre after the animation.
  - `Interaction.SplitterDragEmitsSplit`: dragging the splitter from y = 240 to 400 (h 800) gives one `SPLIT{a = 0.5}` on UP and none before. Dragging to y = 750 gives a = 0.8 (clamped).
  - `Interaction.CursorShapeOnlyOnChange`: moves across empty waterfall, then onto the VFO high edge, then along it give exactly CROSS then SIZE_WE (two requests, no repeats).
  - `Interaction.CancelStopsWithoutFling`: drag as in `DragPansThenFlings` then CANCEL. There is no further motion after the CANCEL tick, and no final VIEW request.
  - `Interaction.TuneHereButton`: with `placed.tuneButton` set and the band hovered, a click inside the button gives `TUNE{"Radio", (start+end)/2}`.
  - `Interaction.BookmarkChipTunes`: a click inside `placed.bookmarkChips[1]` gives `TUNE{"Radio", bookmarks[1].hz}`.

  ABI (offscreen):
  - `AbiInput.RequestsArriveOnFrameThread`: callback thread id equals the `zsr_render_frame` caller's.
  - `AbiInput.CallbackReentryDoesNotDeadlock`: the callback calls `zsr_set_view` and `zsr_get_stats` and finishes within 2 s. A watchdog thread fails the test on timeout.
  - `AbiInput.DestroyAndResizeFromCallbackAreStateErrors`: from inside a request callback, `zsr_resize` and `zsr_recover` give `ZSR_ERR_STATE`, and `zsr_destroy` is a logged no-op. (The snapshot check is `Snapshot.FromCallbackIsStateError` in Task 13, R3.)
  - `AbiInput.RejectsBadEvent`: kind 0, NaN x, small `struct_size`.
- [ ] **Step 2: Run** `ctest ... -R "^(Interaction|AbiInput)\."` → FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** → PASS.
- [ ] **Step 5: Commit:** `feat(render): zoom/pan/inertia/pinch, double-click tune, VFO drag, chips, splitter, cursor requests`

### Task 13: PNG snapshot with burned-in axes

**Files:**
- Create: `render/src/gpu/snapshot.h/.cpp`
- Modify: `render/include/zeesdr_render.h`, `render/src/abi/render_abi.cpp`, `render/src/gpu/renderer.cpp`
- Test: `render/tests/test_snapshot.cpp` (`gpu`)

**Interfaces:**
- ABI added: `zsr_snapshot_png`.
- Produces: `HRESULT renderSnapshot(Renderer&, const std::wstring& path)`. Where it runs depends on the target (R4):
  - **HWND/panel:** handed to the render thread. The calling thread waits on an event for up to 5 s and gets `ZSR_ERR_INTERNAL` on timeout.
  - **Offscreen:** there is no render thread, so it runs synchronously on the calling thread at the `now_ns` of the last `zsr_render_frame` (`ZSR_ERR_STATE` if no frame has been rendered yet).
  - The header comment of `zsr_snapshot_png` states this. On an offscreen renderer, `zsr_render_frame`, `zsr_read_pixels` and `zsr_snapshot_png` are called by one thread at a time.
  - From inside the request callback it returns `ZSR_ERR_STATE`.
- Image (R5): an offscreen BGRA texture of `(w + 56 DIP) × (h + 20 DIP + 28 DIP)` filled with Night.
  - The current frame (spectrum, waterfall and overlays, without crosshair, hover card or cursor) is drawn at (56 DIP, 20 DIP), so no burned-in text covers data.
  - Header text in the **top margin** at (56 DIP, 2 DIP) reads `"ZeeSDR · <formatChipFrequency(centre)> · <YYYY-MM-DD HH:MM:SS>"`.
  - A frequency axis with ticks and labels runs along the bottom margin, and time labels sit in the left margin. Both are drawn by `TextLayer::drawAxes` (Task 11), not a second implementation (R38).
- Writing: PNG via `encodePngBgra` to `<path>.tmp`, then `MoveFileExW(MOVEFILE_REPLACE_EXISTING)`. The path is UTF-8 converted to UTF-16. An empty path or invalid UTF-8 gives `ZSR_ERR_INVALID_ARG`, and a WIC or file failure gives `ZSR_ERR_IO` with the HRESULT in the message. No `.tmp` is left behind on failure.

- [ ] **Step 1: Write failing tests.** Setup: Offscreen 640×400 at scale 1.0, `drawText = true`, scene A 120 rows (`FakeRing(4096, 120)` + `drain`), one `zsr_render_frame` before snapshotting.
  - `Snapshot.WritesPngWithMargins`: gives a file. Decoded size is 696×448 (R5). The left margin and the top margin contain text pixels (luminance > 0.6, count > 50 in each). Crop (56, 20, 640, 400) matches `zsr_read_pixels` of a crosshair-free frame at the same `now_ns` within the P18 tolerance.
  - `Snapshot.UnicodePath`: `<temp>/snäp 测试/w.png` (directory pre-created).
  - `Snapshot.MissingDirectoryIsIoError`: gives `ZSR_ERR_IO`, no `.tmp` left.
  - `Snapshot.OverwritesExisting`: write to a path holding a 10-byte junk file. The result decodes as a 696×448 PNG.
  - `Snapshot.OffscreenBeforeFirstFrameIsStateError`: a fresh offscreen renderer gives `ZSR_ERR_STATE`.
  - `Snapshot.FromCallbackIsStateError` (moved from Task 12, R3): inside a request callback (triggered by a double-click `zsr_pointer` pair on an offscreen renderer with a VFO), `zsr_snapshot_png` gives `ZSR_ERR_STATE` and writes nothing.
  - `Snapshot.FromHwndTargetWorks`: hidden window (render-thread handoff path). It does `GTEST_SKIP` under the same DWM rule as `Target.HwndPresents` (R16).
- [ ] **Step 2: Run** `ctest ... -R "^Snapshot\."` → FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** → PASS. **Open one snapshot PNG with the Read tool** to check that the axes are readable.
- [ ] **Step 5: Commit:** `feat(render): PNG snapshot with burned-in frequency and time axes`

### Task 14: GPU timing, stats, benchmark

**Files:**
- Create: `render/src/gpu/gpu_timer.h/.cpp`, `render/tests/test_bench.cpp`
- Modify: `render/src/gpu/renderer.cpp`, `render/src/abi/render_abi.cpp`, `render/tests/CMakeLists.txt`
- Test: `render/tests/test_stats.cpp` (`gpu`), `render/tests/test_bench.cpp` (exe `zsr_bench`, label `bench`, TIMEOUT 600)

**Interfaces:**
- Produces:
  ```cpp
  class GpuTimer { public: HRESULT init(ID3D11Device*);         // ring of 4 query sets: DISJOINT + TIMESTAMP per pass
    void beginFrame(ID3D11DeviceContext*); void mark(ID3D11DeviceContext*, const char* pass); void endFrame(ID3D11DeviceContext*);
    bool collect(ID3D11DeviceContext*, float& totalMs, std::vector<std::pair<const char*, float>>& passes);  // non-blocking (GetData DONOTFLUSH)
  };
  ```
- `zsr_get_stats` fills every field:
  - GPU percentiles over the last 240 collected frames.
  - Frame-interval percentiles from QPC between presents.
  - `render_thread_cpu_pct` from `QueryThreadCycleTime` over the elapsed TSC (spike pitfall 9).
  - `present_count_delta`/`present_refresh_count_delta` from `GetFrameStatistics` over a sliding 10 s, or −1 when it fails (the spike saw failures).
  - `refresh_hz` from DWM.
- Pass names: `ingest`, `waterfall`, `spectrum`, `post`, `text`.
- Bench, `Bench.FrameTime4K`: offscreen 3840×2160 at scale 1.5, 65536-bin frames at 60 FFT frames/s, features all on (including BLOOM and PERSISTENCE), a VFO, 8 bands and 3 bookmarks. It renders `ZSR_BENCH_FRAMES` (default 240) frames after 30 warm-up frames and prints one line: `ZSR_BENCH adapter=<desc> warp=<0|1> frames=<n> gpu_ms p50=<x> p95=<x> p99=<x> ingest=<x> waterfall=<x> spectrum=<x> post=<x> text=<x>`. It asserts `p95 <= 2.0` only when `ZSR_BENCH_ENFORCE=1` and the adapter is not WARP (P19).

- [ ] **Step 1: Write failing tests.**
  - `Stats.GpuTimesAppearAfterFrames`: after 20 offscreen frames `gpu_ms_p50 > 0`.
  - `Stats.CountsIngestedAndDropped` (32-slot `FakeRing`, the default): write 1 frame and render (the reader is started). Then write 40 frames and render once: `fft_frames_ingested` = 33 and `fft_frames_dropped` = 8, following the Task 5 rule (the first catch-up counts no drops).
  - `Stats.HistoryDims`: 4096 × 2048.
  - `Stats.StructSizeChecked`: `struct_size = sizeof(zsr_stats) − 4` gives `ZSR_ERR_INVALID_ARG`. `sizeof + 16` (a zeroed larger buffer) gives `ZSR_OK` and leaves the extra 16 bytes untouched.
  - `Bench.FrameTime4K` as specified.
- [ ] **Step 2: Run** `ctest ... -R "^Stats\." -L gpu` and, separately, `ctest ... -L bench` (R30) → FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** → PASS. Record the WARP `ZSR_BENCH` line in the commit message body.
- [ ] **Step 5: Commit:** `feat(render): GPU timestamp queries, frame/present statistics, 4K benchmark`

### Task 15: Win32 waterfall demo host

**Files:**
- Create: `tools/zeesdr-waterfall-demo/CMakeLists.txt`, `main.cpp`, `engine_bridge.h/.cpp`, `demo.manifest` (PerMonitorV2 DPI awareness, `activeCodePage` UTF-8)
- Modify: `render/CMakeLists.txt` (`if(ZSR_BUILD_DEMO) add_subdirectory(../tools/zeesdr-waterfall-demo ...)`), `render/tests/CMakeLists.txt` (`Demo.SelfTest`, registered only `if(TARGET zeesdr-waterfall-demo)`, so `render/tests` must be added after the demo subdirectory, R32)
- Test: CTest `Demo.SelfTest` (plain `add_test`, TIMEOUT 120) with fixture `Demo.CleanConfig` (TIMEOUT 30)

**Interfaces:**
- Consumes: the whole `zsr_*` ABI; `zse_*` (links `zeesdr::abi`); `zeesdr::test::writeIqWav`/`makeFmTone`/`makeAmTone`/`makeUsbTone` (links `zeesdr_test_support`).
- Produces:
  ```cpp
  class EngineBridge { public:
    explicit EngineBridge(zsr_renderer* r);  // registers zse_set_event_callback BEFORE zse_init (header contract)
    bool start(const DemoOptions&, std::string& err);   // zse_init(config, modules); select source; synth/file; zse_start
    void onRendererRequest(const zsr_request&);          // copies the request, posts to the worker
    void stop();                                         // zse_stop, zse_shutdown, joins the worker
    struct Status { std::string source; double centerHz; bool running; bool deviceLost; } status() const; };
  ```
- Event forwarding, on the engine dispatcher thread (`zsr_*` calls never block):
  - `FFT_RING_CHANGED`: `zse_fft_attach` then `zsr_attach_ring`.
  - `VIEW_CHANGED`: `zsr_set_view(offsetHz, spanHz, 1)`.
  - `VFO_CHANGED`: `zsr_apply_vfo_event_json(payload)`.
  - `FREQUENCY_CHANGED`: `zsr_set_center_frequency`.
  - `SAMPLE_RATE_CHANGED`: `zsr_set_sample_rate(effectiveSampleRate)`.
  - `SETTING_CHANGED` for owner = a VFO's name and key `mode`: `zsr_set_vfo_label`.
  - `EVENTS_DROPPED`: re-read `zse_list_vfos`, `zse_get_view`, `zse_get_center_frequency` and the FFT ring on the worker.
  - `DEVICE_LOST`/`SOURCE_STOPPED`: status update. `deviceLost` is set only by a `DEVICE_LOST` whose owner is a **source name** from `zse_list_sources` (bare name, e.g. `RTL-SDR`). The audio sink's `DEVICE_LOST` (owner `sink.<stream>.Audio`, e.g. no output device on CI) is logged to stderr but doesn't set `deviceLost` (R12).
  - At start, the worker does the initial `zse_fft_attach` + `zse_list_vfos` + `zse_get_view` + `zse_get_center_frequency` + the Radio `mode`.
- Renderer requests, on one worker thread (zse calls can block for seconds):
  - VIEW is coalesced (only the latest pending is kept) into `zse_set_view`.
  - TUNE becomes `zse_tune_vfo(vfo or NULL, a)`.
  - VFO_OFFSET becomes `zse_vfo_set_offset`.
  - VFO_BANDWIDTH becomes `zse_vfo_set_bandwidth`, plus `zse_vfo_set_offset` when b differs.
  - SPLIT: kept for this session only.
  - CURSOR: posted to the window, which handles `WM_SETCURSOR`.
  - DEVICE_LOST: `PostMessage(WM_APP_RECOVER)`, and the UI thread calls `zsr_recover`.
- Command line: `zeesdr-waterfall-demo [--source NAME] [--file PATH] [--synth] [--freq HZ] [--config DIR] [--modules DIR] [--adapter warp|default|N] [--bandplan PATH] [--bookmarks PATH] [--palette-json PATH] [--max-fps N] [--stats] [--offscreen] [--self-test SECONDS]`.
  - Defaults: config `%LOCALAPPDATA%\ZeeSDR\demo`; modules `<exe dir>\modules`; band plan and bookmarks from `<exe dir>\data\` (copied by POST_BUILD).
  - Source: `--source` wins, then `--file`, then the engine's start-up pick. If the result is `File` with no path, or `--synth` was given, the demo writes `%TEMP%\zeesdr-demo_100000000Hz.wav`: 1,024,000 S/s, 6 s, 16-bit, the sum ×0.4 of FM at +200 kHz (1 kHz tone, 75 kHz deviation), FM at −100 kHz, AM at −300 kHz and USB at +350 kHz. It is reused when present with the same size.
- Window keys: `P` cycles palettes, `A` toggles auto-levels, `R` toggles reduction, `B` bloom (forced off on battery, P17), `F` persistence, `H` hides/shows the spectrum (split 0 ↔ 0.3), `S` snapshot to `%USERPROFILE%\Pictures\ZeeSDR-<YYYYMMDD-HHMMSS>.png`, `Space` start/stop. Other keys go to `zsr_key`.
- Input: WM_POINTER*/WM_MOUSE* map to `zsr_pointer` (physical px). Ctrl+WM_MOUSEWHEEL (precision-touchpad pinch in legacy apps) maps to `zsr_manipulation(pow(1.0015, delta), 0, x, y)`. Resizing (WM_SIZE, WM_DPICHANGED) calls `zsr_resize`. Minimising sets `zsr_set_visible(0)`.
- Title: `ZeeSDR waterfall demo · <source> · <centre MHz> · <fps> fps · GPU <p95> ms · CPU <pct>%`, updated every second. `--stats` also prints that line to stdout every second.
- `--self-test N` (with `--offscreen` it uses an offscreen target and drives `zsr_render_frame` at 60 Hz from the main thread). R12 makes it hold on every run:
  1. Before `zse_init`, delete the `--config` directory (`std::filesystem::remove_all`; it refuses unless `--config` was given explicitly) so no saved `vfoOffsets` survive from an earlier run.
  2. Wait until `fft_frames_ingested >= 20` and the "Radio" VFO is known.
  3. If the VFO already sits within one `snapInterval` of +200 kHz, first send `zse_tune_vfo("Radio", centre − 100 kHz)` and wait for its `VFO_CHANGED`.
  4. Record a sequence number, then send a double-click `zsr_pointer` pair at the x for +200 kHz in the waterfall.
  5. Count only `VFO_CHANGED` events for "Radio" received **after** the TUNE request was sent to the worker. Pass when one has `offsetHz` within one `snapInterval` of +200 kHz.
  6. Exit 0. On a timeout after N seconds, exit 3 and print what was missing.
- `main()` installs the same no-crash-dialog handlers as the tests (`render/tests/support/no_crash_dialogs.cpp` is compiled into the demo), so a crash on CI exits instead of opening a WER dialog (R32).

- [ ] **Step 1: Write the failing test.** `Demo.CleanConfig` is a fixture-setup test, `cmake -E rm -rf ${CMAKE_CURRENT_BINARY_DIR}/demo_cfg`, with `FIXTURES_SETUP DemoCfg` and `TIMEOUT 30`. `Demo.SelfTest` runs `zeesdr-waterfall-demo --synth --offscreen --adapter warp --self-test 60 --config ${CMAKE_CURRENT_BINARY_DIR}/demo_cfg --modules ${CMAKE_BINARY_DIR}/bin/modules`, with `FIXTURES_REQUIRED DemoCfg` and `TIMEOUT 120`, and exit code 0 = pass. (`ZEESDR_MODULES_DIR` is engine-directory scope and not visible here.) Both are registered inside `if(TARGET zeesdr-waterfall-demo)`.
- [ ] **Step 2: Run** `ctest ... -R "^Demo\."` → FAIL (no target).
- [ ] **Step 3: Implement.** `$<TARGET_RUNTIME_DLLS:zeesdr-waterfall-demo>` is copied next to the exe (a POST_BUILD `copy_if_different`, as the 1a handoff notes), along with `data/` and `zeesdr_render.dll`.
- [ ] **Step 4: Run** → PASS, then run `ctest -R "^Demo\."` a **second time** without rebuilding, which must PASS too (re-run safety, R12). Also run the demo windowed with `--synth` on the default adapter for 20 s, take a snapshot with `S`, and **open that PNG with the Read tool** to check that there are 4 signals, a VFO band and a chip.
- [ ] **Step 5: Commit:** `feat(demo): Win32 waterfall demo wiring engine events to the renderer and requests to zse_*`

### Task 16: Docs, handoff, final verification

**Files:**
- Modify: `README.md` (a "Waterfall renderer and demo" section: superbuild presets, the demo command line and keys, regenerating goldens, the bench env vars, and that `scripts/check-no-imgui.ps1 -BuildDir build/all-x64-*` works while its stale-database hint names the engine preset (R36)), `docs/superpowers/plans/ROADMAP.md` (1b → Done with a link to the handoff), `docs/superpowers/specs/2026-11-15-zeesdr-design.md` (§7.1: one sentence on the 16384-column history cap with pyramid decimation (P4/P5); §7.2: Aurora ramp as built)
- Create: `docs/superpowers/phase1b-handoff.md` (what shipped, every planner's call P1–P22, pre-flight rulings R1–R39 and every ruling from execution with "cost if wrong", deferred minors, the known limitation that above 16384 bins a reduction change is exact only for rows ingested afterwards (R29), the Aurora 5-stop vs §10 6-colour note (R35), the expected skips listed in Step 1, the [HW] checklist below, and "Notes for 1c": WinUI QI with IID `63aad0b8-…`, physical-px sizing and `CompositionScaleChanged` → `zsr_resize`, `zsr_create`/`zsr_destroy`/`zsr_recover` on the UI thread, LibraryImport of `zsr_last_error` as `nint`, a request-posting worker like the demo's, `ManipulationDelta` → `zsr_manipulation`, the cursor request → `ProtectedCursor`)

- [ ] **Step 1: Verify.** In both `all-x64-debug` and `all-x64-release`: run a clean configure, then build, then the full `ctest`. Everything passes. The **expected skips** are (R31):
  - `RtlSdrSource.LiveReceives`.
  - In Debug only, `AutoLevels.StridedSamplingOver16384`.
  - The debug-layer leg of `History.BinCountChangeResetsHistory` (no `d3d11_3SDKLayers.dll`).
  - On CI only, and only if DWM composition is off there, `Target.HwndPresents`, `Device.IdleLoopWakesWithin50ms` and `Snapshot.FromHwndTargetWorks`.

  Any other skip is a failure to investigate. Repeat the standalone render build (Task 1 Step 5) in Release. Run `scripts/check-no-imgui.ps1 -BuildDir build/all-x64-release`. Check that `Render.NoForbiddenImports` passes.
- [ ] **Step 2: Write the docs** listed above.
- [ ] **Step 3: Push** branch `phase1b` (the draft PR to `main` has existed since Task 1 Step 8) and watch CI (`gh run watch`). Both the superbuild and the standalone render jobs must pass. Never push to `main` and never force-push.
- [ ] **Step 4: Commit:** `docs: Phase 1b handoff, README renderer section, roadmap`

---

## Phase 1b exit criteria

- Full `ctest` passes in `all-x64-debug` and `all-x64-release` (engine and render), with only the expected skips listed in Task 16 Step 1 (R31), and CI passes on the draft PR for both the superbuild and the standalone render build against the installed `ZeeSDREngine` package.
- Every golden PNG in `render/tests/golden/` was generated deliberately and inspected by eye, and passes on CI's WARP within the P18 tolerance.
- `zeesdr_render.dll` imports neither `zeesdr_core.dll` nor `d3dcompiler_47.dll`. `zeesdr_render.h` compiles as C11.
- The engine is unchanged apart from `engine/vcpkg.json`: `zse_abi_version() == 2`, and every engine test is green.
- `Demo.SelfTest` passes on CI (engine File source → ring → renderer → double-click → `zse_tune_vfo` → `VFO_CHANGED`).
- The `ZSR_BENCH` line is in the CI log (WARP, report-only).
- `docs/superpowers/phase1b-handoff.md` lists every planner's call and ruling, plus the [HW] checklist.

## Owner [HW] batch (needs you, the RTL-SDR and an unlocked desktop)

From the worktree after `. scripts/devshell.ps1` and a Release build (`cmake --preset all-x64-release`, `cmake --build build/all-x64-release`). `<FM Hz>` is a strong local FM station, for example `98500000`.

1. **RTL-SDR waterfall:** `build\all-x64-release\bin\zeesdr-waterfall-demo.exe --source RTL-SDR --freq <FM Hz> --stats`. Check:
   - FM stations appear in Aurora, and the noise floor is dark without touching the levels.
   - Scrolling is smooth with no periodic stutter.
   - The wheel zooms around the cursor, and a drag pans and glides.
   - Double-clicking a station tunes it (you hear it) and the VFO slides there.
   - Dragging a VFO edge changes the bandwidth, and the chip reads like "WFM · 98.500 MHz · 200 kHz".
   - The crosshair shows frequency, dB and "x s ago".
   - `P` recolours the whole history at once.
   - `B`, `F` and `H` work.
   - `S` writes a PNG with readable axes.
   - The band strip and the sample bookmarks show.
2. **Frame time and pacing:** maximise the demo on the 4K/180 Hz display for 30 s and note the `--stats` line (GPU p95, CPU %, frame interval p99, PresentCount vs PresentRefreshCount). Repeat with `--max-fps 90`: the cadence should stay regular (refresh/2) and the CPU should drop. If the CPU is above about 50 %, check the NVIDIA "Max Frame Rate" setting, as in spike step 2, and note the result.
3. **Hardware bench:** `$env:ZSR_TEST_ADAPTER='1'; $env:ZSR_BENCH_ENFORCE='1'; ctest --test-dir build/all-x64-release -L bench --output-on-failure`. Adapter 1 is the AMD iGPU, the integrated-graphics proxy for the ≤ 2 ms target. Repeat with `ZSR_TEST_ADAPTER='0'` (RTX 5070 Ti). Record both `ZSR_BENCH` lines.
4. **DPI:** change the display scale 150 % → 100 % → 125 % → 150 % while the demo runs. Text and the waterfall should stay sharp, with no stretch and no black or magenta flash.
5. **Device loss:** unplug the RTL-SDR mid-run. The waterfall freezes, the title shows "device lost", and there is no crash. Optionally, also run `pnputil /restart-device` on the display adapter, or press Win+Ctrl+Shift+B to restart the graphics driver. Rendering should resume.
6. **Optional touchpad:** on a precision touchpad, pinch to zoom and two-finger scroll horizontally to pan.
7. **D3D debug layer (R23):** install the Windows optional feature "Graphics Tools" (`DISM /Online /Add-Capability /CapabilityName:Tools.Graphics.DirectX~~~~0.0.1.0`), then run `ctest --test-dir build/all-x64-debug -L gpu --output-on-failure`. The debug-layer leg of `History.BinCountChangeResetsHistory` now runs instead of skipping, and reports no D3D11 errors.
