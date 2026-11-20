<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# Phase 4a handoff (decoders: pagers and VOR)

Completed 2026-11-20 in two lanes: Lane N on `phase4a-native` and Lane S on `phase4a-shell`, merged at M1 (99863d00) and
M2 (7da84b5a). The [pre-flight rulings](plans/2026-11-20-phase4a-preflight.md) override
[the plan](plans/2026-11-20-phase4a-decoders.md) and trim it: Meteor pictures moved to 4b; VOR became a must-have.

## What shipped

### Decoder protocol 1 (engine ↔ shell, over `zse_call`; no ABI change)
- **Engine** (`engine/zeesdr/decoders`, Lane N e935bc9e):
  - `DecoderOutput` with table, log, image and meter views. Every spec limit is enforced; rings are bounded with the gap
    rule; `seq` never restarts (M3).
  - The methods `describe`, `rows`, `image` and `clear`.
  - Telemetry `state` and `status`, and the `outSeq` doorbell through the throttled publish, so the final value is never
    lost (B3).
  - `cleanText`: UTF-8 repair; control characters, ANSI sequences and bidi controls removed; U+2028/2029 become a space.
  - Bundled decoders are off by default and always start off (B2).
  - Decoder VFOs are never selectable (I3).
- **Shell** (Lane S, d0950689):
  - `DecoderProtocol` re-checks every shape and limit: violations are dropped and counted, unknown fields ignored, and
    `DecoderText.Clean` (M4) applied.
  - `DecoderOutputClient` runs one fetch round at a time with a ring-again flag. Rounds run on the doorbell (a null one is
    ignored), on source stop and start, on MODULES_CHANGED, and on a 2 s backstop poll.
  - The client logs owner, view, counts and errors only, never cell text.
  - New engine-client calls `SetVfoOffsetAsync`, `EnableInstanceAsync` and `ListInstancesAsync`.

### Pager decoder (POCSAG)
- **Engine** (Lane N 1cc4f40d, review d02f258b):
  - Decode logic rewritten per ruling B1: BCH(31,21) correction of up to 2 bits plus parity; two corrupt codewords end a
    message; message kind from the function bits.
  - Auto baud at 512, 1200 and 2400.
  - A synthetic fixture, `test-data/decoders/pocsag-synthetic-48k.wav`: "ZEESDR TEST 1" to the made-up pager 1234567.
  - Rows survive a source stop.
- **Shell and app** (Lane S, 627c963f, e5933c69, 2afb3e70):
  - **Decoders section.** It is always shown and starts collapsed, with a card per installed decoder: Turn on/off, status,
    Move to where I'm listening.
  - **Output pane** under the waterfall: a tab per decoder that is on, with its table, log and meter views; the height is
    saved (120–600 DIP).
  - **Follow the radio** (I1):
    - moves use `zse_vfo_set_offset` only, at most 4 a second, the last one always sent;
    - a move that would leave the band is skipped;
    - moving a decoder by hand turns following off and says so.
  - Chip labels survive the VFO being removed and added again (I2).
  - **Presets only offer a decoder** (P10): `pagers.json` offers the pager decoder, and `vor-beacons.json` the VOR
    receiver.
  - **Self-tests:**
    - `pager-decode` decodes the fixture end to end, then checks the table and the decoder's VFO are gone after Turn off;
    - `decoders-close` leaves a decoder on into the close;
    - `decoders-off-cost` checks that a decoder that is off runs no blocks and no threads.
    - The two fixture steps skip (and pass) without the fixture or `--config-root` (I5). The fixture is copied to
      `<exe>\selftest\` and never packaged.

### Pager privacy (P4)
- Messages exist **in memory only**: at most 500; nothing is written to disk, the log, telemetry, the self-test output or
  screenshots.
- "Memory only" means **not zeroised**: rows stay in managed memory until the garbage collector reclaims them (ruling M6).
- The pager table has no Copy, Save or Export, no selection, no context menu and no text selection. It is cleared when
  the decoder is turned off and at exit.
- Turning the pager decoder on for the first time shows the notice. "I understand" saves `PagerNoticeAccepted`; Cancel
  sends nothing.
  - The self-test's acceptance lasts only for that run and is never saved (I5).
- **Pending:** the owner confirms the legal wording of the notice and of the pager preset's note ([HW] item P2). The UI
  never cites a section number.
- Tests use synthetic messages only.

### VOR (Lane N 0d474876; Lane S a476c1f8)
- The VOR receiver's `bearing` meter (bearingDeg, qualityPct) shows as a compass in the output pane: a needle at the
  radial, the radial in words ("the direction from the beacon to you") and the signal quality.
- The airport beacon preset covers 108–117.95 MHz, AM, 25 kHz bandwidth and a 50 kHz step.

## Second-review fixes
- Engine pager and VOR second-review fixes: _pending; to be recorded here when they land._

## Deviations
- The `RendererHost.DecoderLabelSurvivesReAdd` Native test is not written: the renderer ABI has no way to read a label
  back. The sticky-label logic is in place.
- A decoder's settings rows show below the cards in the Decoders section, not inside each card.
- No UI test decodes the fixture; the `pager-decode` self-test covers that path.
- The VOR preset joins the first-run wizard's choices (11 now).
- Meter views other than the compass show as text.

## Deferred to 4b
- Meteor-M LRPT pictures: the link layer, MSU-MR decoding, the image view, PictureSaver, the pictures folder settings,
  and the weather-satellite preset change.
- M17, FLEX, the constellation view, Meteor raw-data recording, pass prediction, pop-out output windows.
- The proposed SSTV and APRS decoders; a KG-SSTV re-check.

## Test totals (end of 4a, Lane S)
- Shell 671 passed and 3 skipped; Native 81/81; App 78/78.
- Native CTest (Lane N): 910/910 with 4 skips.

## Owner [HW] items
In [owner-trial-2026-11-20.md](owner-trial-2026-11-20.md), section H (the next build, not 0.2.0-beta.1):
- P1. The pager decoder on a real paging channel, at 512, 1200 and 2400 baud.
- P2. The legal wording of the pager notice and preset note.
- P3. Follow the radio during fast real retunes; moving a decoder by hand stops following.
- P4. The VOR compass on a real beacon near an airport.
