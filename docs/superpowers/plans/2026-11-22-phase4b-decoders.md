<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# ZeeSDR Phase 4b: Decoders, the rest (Meteor pictures, SSTV, APRS; FLEX and M17 gated) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Status:** DRAFT for a pre-flight review, as 4a had ([4a pre-flight](2026-11-20-phase4a-preflight.md)). Nothing here has been built or run. Facts about satellites, frequencies and upstream code are the planner's reading and are marked where they need checking.

**Goal:** Finish the decoders a beginner with an RTL-SDR in New Zealand can actually enjoy, on top of the Phase 4a infrastructure (decoder protocol 1, `DecoderOutput`, the Decoders section, the output pane, `table`/`log`/`meter` views, follow-the-radio, pager privacy). In value order:
1. **Meteor-M LRPT pictures** (deferred from 4a): cloud pictures that build up during a pass, saved as PNG.
2. **ISS analogue SSTV** (145.800 MHz): pictures sent from the space station during its occasional events.
3. **APRS** (NZ 144.575 MHz): a live table of position and message packets from amateur radio stations.
4. **FLEX pagers**, **M17** (codec2), a **constellation view** and **Meteor raw-data recording**: each gated by a feasibility call below. The planner recommends dropping FLEX, deferring M17, and doing the raw recording before the constellation.

