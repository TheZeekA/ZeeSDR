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
| 3a | [Listening tools](2026-11-20-phase3a-listening-tools.md) | Bookmark and station lists (edit; SDR++ JSON and CSV import/export; starter channel lists; NZ band plan; band hints; station names without RDS on the waterfall and beside the frequency; "Find FM stations"), recorder (audio and IQ WAV, recordings folder, status), scanner (bookmark list or band range, automatic level), up to 4 receivers; engine ABI 3, renderer ABI 2 | **Next** (two lanes in parallel worktrees) |
| 3b | [Connectivity](2026-11-20-phase3b-connectivity.md) | rigctl server and client, IQ exporter, network audio sink, `zeesdr-server` speaking the SDR++ protocol, the shared bounded network library `zeesdr_net`, a Connections section with a warning before other computers can connect; 3a carry-over: scanner list mode and hits table, up to 4 receivers, chip hover card and click-to-select VFO, recorder UI and Find FM stations if 3a's stretch work didn't land them; engine ABI stays 3, renderer ABI 3 | After 3a (two lanes, merge points M1–M3) |
| 4 | Decoders | Meteor, M17, pager, weather sat, VOR, ATV, Falcon 9, KG-SSTV, DAB, RyFi + custom views (§6.3) | After 3b |
| 5 | Polish | Signal detection, 3D view, localisation, accessibility, ARM64, signing + MSIX, winget, Discord presence (opt-in, off by default) | After 4 |
| 2 | All sources | Every remaining source module on descriptors; SmGui→descriptor bridge for SDR++ servers (§5.1a) | **Deferred** (the owner can test an RTL-SDR only; revisit after Phase 5 or on demand) |

## Owner rulings (2026-11-20)

- The order is now **3 → 4 → 5**. Phase 2 is deferred because the owner owns an RTL-SDR only.
- The highest-value item is a frequency/station list that names stations without RDS, on the waterfall and beside the
  frequency, from lists the user can edit, import (SDR++ `frequency_manager` JSON) and export, plus starter lists and
  band plans. It lands first in 3a. The RDS station name on the toolbar already shipped (22ffd2f1).
- Phase 3 is split into **3a (listening tools)** and **3b (connectivity)**.
- **Discord presence** is deferred to Phase 5 as an opt-in setting that is off by default: it publishes what you listen
  to (privacy) and adds little. It is not ported in Phase 3.
- Every feature keeps the beginner rules: help for every setting, presets where useful, no jargon without an
  explanation, and a versioned, additive ABI (engine 3 and renderer 2 in 3a; the app keeps its exact-match check).

## Phase 3b (detailed plan written 2026-11-20)

[The 3b plan](2026-11-20-phase3b-connectivity.md) supersedes the outline below. Key rulings:

- **Security baseline:** every listener and sender is off by default and binds `127.0.0.1` (senders: loopback
  destinations only) until the user turns on "Allow other computers" (`allowLan`) and confirms a plain-language warning.
  There is no typed bind address. Connections are capped (4; `zeesdr-server` 1), and every input has a size limit and
  every wait a deadline. DSP threads never block on the network. Each parser has a seeded fuzz test, and each listener a
  garbage-over-the-socket test.
- **One network library:** `zeesdr_net` (static, `engine/zeesdr/net/`), carved out of 1d's rtl_tcp `BoundedTcp`.
  Upstream's `utils/networking.h` is not used.
- **Upstream compatibility:**
  - rigctl replies stay byte-for-byte upstream's;
  - the IQ and audio wire formats are unchanged;
  - `zeesdr-server` emits SmGui draw lists generated from descriptors, matching upstream's bytes;
  - remote clients can never edit string, path, host, colour or frequency settings.
- **No engine ABI change** (stays 3); renderer ABI 3 (chip hover card, `ZSR_REQ_SELECT_VFO`).
- **Carry-over:** 3a Tasks 11–14 are skippable where 3a landed them; Tasks 15–17 (receivers), scanner list mode,
  the general scanner UI and the chip card are in 3b.
- **Scheduler:** not ported (still unfinished upstream). **Discord presence:** Phase 5.

### The original outline (kept for reference)

- **rigctl server** (SDR++ `rigctl_server`). Lets Gpredict, WSJT-X, fldigi and logging programs read and set the
  frequency and mode (Doppler correction for satellites), and optionally start/stop the recorder as upstream does. Off by
  default; listens on `127.0.0.1:4532` unless the user turns on "Allow other computers", which explains the Windows
  firewall prompt. Status (connected clients) through `zse_call`.
- **rigctl client** (SDR++ `rigctl_client`). Follows a transceiver's frequency (panadapter use), with a bounded network
  layer like 1d's rtl_tcp: every wait has a deadline and every failure a plain message.
- **IQ exporter** (SDR++ `iq_exporter`). Raw IQ over TCP or UDP to another program; localhost by default; the format and
  the bandwidth it needs are shown.
- **Network audio sink** (SDR++ `network_sink`). Sends the demodulated audio over TCP or UDP (to a decoder on another
  PC); appears as another output in each stream's sink picker.
- **`zeesdr-server.exe`** speaking the SDR++ server protocol (`core/src/server*`, spec §5.1a). The headless engine,
  with SmGui generated from descriptors so stock SDR++ clients connect unchanged. The protocol has no authentication, so
  the server is LAN-only by an explained choice and never exposed by default.
- **Carried over or re-checked:** anything 3a moves out (receivers, if 3a's two-stream audio gate fails), the upstream
  scheduler module (unfinished upstream; ported only if usable), and a shell→engine bookmark method if a server or rigctl
  feature needs the lists.
- **Security baseline for every 3b listener:** off by default, localhost by default, LAN only after an explained opt-in,
  bounded reads and writes, and untrusted-input tests per protocol (as rtl_tcp in 1d).

Next: finish Phase 3a ([plan](2026-11-20-phase3a-listening-tools.md), two worktrees with merge points M1–M3), then run
[the 3b plan](2026-11-20-phase3b-connectivity.md) in `phase3b-native` and `phase3b-shell` with its own merge points M1–M3. The 1d and 1e [HW] batches and the open release gaps (GPL source offer in the
installer, signing) are still with the owner.
