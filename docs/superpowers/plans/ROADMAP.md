# ZeeSDR plan roadmap

Each plan is written when the previous one is finished, so it can build on
what was actually learned (e.g. the Phase 0 spike findings).

| # | Plan | Delivers | Status |
|---|------|----------|--------|
| 0 | [Headless engine](2026-11-15-phase0-headless-engine.md) | SDR++ core without UI, settings descriptors, C ABI, file/RTL-SDR/radio/audio modules, `zeesdr-cli`, WinUI+D3D11 spike | Done |
| 1a | [Engine ABI gaps](2026-11-16-phase1a-engine-abi.md) | reportSourceLost, getters, tuner + VFO offsets, engine visibility, telemetry, LOG, enable/disable, config durability, install/export | Done ([handoff](../phase1a-handoff.md)) |
| 1b | [Waterfall renderer](2026-11-16-phase1b-renderer.md) | `zeesdr_render.dll`: spectrum, waterfall, palettes, auto-levels, VFO/bookmark/band-plan overlays, zoom/pan, crosshair, snapshot (spec §7.1–7.3) | Done ([handoff](../phase1b-handoff.md)) |
| 1c | [Shell + settings UI](2026-11-17-phase1c-shell.md) | WinUI 3 app, main layout, SettingsRenderer from schemas, Simple/Advanced, pinning, command palette, SDR++ import (§5.3, §6.1, §6.4) | Done ([handoff](../phase1c-handoff.md)) |
| 1d | [Beginner experience](2026-11-19-phase1d-beginner-ux.md) | Tooltips/ⓘ flyouts, TeachingTips, live coaching, task presets, first-run wizard, WinUSB driver helper, rtl_tcp (§6.2, §6.5, §6.6) | Done 2026-11-20 ([handoff](../phase1d-handoff.md)) |
| 1e | Packaging + v0.1 | Inno Setup installer, portable zip, brand icon (ICO; no Start tiles yet), release CI | Done 2026-11-20 ([handoff](../phase1e-handoff.md)) |
| 2 | All sources | Every remaining source module on descriptors; SmGui→descriptor bridge for SDR++ servers (§5.1a) | After 1e |
| 3 | Tools | Multi-VFO, recorder, frequency manager, scanner, rigctl, IQ exporter, network sink, band plans, Discord, `zeesdr-server` speaking SDR++ protocol | After 2 |
| 4 | Decoders | Meteor, M17, pager, weather sat, VOR, ATV, Falcon 9, KG-SSTV, DAB, RyFi + custom views (§6.3) | After 3 |
| 5 | Polish | Signal detection, 3D view, localisation, accessibility, ARM64, signing + MSIX, winget | After 4 |

Next: Phase 2 is pending the owner's hardware trial of 1d and 1e (the [HW] batches in their handoffs) and a decision on the open release gaps (GPL source offer in the installer, signing).