**Architecture:** The same two lanes as 4a, in parallel worktrees that meet at merge points.
- **Lane N (native, C++)** in `G:\ZeeSDR-wt\phase4b-native`: new pure-code libraries and decoder modules, all behind protocol 1.
- **Lane S (shell C# + app WinUI)** in `G:\ZeeSDR-wt\phase4b-shell`: the `image` view, picture saving, catalog entries, help, presets, notices.
- This planning worktree is `G:\ZeeSDR-wt\phase4b` (branch `phase4b`). The two lane branches are created from it when execution starts.

**No ABI change:** engine ABI stays **3**, renderer ABI **2**, decoder protocol **1**. The only protocol growth is an additive `points` view kind (Task 9, stretch). Meteor's `image` view was implemented engine-side in 4a (its protocol, limits and base64 transport) and only lacks a shell control and a producer.

**Tech Stack:** As 4a. No new NuGet package. Native: no new vcpkg port except possibly codec2 (Task 11, owner ruling needed).

**Spec:** `docs/superpowers/specs/2026-11-15-zeesdr-design.md` (§6.3 views, §8 decoders row, §1 product rules, §3 RTL-SDR only, §12 testing). Inputs: [ROADMAP.md](ROADMAP.md) "Phase 4b outline", the [4a plan](2026-11-20-phase4a-decoders.md) (Shared contracts, P5 to P16 carry over), the [4a pre-flight](2026-11-20-phase4a-preflight.md) (I4 Meteor reviewer requirements), the [4a handoff](../phase4a-handoff.md) (what shipped and what is deferred), and upstream `engine/sdrpp/decoder_modules/{meteor_demodulator,pager_decoder,m17_decoder,kg_sstv_decoder}`.

**Owner decisions applied:**
- Beginner with an RTL-SDR only, in New Zealand; rank by what that person can receive (4a P1).
- **Pass prediction is OUT.** It needs orbital elements from the internet and the owner has not approved network use. Help text explains how to look up a pass elsewhere.
- Rules from 4a hold unchanged (next section).
- Local tests are the gate; hardware checks go to the owner's [HW] batch.

## Global Constraints (all from 4a; restated because they bind every task)

- SPDX line on every new source file (see 4a). Package versions only in `app/Directory.Packages.props`.
- **ABIs frozen** (`zse_abi_version() == 3`, `zsr_abi_version() == 2`). Protocol 1 fields may be added, never renamed or removed. A task that needs more stops and reports.
- **Decoders are off by default and cost nothing when off.** A disabled decoder creates no VFO, starts no DSP block and runs no thread. `enable()` builds the chain. Every new module is added to `kBundledModules` with `enabledByDefault = false`, to `kDefaultModules`, `kDecoderModules`, `test_engine_init.cpp`'s list and `package.ps1`'s required files. Each has a `_test` method (only under `ZEESDR_TESTING`) returning `{"runningBlocks": n, "threads": n}`, tested at zero while off. Applying a preset only offers a decoder.
- **Threading:** DSP and worker threads never take `Engine::apiMutex()`; they write into `DecoderOutput` and post engine tasks. The 4a **hard rule** for destructors and `disable()` (join, `unregisterOwner`, `cancelEngineTasks` again) applies to every module.
- **Every setting has help** (`help.short`, plus `detail`, `effect`, `whenToChange` unless readOnly). **Simple view stays at exactly 10 settings:** every decoder descriptor and `app.decoders/*` row is advanced. Cards and the output pane are section UI. Jargon is explained where it first appears ("SSTV" is "slow-scan television: a way of sending still pictures by radio", "APRS" is "a ham radio system that broadcasts positions and short messages", "LRPT" and "VOR" as in 4a).
- **Untrusted input:** everything decoded is untrusted. Every length is checked before it indexes; rings and images are bounded; text goes through `zeesdr::decoders::cleanText` (engine) and `DecoderProtocol` plus `NameSanitizer.Clean` (shell); a malformed item is dropped and counted, never thrown.
- **Privacy:** messages and positions from other people are memory only, never logged (engine `flog`, `ZSE_EVT_LOG`, shell `FileLog`, telemetry, self-test output, screenshots), cleared on turn-off and exit. Sensitive views offer no Copy, Save or Export. The one exception is **pictures** (Meteor, SSTV), which are saved as PNG because that is their point; the SSTV card says pictures from other stations may show people.
- **Synthetic test data only.** Every fixture is generated by test code, or committed under `test-data/decoders/` with a README that says how it was made. No real recordings, no real callsigns (use the reserved test callsigns `N0CALL`, `ZL0TST` and the like), no real pager or location data.
- **Tests make no sound and are light.** Nothing opens an audio device; modules run with the audio sink absent or muted. ctest runs `-j 2`; shell and app tests keep `MaxCpuCount` 2. Synthetic signals are short and use low sample rates; the two heavy end-to-end tests (Meteor, SSTV PD120) are tagged `slow` and run only at merge points. The UI suite runs only on release candidates. Every test has a `[Timeout]`, waits on real conditions and has at least one assertion that fails if the behaviour is removed. No hardware, GPU, network or elevation needed.
- **Never search the whole disk.** Work only inside your lane's worktree. Never enumerate the real user profile or Pictures folder from tests.
- **Builds** from `. scripts/devshell.ps1`: `cmake --build build/all-x64-<cfg> -j 6` (`$env:ZEESDR_JOBS = 3` when both lanes build), `ctest ... -j 2`, `scripts/build-app.ps1`, `scripts/test-app.ps1`. Signed commits; no attribution lines of any kind in commit messages or files.

## Review Focus

1. **Meteor decoding on garbage and on a damaged stream.**
   - Cases: noise at every phase ambiguity; a 90 degree rotated or IQ-swapped stream; a sync marker lookalike in noise; an RS block with more errors than it can fix; a packet length past the frame end; an MCU count or quantisation index out of range; a strip number that jumps by thousands; hours of noise.
   - Expected: no picture rows from noise; bad frames dropped and counted; strip jumps capped (a gap beyond the cap starts a new picture, never a huge black allocation); memory bounded by the 8 192-row cap; no crash.
   - Tests: Task 1 `LrptLink.NoiseNeverLocks`, `LrptLink.AmbiguitySearchFindsAllEight`, `LrptRs.UncorrectableDropped`; Task 2 `LrptImage.StripJumpCapped`, `LrptImage.OversizedPacketLengthDropped`, `LrptImage.BadQuantDropped`.
2. **Pictures that cannot finish normally** (4a Review Focus 4 carries over): the satellite sets mid-pass; missing strips; cap reached; pictures folder missing, read-only or full; Save on an empty picture; the app closes mid-save. Expected: a valid PNG or one plain sentence naming the folder; black fill keeps channels aligned.
3. **Toggling on and off while things happen,** for every new decoder (20 times while the source streams; delete the instance mid-decode; unplug; close the app while decoding or saving). Expected: no deadlock, the VFO is gone on Off, sensitive rows are cleared, a picture with rows is saved before the decoder stops, exit code 0.
4. **Untrusted text from the air.**
   - Cases: APRS comments and message bodies with control characters, ANSI escapes, bidi overrides, NUL padding, invalid UTF-8 and 10 KB comments; a 1 000-packet burst in a second; AX.25 frames claiming impossible lengths or 80 digipeaters.
   - Expected: bounded rings, "Some packets arrived too fast to show", cleaned and clipped text, noise makes no packets (CRC-16 checked).
5. **Wrong-looking-but-self-consistent decoders.** The same author writes encoder and decoder in synthetic tests, so both can share a misreading of the spec. Mitigation: published vectors where they exist (CCSDS RS and randomiser tables, the AX.25 CRC check value, SSTV mode timing tables from public mode descriptions), hand-computed literals pinned in tests (4a I6 style), and the [HW] batch for the real signal. The handoff states which evidence each decoder has; "works" is never claimed from a self-made encoder alone.

## Planner's calls (decisions made without asking; cost if wrong in brackets)

- **Q1. Order, feasibility and recommendation.**

  | # | Decoder | Value in NZ with an RTL-SDR | Verifiable without hardware? | Needs [HW]? | Recommendation |
  |---|---|---|---|---|---|
  | 1 | **Meteor-M LRPT pictures** | High: several passes a day, only a V-dipole to buy. Real pictures are the best demo in the app | Partly. The link layer and image layer are testable against published vectors and a synthetic encoder; lock on a real, Doppler-shifted, noisy signal is not | Yes: a real pass is the only proof | **Do, first.** Restore the preset only after the [HW] pass (Q2) |
  | 2 | **ISS SSTV** | Medium: events are a few days a few times a year, announced by AMSAT or ARISS. Cheap to build | **Yes,** end to end (synthetic audio, FM-modulated) | One live ISS event (rare) | **Do.** The most reliably verifiable decoder |
  | 3 | **APRS (144.575)** | Medium: constant traffic in cities, quiet in rural areas | **Yes,** end to end (synthetic AX.25 AFSK) | One real hear, easy in a city | **Do** |
  | 4 | **FLEX** | Unknown: the planner cannot confirm any NZ network uses FLEX on a frequency an owner can hear. The specification is **not public**; implementations are reverse-engineered (multimon-ng is GPLv2+) | Only against an encoder written from the same reverse-engineered notes (Review Focus 5) | Yes, and needs a real FLEX channel | **Drop from 4b.** Revisit only if the owner sees FLEX bursts on a pager frequency. "Written from the spec" is not possible as the ROADMAP outline assumed. Upstream's stub stays unported |
  | 5 | **M17** | Low: few NZ amateurs; voice needs codec2 | Framing, Golay and callsigns yes; voice quality only by ear on a real signal | Yes, and an M17 transmitter nearby | **Defer out of 4b** unless the owner asks. If done: call log first; voice only if a codec2 vcpkg port exists (Task 11) |
  | 6 | Constellation view (`points`) | Low: an advanced "is it locking?" aid | Yes | No | **Stretch** (Task 9) |
  | 7 | Meteor raw recording (`.s`) | Low to medium: lets the user process with SatDump; a safety net if in-app pictures are imperfect | Yes (file round trip) | No | **Stretch, do it** (Task 10): cheap and more useful than the constellation |
  | 8 | KG-SSTV re-check | Very low | n/a | n/a | **Drop.** Upstream's was unfinished and on the old DSP API in 4a's audit; our own analogue SSTV (Task 5) replaces it |
  | 9 | Pass prediction | n/a | n/a | n/a | **OUT** (needs internet, not approved) |
  | 10 | Pop-out output windows, second instance from the UI | Low | UI-testable | No | **Not in 4b;** move to 5b if wanted |

- **Q2. The weather-satellite preset.** `presets/` has no weather-satellites preset today (airband, fm-broadcast, ham-2m-70cm, hf-ham-ssb, marine-vhf, pagers, pmr446-frs, shortwave-broadcast, vor-beacons). 4b restores one **only after** the owner's [HW] pass shows a real picture, or the owner explicitly accepts "synthetic only". Until then the Meteor card says "Experimental: confirmed with synthetic signals only" and no preset advertises it. The preset sets the radio to about 137.9 MHz, narrow FM, and carries `"decoder": "meteor_demodulator"` (4a P10) with the note: "NOAA's picture satellites stopped in 2025. Meteor-M satellites pass a few times a day: turn on Weather satellite pictures a few minutes before a pass and the picture builds up as it flies over." [If wrong: a preset promises pictures that don't arrive. This is why it is gated.]
- **Q3. Honesty about the RTL-SDR and the satellites** (goes into help and the card, in plain words):
  - Planner's reading: Meteor-M N2-3 and N2-4 send LRPT at 72 000 symbols/s QPSK near 137.9 MHz, and the older 137.1 MHz channel is no longer used. **Frequencies, symbol rates and which satellites are healthy change. The implementer and the [HW] item must re-check current amateur-satellite listings before help text ships.**
  - The signal is about 120 kHz wide. The 150 kHz decoder VFO fits inside the RTL-SDR's 2.4 MS/s with room to spare, so the RTL-SDR is adequate. Doppler is about plus or minus 3 kHz over a pass and is handled by the Costas loop.
  - What decides success is the antenna and the sky: a V-dipole or turnstile outdoors with a clear horizon, a pass above about 30 degrees, and often a 137 MHz bandpass filter plus an LNA, because FM broadcast and pager signals overload RTL-SDR front ends. A low pass may give noise, a partial picture or nothing. The help says "No picture is normal on a low pass".
  - Visible-light pictures exist only in daylight; night passes show infrared channels.
  - Other NZ frequencies in this phase: ISS SSTV 145.800 MHz narrow FM (Doppler up to about plus or minus 3.5 kHz, tolerated), APRS 144.575 MHz (NZ national frequency, 1 200 baud AFSK).
- **Q4. Meteor rulings carried from the 4a pre-flight I4** (binding):
  1. published RS and MCU test vectors **or** a GPLv3 SatDump port (copyright header kept, row in `docs/upstream-sync.md`'s third-party table; never code whose licence can't be confirmed);
  2. the ambiguity search (8 phase and IQ-swap hypotheses) runs **before** Viterbi, as soft-symbol correlation against the marker;
  3. a cap on strip jumps (Task 2);
  4. the colour picture is composed **in the shell** from the channel images (Task 6), not in the engine.
- **Q5. Image transport.** Protocol 1's `image` view and base64 transport are used as built in 4a. Meteor channel images are 1 568 pixels wide `gray8`, up to 8 192 rows. SSTV uses one `rgb8` view 640 pixels wide and 496 rows tall (the largest common mode); narrower modes such as Robot36 (320 x 240) are pixel-doubled by the engine because `describe` fixes the width. If the JSON image path costs over 2 % CPU in the [HW] batch, a binary blob would be ABI v4, which is out of scope here.
- **Q6. SSTV scope.**
  - Modes: **PD120 and PD180** (what ISS events usually use, planner's reading, verify against the current ARISS announcement), **Robot36**, **Martin M1**, **Scottie S1**. The mode is auto-detected from the VIS code (7 data bits plus parity, 1 200 Hz start and stop). Line timing comes from published mode tables.
  - No slant correction in 4b (the help says "a slightly slanted picture is normal"), and no audio waterfall.
  - Input: the module owns a 15 kHz-wide VFO, FM-demodulated to 12 kS/s (frequency-discriminator output, so the 1 100 to 2 300 Hz tone band is measured as instantaneous frequency).
  - Output: one `rgb8` image view plus an `activity` log ("Heard mode PD120", "Picture finished: 496 lines").
- **Q7. APRS scope.**
  - In: AFSK 1 200 baud (Bell 202, 1 200 Hz mark and 2 200 Hz space), NRZI, HDLC flags and bit unstuffing, AX.25 UI frames with CRC-16/X.25, and a parser for the common APRS data types (position with and without timestamp, compressed position, Mic-E, object, status, message; weather kept as plain text).
  - Out: any map, any gateway (no APRS-IS, so no internet), any transmit, telemetry decoding beyond showing the raw text.
  - Columns: Time, From, To, Type, Position (latitude and longitude as text), Comment or message.
- **Q8. APRS privacy copy (owner to confirm wording).** APRS is broadcast on purpose and is public, but a callsign and a position can identify a person, and message packets can be personal. A first-use notice, through the pager notice mechanism, saved as `AprsNoticeAccepted` in `shell.json`: "APRS is a radio system that hobbyists use to broadcast their position and short messages. It is public by design, but a callsign and a position can identify a person and show where they are. ZeeSDR keeps what it hears in memory only, never saves it, and clears it when you turn the decoder off. Please don't pass on messages or locations you pick up." **I understand** turns it on; **Cancel** leaves it off. The view is `sensitive` (no Copy, Save or Export), the same rule as pagers. [A Copy button for callsigns would be a one-line change if the owner wants it.]
- **Q9. SSTV privacy copy.** A one-time information line in the card, with no blocking dialog: "ISS pictures are sent for everyone to receive. Pictures from other stations may show people; ZeeSDR saves them as PNG files in your pictures folder, like weather pictures." Automatic saving follows 4a P9 (same folder setting and rules; file name `sstv_<yyyy-MM-dd_HH-mm>_<mode>.png`).
- **Q10. Bundled instances** (added like 4a P11, all disabled by default):

  | Instance | Module | VFO | Chip label |
  |---|---|---|---|
  | `Meteor Decoder` | `meteor_demodulator.dll` | 150 kHz, locked, 150 kS/s (as upstream) | `Meteor` |
  | `SSTV Decoder` | `sstv_decoder.dll` (new, ZeeSDR-own) | 15 kHz, locked, FM, 12 kS/s output | `SSTV` |
  | `APRS Decoder` | `aprs_decoder.dll` (new, ZeeSDR-own) | 12.5 kHz, locked, FM, 24 kS/s | `APRS` |

  New ZeeSDR-own modules live in `engine/zeesdr_modules/` (like `signal_finder`), not in the upstream-mirrored `engine/sdrpp/` tree. The Meteor module stays upstream-derived in `engine/sdrpp/decoder_modules/meteor_demodulator/`, with new code in its own `src/lrpt/` folder.
- **Q11. New presets** (never enable anything; they offer the decoder): `iss-sstv.json` (145.800 MHz, narrow FM; "ISS picture events: pictures are sent only during announced events, usually a few days a year. Look up the dates on the ARISS or AMSAT-NZ websites") and `aprs-nz.json` (144.575 MHz, narrow FM). They join the preset list and the palette but **not** the first-run wizard's choices (11 today; the wizard must not grow). The app never looks up pass or event dates.
- **Q12. Left out of 4b:** pass prediction, any network use, FLEX, KG-SSTV, pop-out output windows, a UI for second decoder instances, SSTV slant correction and extra modes (Scottie S2, Martin M2, PD50, PD90, PD160, PD240, Robot72), APRS maps and gateways, decoding a recording faster than real time, and M17 voice unless Task 11's checks pass.

## Spec issues and owner decisions needed

1. Approve ZeeSDR-own **SSTV** and **APRS** modules (spec §8 names neither; both were "proposed, needs owner approval" in 4a).
2. **FLEX: drop?** Recommended yes. The specification is not public, so the ROADMAP's "written from the specification" cannot be done.
3. **M17: defer?** Recommended yes. If wanted, confirm LGPL-2.1 codec2 (dynamic DLL in a GPLv3 app) is acceptable and that a vcpkg port exists (the implementer runs `vcpkg search codec2` on day one; the planner could not check).
4. **APRS notice wording** and Q8's no-Copy decision; the **pager wording** is still pending from 4a.
5. **Restore the weather preset** only after the real-pass [HW] result (Q2).
6. Spec §6.3 `video` view: still never.

---

## Tasks (ordered; lane in brackets)

### Task 1 [N]: LRPT link layer

**Files:** new `engine/sdrpp/decoder_modules/meteor_demodulator/src/lrpt/{viterbi,sync,derand,rs,cadu}.{h,cpp}`; new `engine/tests/lrpt_link_test.cpp`; `test-data/decoders/README.md` (how fixtures are made).

- [ ] Viterbi decoder, k = 7, rate 1/2, CCSDS polynomials 171/133 octal, soft int8 input, truncated traceback. Pin with a hand-computed encoder vector (encode a known byte string, decode with 0 errors, then with injected symbol errors up to a stated rate).
- [ ] **Ambiguity search before Viterbi (Q4.2):** correlate the soft stream against marker `0x1ACFFC1D` under all 8 hypotheses (4 phase rotations times IQ swap), choose one, derotate, then decode. Lock after 3 consecutive markers one frame apart; drop after 8 misses (4a P6).
- [ ] CCSDS derandomiser (`x^8+x^7+x^5+x^3+1`, 255-byte period): pin the first bytes of the sequence (`FF 48 0E C0 9A 0D 70 BC`) as a literal.
- [ ] Reed-Solomon (255,223), interleave depth 4, dual basis, up to 16 errors per codeword, pinned with the published CCSDS conversion tables and a corrected-error test. Uncorrectable blocks are dropped and counted.
- [ ] CADU assembly: 4-byte marker plus 1 020-byte VCDU; VCDU header (spacecraft id, VCID, counter) validated; a counter jump is counted as lost frames.
- [ ] Tests: `LrptLink.NoiseNeverLocks`, `LrptLink.AmbiguitySearchFindsAllEight` (rotate and swap a clean synthetic stream through all 8), `LrptViterbi.CorrectsInjectedErrors`, `LrptDerand.KnownSequence`, `LrptRs.CorrectsUpTo16`, `LrptRs.UncorrectableDropped`, `LrptCadu.CounterGapCounted`. All are pure-function tests that take milliseconds.
- **Feasibility:** fully verifiable locally against published tables. The risk is the RS dual-basis conventions, which is why a SatDump port (GPLv3, header kept) is allowed.

### Task 2 [N]: MSU-MR image layer and image views

**Files:** new `src/lrpt/{mpdu,msumr,jpeg_dct}.{h,cpp}`; tests `lrpt_image_test.cpp`.

- [ ] M_PDU reassembly into CCSDS source packets; every packet length checked against the remaining frame before it indexes.
- [ ] MSU-MR packets for APIDs 64 to 69: 14 MCUs of 8 x 8 per packet, the standard luminance Huffman tables, a per-packet quantisation factor, inverse DCT, strip placement. APID, MCU count, quantisation index and strip number are validated; anything out of range is dropped and counted.
- [ ] **Strip-jump cap (Q4.3):** a strip-number gap of up to 32 strips (256 rows) is filled with black rows so channels stay aligned; a larger gap starts a new picture (generation + 1) instead of allocating black rows.
- [ ] Images grow lazily. Per-APID `gray8` image views, width 1 568, capped at 8 192 rows and then a new picture; titles as in 4a P6.
- [ ] Tests: `LrptImage.StripJumpCapped`, `LrptImage.MissingStripsKeepAlignment`, `LrptImage.OversizedPacketLengthDropped`, `LrptImage.BadQuantDropped`, `LrptImage.RoundTripKnownBlocks` (hand-built 8 x 8 blocks through a test-side forward DCT and Huffman encoder, with a bounded pixel error), `Meteor.CapStartsNewPicture`.
- **Feasibility:** the MCU format is documented mainly in community notes and in SatDump's source. Round-trip tests against our own encoder prove self-consistency, not correctness (Review Focus 5). Mitigation: port the image decode from SatDump if it matches, and treat the [HW] pass as the real proof.

### Task 3 [N]: Meteor module on descriptors, end to end

**Files:** `meteor_demodulator/src/main.cpp` (rewrite: descriptors, no ImGui), `engine/zeesdr/engine.cpp` bundled lists, `engine/tests/test_meteor_module.cpp`, a synthetic-signal generator in `engine/tests/support/`.

- [ ] Descriptor settings, all advanced with full help: `modulation` (auto, QPSK, OQPSK; auto alternates every 8 s until frames sync, then keeps the winner for the rest of the enable) and `symbolRate` (72 000 or 80 000). No file or soft-symbol settings here (Task 10).
- [ ] Protocol 1 methods, telemetry `state`/`status`/`outSeq`, a `_test` method, off by default, no thread when off.
- [ ] `activity` log lines: "Locked on the satellite signal", "Frames: 1 234 good, 12 repaired", "Lost the signal". Nothing from the air beyond counts.
- [ ] End-to-end test `Meteor.SyntheticPassDecodesPicture` (tag `slow`): test code encodes a small picture (about 64 rows) through the Task 2 forward path, convolutionally encodes it, QPSK-modulates at 72 ksym/s with a small Doppler offset and noise, feeds it as 150 kS/s IQ, and expects the decoded rows within a pixel tolerance. Also `Meteor.NoiseOnlyNoPicture`.
- [ ] `Meteor.DisabledCostsNothing`, `Meteor.ToggleWhileStreamingNoDeadlock` (`--repeat until-fail:20`), `Meteor.DisableSavesNothingButKeepsRowsReadable`.
- **Feasibility:** the module chain and its zero-cost-when-off behaviour are fully testable. Lock on a real pass is not: [HW].

### Task 4 [N]: Meteor gate

- [ ] Run the Task 1 to 3 suites once at `-j 2`, record totals, then a review, bug-hunt and security pass over `src/lrpt/` (Review Focus 1).
- [ ] **Fallback (as 4a P6):** if Task 2 or 3 cannot reach a synthetic end-to-end picture, ship the link layer plus the `activity` frame counts, mark pictures "not working" in the handoff and the card, and keep the preset out.

### Task 5 [N]: ISS analogue SSTV decoder (ZeeSDR-own)

**Files:** new `engine/zeesdr_modules/sstv_decoder/{CMakeLists.txt,src/{main.cpp,vis.h,modes.h,sstv_dsp.h}}`; `engine/tests/test_sstv.cpp`; the bundled lists.

- [ ] Tone measurement from the FM-demodulated stream (instantaneous frequency, low-pass filtered), mapped to luminance 1 500 to 2 300 Hz with sync at 1 200 Hz.
- [ ] VIS detector: 1 900 Hz leader, break, 1 200 Hz start, 7 data bits at 1 100 or 1 300 Hz, parity, stop. Unknown VIS codes are ignored and logged ("Heard an unsupported mode").
- [ ] Line decoders for Q6's modes from published timing tables, pinned as literals in `modes.h` with a comment naming the source, including the YCrCb to RGB conversion for PD and Robot36.
- [ ] Output: one `rgb8` view of 640 x 496 plus an `activity` log. A picture ends on all lines complete, 15 s of silence, or turn-off; the shell saves it (Task 6).
- [ ] Tests: `Sstv.VisDetectedAllModes`, `Sstv.Pd120RoundTrip`, `Sstv.Robot36RoundTrip`, `Sstv.MartinM1AndScottieS1RoundTrip` (a test-side encoder renders a synthetic test card, FM-modulates it, and the decoder output matches within a tolerance), `Sstv.DopplerShift3500HzStillDecodes`, `Sstv.NoiseMakesNoPicture`, `Sstv.BadVisIgnored`, `Sstv.DisabledCostsNothing`, `Sstv.ToggleWhileStreamingNoDeadlock`. Signals are generated at 12 kS/s; PD120 is about 2 minutes of audio, so its test is tagged `slow`.
- **Feasibility:** **fully verifiable locally end to end**, with Review Focus 5's caveat that timing tables come from public mode descriptions. [HW]: one live ISS event (rare), or optional playback of a real SSTV audio file through a virtual cable at the owner's discretion (ZeeSDR tests never play sound).

### Task 6 [S]: Image view, PictureSaver, pictures folder, Meteor colour composite

**Files:** `app/src/ZeeSDR.Shell/Decoders/{DecoderImageViewModel,PictureSaver,ColourComposer}.cs`, `app/src/ZeeSDR.App/Views/DecoderImageView.cs`, `AppDecodersSchema` (adds `autoSavePictures`, `picturesFolder`), the 3a folder control, help keys, tests under `app/tests`.

- [ ] `image` view control per 4a P7: a `WriteableBitmap` that grows as rows arrive, Fit / 100 %, Rotate 180 degrees (northbound passes arrive upside down), **Save picture...** (disabled while empty), one tab per non-empty image view. Pixel conversion and PNG encoding run on the thread pool.
- [ ] `PictureSaver` per 4a P9: a picture ends after 120 s with no new row (and at least 64 rows), on generation change, or on turn-off. Default folder `%USERPROFILE%\ZeeSDR Recordings\Pictures`, created on first save; names `meteor_...` and `sstv_...`; create-new only; failures give the plain sentence from 4a.
- [ ] **Colour composite in the shell (Q4.4):** `ColourComposer` builds R = APID 65, G = APID 65, B = APID 64 (planner's reading of the usual "2-2-1" false colour; verify against SatDump's composite list), only while APIDs 64 and 65 both have rows, aligned by row index.
- [ ] Tests: `DecoderImageViewModel.EmptyCannotSave`, `DecoderImageViewModel.AutoSaveOnIdleAndOnGeneration`, `PictureSaver.FolderProblemsGiveSentence`, `PictureSaver.CreateNewOnly`, `ColourComposer.NeedsBothChannels`, `ColourComposer.AlignsByRow`, `DecoderProtocol.ImageChunkSizeMismatchDropped` (carried), `UiDecoders.CloseWhileSavingExitsCleanly`. Tests use temporary folders under their own temp directory, never the real Pictures folder.
- **Feasibility:** all testable with `FakeEngine` image replays.

### Task 7 [S]: Cards, notices, help and presets for Meteor, SSTV and APRS

**Files:** `DecoderCatalog`, `DecodersViewModel`, `HelpKeys`, help pack `meteor.*`, `sstv.*`, `aprs.*`, `presets/{iss-sstv,aprs-nz}.json` (and `weather-satellites.json` only when gated by Q2). `PresetCatalog` is unchanged because the `"decoder"` field exists from 4a.

- [ ] Catalog entries with one-sentence explanations (exact copy):
  - Meteor: "Turns the signal of a passing Russian Meteor-M weather satellite into a picture of the clouds below it." (The card shows "Experimental" until the [HW] gate, Q2.)
  - SSTV: "Receives still pictures that the International Space Station sends by radio during special events."
  - APRS: "Shows the positions and short messages that amateur radio operators broadcast on 144.575 MHz."
- [ ] Each card's help answers: what it shows, what you need (antenna, place, time), how to start, why you might see nothing. Meteor's includes Q3's honest limits and "look up the next pass for your town on a pass-prediction website, turn the decoder on a few minutes before, and leave it". No pass prediction in the app.
- [ ] APRS first-use notice (Q8) with `AprsNoticeAccepted`; SSTV information line (Q9). Cancel sends nothing. A self-test's acceptance is never persisted (4a I5).
- [ ] The APRS table is `sensitive`: no Copy, Save, Export, selection or context menu; never passed to `FileLog`, notifications, coaching or the palette.
- [ ] Presets `iss-sstv.json` and `aprs-nz.json` offer their decoder and never enable it; the first-run wizard choices stay at 11.
- [ ] Tests: `DecodersViewModel.AprsNoticeDeclinedStaysOff`, `PresetApplier.NewDecoderPresetsOnlyOffer`, `DecoderOutputClient.NeverLogsSensitiveRows` (extended with APRS rows), `UiDecoders.SensitiveAprsTableHasNoCopyOrSave`, `HelpCoverage.EveryRowSettingHasFullHelp`, `UiSettings.SimpleShowsAboutTenControls` (still 10), and the `settings-untouched` self-test with the section expanded.
- **Feasibility:** testable with `FakeEngine`.

### Task 8 [N]: APRS decoder (ZeeSDR-own)

**Files:** new `engine/zeesdr_modules/aprs_decoder/{CMakeLists.txt,src/{main.cpp,afsk.h,hdlc.h,ax25.h,aprs_parse.h}}`; `engine/tests/test_aprs.cpp`; the bundled lists. Independent of Tasks 1 to 4, so it can run first in Lane N if Meteor is blocked.

- [ ] AFSK 1 200 baud (Bell 202) demodulator with correlator or PLL clock recovery, tolerant of plus or minus 200 ppm clock error.
- [ ] HDLC: flag detect `0x7E`, NRZI decode, bit unstuffing, CRC-16/X.25 check. Frames over 330 bytes or under 18 are dropped.
- [ ] AX.25 UI parser: source, destination, up to 8 digipeaters (more is dropped), control `0x03`, PID `0xF0`.
- [ ] APRS parser for Q7's types. An unparseable payload still shows as "Other" with cleaned text; coordinates are range-checked; positions are formatted as text only.
- [ ] `messages` table (`sensitive`, 500 rows) plus an `activity` log ("Packet received", never the content). The engine never logs packets.
- [ ] Tests: `Ax25.CrcCheckValue` (the CRC-16/X.25 check value `0x906E` for "123456789"), `Hdlc.UnstuffingAndFlags`, `Afsk.SyntheticPacketsDecode` (test-side encoder at 48 kS/s with `N0CALL` and `ZL0TST`, plus or minus 200 ppm clock error), `Afsk.NoiseMakesNoPackets`, `Aprs.ParsesPositionMessageStatusMicE` (hand-written literal frames), `Aprs.BurstStaysBounded`, `Aprs.HostileTextCleaned`, `Aprs.PacketsNeverLogged`, `Aprs.DisabledCostsNothing`, `Aprs.ToggleWhileStreamingNoDeadlock`, `Aprs.DeleteWhilePostingHardRule`.
- **Feasibility:** **fully verifiable locally end to end.** [HW]: hear real packets on 144.575 MHz in a city and compare by eye with an APRS web page (optional).

### Task 9 [N+S, stretch]: Constellation view (`points`)

- [ ] Protocol 1 gains a view kind `points` additively: `describe` declares `{"kind":"points","maxPoints":1024}`; a `points {"view": id}` method returns `{"generation": n, "points": [[i,q],...]}` as int8 pairs (at most 1 024); the doorbell is the existing `outSeq`. The shell's `DecoderProtocol` drops an unknown kind instead of failing. Meteor feeds it from the demodulator's soft symbols, at most 5 updates a second.
- [ ] Shell: a small `PointsView` (square plot, fixed scale) in the Meteor tab; no new setting.
- [ ] Tests: `DecoderOutput.PointsViewBoundedAndCounted`, `DecoderProtocol.UnknownKindDropped`, `DecoderProtocol.PointsOverLimitDropped`, `PointsView.RendersFixedScale`.
- **Feasibility:** testable. **Recommendation:** only after Tasks 1 to 8; value is low; drop without regret if time runs short.

### Task 10 [N+S, stretch]: Meteor raw-data recording ("Save raw data for SatDump")

- [ ] Meteor setting `recordSoftSymbols` (bool, default off, advanced, full help) writes the int8 soft symbols as `meteor_<yyyy-MM-dd_HH-mm>.s` in the existing recordings folder, create-new only, stopped when the decoder turns off. The help states the size (72 000 symbols/s x 2 bytes is about 144 kB/s, about 520 MB an hour). It refuses under 1 GB free with a plain sentence.
- [ ] Written from a worker thread through a bounded queue, never from the DSP thread. A full queue drops with a count and never blocks.
- [ ] Tests: `MeteorRecord.WritesSoftSymbolsRoundTrip`, `MeteorRecord.RefusesLowDiskSpace` (an injected free-space function; no real disk is filled), `MeteorRecord.FullQueueDropsNotBlocks`, `MeteorRecord.OffByDefault`.
- **Feasibility:** fully testable; SatDump interoperability is optional [HW]. **Recommendation:** do it. It is cheap and a good safety net if in-app pictures are imperfect.

### Task 11 [N, only if the owner says yes]: M17 decision gate

- [ ] **Day-one check:** `vcpkg search codec2` and the port's licence. codec2 is LGPL-2.1; dynamically linking its DLL into the GPLv3 app is acceptable in the planner's reading, with its notice added to the third-party notices (the owner confirms). If there is no port, do not vendor codec2 in 4b.
- [ ] Without codec2: an M17 **call log only** (link-setup frames: source and destination callsigns via base-40, Golay-protected fields, CRC-16, stream type) through the `table` view and no audio, reusing upstream's `base40`, `golay24`, `crc16` and `lsf_decode` once ported off the old DSP API. With codec2: add voice through the radio audio path (3 200 bit/s mode).
- [ ] Tests (call log): `M17.Base40Callsigns`, `M17.GolayCorrects`, `M17.SyntheticLsfDecodes`, `M17.NoiseMakesNoRows`, `M17.DisabledCostsNothing`.
- **Feasibility:** the call log is verifiable with a synthetic encoder; voice only by ear on a real signal; NZ M17 traffic is not guaranteed. **Recommendation: defer out of 4b.**

### Task 12 [both]: Merge, review, handoff

- [ ] Merge points: **M1** after Tasks 1 to 3 plus Task 6 (Meteor through the shell, `FakeEngine` replaced by the engine); **M2** after Tasks 5, 7 and 8 (SSTV and APRS). Stretch Tasks 9 and 10 only after M2.
- [ ] Full local suites once per merge point (Native `ctest -j 2`, Shell, App; the UI suite only on a release candidate). A subagent review, bug-hunt and security pass after each merge point (4a workflow).
- [ ] Update `docs/upstream-sync.md` (SatDump port, if used), the help pack, the README decoder list, `docs/superpowers/phase4b-handoff.md` (what shipped, evidence per decoder per Review Focus 5, deviations, deferred) and the owner's [HW] list.
- [ ] Mark ROADMAP row 4b Done only after the handoff.

## Owner [HW] batch (none blocks the build)

1. **Meteor pass:** a real pass with an outdoor V-dipole. Confirms lock, picture, colour composite, modulation auto, and the frequency and symbol rate in Q3. Gates the weather preset (Q2).
2. **SSTV:** a live ISS event if one occurs; otherwise optional playback of a real SSTV recording.
3. **APRS:** hear real packets on 144.575 MHz in a city.
4. **Wording:** the APRS notice and, still pending from 4a, the pager notice.
5. CPU cost of the JSON image path during a Meteor pass (4a's 2 % threshold).

## Risks

- **Meteor is the largest unknown.** No encoder we write can prove it decodes the real satellite. The plan limits the damage by gating the preset, labelling the card "Experimental" until the [HW] pass, and offering Task 10's raw recording as a fallback so a user can still process with SatDump.
- **Satellite facts drift.** Meteor-M frequencies, symbol rates and the active satellites change; help says "check a current listing" rather than promise.
- **RTL-SDR overload at 137 and 145 MHz** from FM broadcast and pager signals means some users see nothing without a filter. Help says so; no code fixes it.
- **Self-consistent but wrong encoders** (Review Focus 5) for the MCU format, SSTV timing and APRS parsing. Mitigated by published vectors and literals; [HW] is the final word.
- **Test CPU load.** The longest synthetic signals (Meteor end to end, SSTV PD120) are tagged `slow`, run only at merge points, and still use ctest `-j 2`.
- **Scope creep.** FLEX, M17, the constellation and pop-out windows are recommended out or last. If Lane N runs long, drop Tasks 9, 11 and 4b-only extras first; Task 10 is the stretch worth keeping.

## Implementation notes: Tasks 1 to 3 (native lane, 2026-11-22)

**Satellite facts re-checked (Q3), before any help text.** Sources read on 2026-11-22: WMO OSCAR entry for Meteor-M N2-4 (LRPT downlink 137.9125 MHz, 150 kHz wide, marked operational, last updated October 2024); SatNOGS DB entries for Meteor-M2-3 and M2-4 (LRPT at 137.9 to 137.912 MHz, 80 kbps entries, still listed operational in mid-2026); the usradioguy.com log of Meteor-M N2-2/2-3/2-4 (M2-4 switching between 137.1 and 137.9 MHz and between "72K" and "80K" modes in April and May 2024); rtl-sdr.com articles on M2-3 (OQPSK added to the demodulator for it). What this changes in the plan:
- 137.9 MHz is the usual channel today; 137.1 MHz was still used by a satellite in 2024, so the help does not say it is unused.
- 72 000 symbols/s is the classic LRPT rate and what the shipped decoder handles. The newer 80 000 symbols/s mode is described by hobbyists as the "interleaved" layout (an extra symbol interleaver and differential coding; SatDump decodes it with a separate deinterleaver). **Not implemented in 4b.** The `symbolRate` setting offers 80 000 (the demodulator then runs at that rate) and its help says plainly that the interleaved layout is not decoded yet. Whether a currently working satellite can be decoded without it is a question for the [HW] pass; M2-4 has been seen on 72K.
- Satellite health changes; help says "check a current listing (for example SatNOGS or an amateur satellite forum)" rather than naming satellites as working.

**Deviations from the plan text.**
- Reed-Solomon is the conventional (non dual-basis) representation: SatDump decodes Meteor LRPT with its dual-basis switch off (`rs.decode_interlaved(..., false, 4, ...)`), so the decoder does the same. The dual-basis tables are implemented and pinned against SatDump's published tables in `LrptRs.TablesAndGenerator`, but the Meteor path does not use them.
- Ambiguity search correlates only the 26 symbols of the encoded marker that do not depend on the bits before it (marker bit 6 onwards), not all 32. A false lock needs the correlation at three positions one frame apart, so noise never locks (`LrptLink.NoiseNeverLocks`).
- Frame lock drops after 8 frames in a row with neither a matching marker nor a valid Reed-Solomon result (rather than 8 marker misses), so a damaged marker on a frame whose data is fine does not count against the lock. A slip of up to 4 symbols is followed.
- The module has no `brokenModulation` setting and no colour view (Q4.4: the shell composes colour). Views are `ch1` to `ch6` and `activity`.
- Channel alignment: each channel's picture starts at the first strip of that channel and lines are numbered from the 43-packet loop, so channels that first appear in different loops can be off by one 8-row line from each other. The shell's colour composite aligns by row index. The [HW] pass should check this.
- Meteor recording (`.s` file) is Task 10 and not built; the `meteor_demodulator_interface.h` start/stop interface is unused (kept in the tree).
- Test file names follow the plan (`lrpt_link_test.cpp`, `lrpt_image_test.cpp`, `test_meteor_module.cpp`). The end-to-end test runs in about 3 s in Debug at a 300 kS/s sample rate (a 150 kHz decoder VFO must sit inside the band, which at a 150 kS/s file it does not), so it is not tagged slow.

**Evidence (Review Focus 5).** The synthetic encoder shares the production tables, so the round trips prove consistency only. Independent evidence: the CCSDS derandomiser's first bytes, the code's impulse response (G1 = 171, G2 = 133 inverted), the published dual-basis table entries and the palindromic generator polynomial, JPEG DC-only blocks computed by hand, and the AC Huffman table generated from the T.81 table as SatDump lists it. The format of the MSU-MR packet header, the 43-packet loop and VCID 5 come from SatDump's source and community notes, not from a specification. A real pass is the only proof.

## Implementation notes: Task 4, the Meteor gate (native lane, 2026-11-22)

**Gate result.** The Task 1 to 3 suites (`Lrpt*`, `Meteor.*`, `Lint.MeteorOwnerClean`, `EngineInit.ModuleListIncludesMeteor`) ran once at `-j 2` with no audio and no RTL-SDR: 32 of 32 passed in 14 s (Debug). A synthetic end-to-end picture is reached (`Meteor.SyntheticPassDecodesPicture`), so the plan's **fallback is not triggered** and pictures are not marked "not working". The card stays Experimental ("confirmed with synthetic signals only") and no weather preset is added (Q2).

**Review, bug-hunt and security pass over `src/lrpt/`** (Review Focus 1), read by the implementer: packet lengths are checked against `kMaxPacketData` and the frame before they index; the first-header-pointer is range-checked; the Huffman bit reader returns zero past the end and every read checks `left()`; MCU count, quantiser, header constants and APID are validated before use; the strip placement caps a gap at 32 lines and the picture at the row cap, and its recursion is bounded to one retry; sequence rollover is tracked in 64 bits. No defect found. One residual note for the [HW] pass: a strip sequence that goes backwards by less than 8 192 is counted as late and dropped, which is the safe choice but can lose a few lines after a long dropout.

**80 000 symbols/s (N2-3 and N2-4 "80K" mode): not implemented, honest handling.** The interleaved layout is out of scope for 4b (the plan does not ask for it). What the product does instead: no 80K preset is added; the `symbolRate` option is labelled "80 000 (not fully supported yet)" with help saying the interleaved layout is not decoded; and, new in Task 4, while 80 000 is selected the decoder's status sentence says "The 80 000 setting is not fully supported: the newer interleaved picture layout cannot be decoded yet." (`Meteor.EightyThousandSaysNotDecoded`). Whether a satellite working today can be received at 72K is a question for the owner's [HW] pass. Deferred: the symbol deinterleaver and differential decoding (see the SatDump source for the layout) as a possible 4c item.

## Implementation notes: Task 5, ISS analogue SSTV (native lane, 2026-11-22)

**Public references used for the mode parameters** (read and cross-checked; no code copied from any of them): Martin Bruchanov OK2MNM, "Specifications of the SSTV modes" (Robot 36, Martin M1, Scottie S1, PD tables); J. L. Barber N7CXI, "Proposal for SSTV Mode Specifications" (Dayton Hamvention 2000; the VIS code list and the 1100/1300/1200 Hz VIS tones); the mode timing tables published with the open-source slowrx receiver (cross-check only); the PD modes' timings as published by their designer Paul Turner VK3EEJ through the same tables. Tone map 1200 Hz sync, 1500 Hz black, 2300 Hz white. Every number is pinned as a literal in `engine/zeesdr_modules/sstv_decoder/src/modes.h`; the test-side encoder (`engine/tests/support/sstv_encoder.h`) types the numbers again itself, so a typo on either side fails a round trip. The planner's reading that ISS events usually use PD120 or PD180 is not verified by the implementer: the owner or the help text should say "check the current ARISS announcement".

**What shipped.** `sstv_decoder.dll` (ZeeSDR-own, off by default, no VFO, no DSP block and no thread while off, `_test` method, bundled list, `kDecoderModules`, package scripts): VFO 15 kHz locked, FM discriminator, one `rgb8` image view `picture` plus the `activity` log. Modes: PD120, PD180, Robot 36, Martin M1, Scottie S1, found from the VIS header (a well-formed header of another code logs "Heard an unsupported mode"). Each line is placed by its own 1200 Hz sync pulse, so a clock error of 150 ppm does not slant the picture (`Sstv.ClockErrorFollowedByLineSync`). A picture ends on all lines, 15 s without a sync pulse, or turn-off; the rows stay readable after turn-off and the next turn-on clears them (as Meteor).

**Deviations from the plan text.**
- The VFO output is 24 kS/s (the decoder halves it to 12 kS/s with a low-pass), not 12 kS/s. A 15 kHz-wide VFO cannot be sampled at 12 kS/s without aliasing its edges, and the extra Doppler headroom matters.
- The view is 640 x 512 rows (not 496). 320-wide modes are doubled in both directions (Robot 36 gives 480 rows, Martin and Scottie 512), so their aspect ratio is right; PD gives 496.
- The module has no writable settings (readouts only: mode, lines, state, status, outSeq). The plan lists none and the mode is automatic.
- `Sstv.Pd120RoundTrip` is not tagged slow: the decoder is plain code and the full 2 minute picture decodes in under a second. The module-level tests use Robot 36 (a short picture); PD120 through the engine is not run.
- Robot 36 colour uses the chroma of the neighbouring line instead of averaging a pair (one line of colour lag, invisible on pictures).

**Evidence and risks (Review Focus 5).** Tests prove: VIS for all five modes; round trips of a synthetic test card within a mean error of 6 to 8 levels out of 255; 150 ppm clock error; a 3.5 kHz carrier offset through the engine; noise, a bare leader tone, bad parity and unknown codes make no picture; a vanished signal ends the picture. They do not prove the real ISS signal: the Scottie S1 first-line layout (where the first sync pulse sits relative to the VIS stop bit) is modelled from the published line structure, not from a recording, and the YCrCb conversion is the JFIF full-range one. A live ISS event or a real SSTV recording is the final check ([HW]).

## Implementation notes: Task 8, APRS (native lane, 2026-11-22)

**References used** (public; no code copied): the APRS Protocol Reference 1.0.1 (Tapr, 2000) for the position, compressed position, Mic-E, object, message and status formats; the AX.25 Link Access Protocol v2.2 (Tapr, 1998) for the address block, UI frames and PID 0xF0; the CRC-16/X.25 parameters and its check value 0x906E from the public CRC catalogue (reveng); ITU-T V.23 / Bell 202 tone pair (1200 and 2200 Hz at 1200 baud). Independent literal checks pinned in tests: the CRC check value, the APRS101 plain-position example (49 03.50 N, 72 01.75 W) and compressed example (`/5L!!<*e7>7P[` is exactly 49 30 N, 72 45 W).

**What shipped.** `aprs_decoder.dll` (ZeeSDR-own, off by default, no VFO, DSP block or thread while off, `_test` method, bundled list, `kDecoderModules`, package scripts): VFO 12.5 kHz locked at 24 kS/s, FM discriminator, AFSK demodulator (one-bit correlators per tone with per-tone peak scaling and a DPLL bit clock), NRZI, HDLC with CRC-16/X.25, AX.25 UI parser (at most 8 digipeaters), APRS parser. One `sensitive` table view `messages` (500 rows; Time, From, To, Kind, Position, Comment or message) and an `activity` log that carries only "Packet received" and "Some packets arrived too fast to show". A token bucket (20 rows a second, burst 60) bounds the table and the log under a flood. Turning the decoder off clears the table. The engine never writes decoded content anywhere but the table: `Aprs.SourcesNeverLog` reads the sources, `Aprs.ModuleDecodesPacketsAndNeverLogsThem` records every engine event and the telemetry while a packet with a marker word is decoded. Text is cleaned by the engine's `cleanText` (`Aprs.ModuleCleansHostileComment` sends an ANSI escape, a bidi override, a bell and invalid UTF-8 through the whole chain).

**Deviations from the plan text.**
- The test-side encoder renders at 24 kS/s (the decoder's own rate) rather than 48 kS/s; the engine tests then FM-modulate it at 48 kS/s through the File source, so the VFO and discriminator are in the path. Clock errors of plus and minus 200 ppm are tested.
- The APRS first-use notice (Q8, `AprsNoticeAccepted`), the no-Copy rule for the table and the card are shell work (Task 7); the engine side marks the view `sensitive` and `describe` says so (`Aprs.DisabledCostsNothing`).
- No writable settings (readouts: packets, state, status, outSeq). No duplicate suppression: a digipeated packet heard twice shows twice.
- Mic-E is decoded from the destination field per chapter 10 as the planner reads it; the test vector was built by hand from those rules (no published example was available to check against offline), so Mic-E in particular needs a real packet from the [HW] batch to be called working. Weather is shown as plain text under its kind.

**Evidence (Review Focus 5).** Independent: the CRC check value and the two APRS101 position examples. Self-made: the AFSK round trips, the HDLC stuffing and the Mic-E vector. A real hear on 144.575 MHz is the final check ([HW]).

## Implementation notes: Tasks 6 and 7, the shell lane (2026-11-22)

**What shipped.**
- Pictures (Task 6): `DecoderImageViewModel` (a growing buffer per image view, Fit / Actual size, Turn upside down, Save picture...), `DecoderImagesView` (one tab per non-empty image view, built in code, pixel conversion and PNG encoding on the thread pool), `PngEncoder` (zlib from the framework, no new package), `PictureSaver`, `ColourComposer`, and the advanced `app.decoders` settings `autoSavePictures` and `picturesFolder` (the folder control, same rules as the Recorder's folder).
- Cards (Task 7): the Meteor card stays labelled Experimental (no weather-satellite preset, owner ruling); an ISS SSTV card with the always-visible "pictures may show people" line; an APRS card with the first-use notice (`AprsNoticeAccepted`, the pager notice's pattern, Cancel sends nothing, a self-test's acceptance is never saved). Every card has a "What do I need?" help text (what it shows, what you need, how to start, why you might see nothing). Presets `iss-sstv.json` and `aprs-nz.json` only offer their decoder.

**Deviations from the plan text.**
- The picture is saved after 120 s without a new row only when it has at least 64 rows; the same minimum applies at a generation change and at turn-off. Automatic saves keep the picture as it arrived; a manual Save keeps Turn upside down.
- Turn-off waits (at most 10 s) for the file, so a picture is on disk before the decoder goes; a file is written under a temporary name and moved into place, so a closed app never leaves half a picture under the real name.
- Meteor channel views are `ch1` to `ch6` for APIDs 64 to 69. The colour picture (R = G = channel 2, B = channel 1) is a seventh image view made by the tab, built only while both channels are of the same generation and aligned by row index.
- Presets carry a new optional `"wizard": false` key (`Preset.InWizard`) so the two new presets are in the picker and the palette but not in the first-run wizard (the wizard still offers ten choices).
- The two UI tests the plan lists (`UiDecoders.CloseWhileSavingExitsCleanly`, `UiDecoders.SensitiveAprsTableHasNoCopyOrSave`) are not written yet: the UI suite runs only on release candidates. The APRS table uses the same sensitive table control as the pager's (no selection, no context menu, no Copy), which the existing pager UI test covers.
- `DecoderOutputClient.NeverLogsSensitiveRows` is extended by `NeverLogsSensitiveAprsRows` (reserved test callsigns, a position, a comment, a failed fetch).
- Not run on hardware or in the UI: the picture view is built and compiled but its look (Fit, rotation, tab changes while a pass arrives) is for the owner's check.
