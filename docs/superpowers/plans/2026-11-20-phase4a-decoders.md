<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# ZeeSDR Phase 4a: Decoders (pagers, weather-satellite pictures, custom views) Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Let a beginner with an RTL-SDR in New Zealand turn radio signals into something they can read and look at. Phase 4a has two deliverables:
- **Pager messages.** POCSAG pagers, shown as a live table, with a plain warning about the law and privacy first.
- **Weather-satellite pictures.** Meteor-M LRPT pictures that build up line by line during a pass and are saved as PNG.

Underneath both is the generic **custom-views infrastructure** of spec §6.3: an engine contract for decoder output, and shell `table`, `log`, `image` and `meter` views that any later decoder reuses. A VOR receiver (the direction to an airport beacon) is the stretch decoder that proves the `meter` view.

**Architecture:** Two lanes in parallel git worktrees that meet at two merge points, as in 3a and 3b.
- **Lane N (native, C++):** the decoder-output library `zeesdr::decoders::DecoderOutput` in `zeesdr_core`, which carries the "decoder protocol 1" contract over the existing ABI v3 `zse_call` plus telemetry. Then three SDR++ decoder modules ported to descriptors: `pager_decoder`, `meteor_demodulator` (extended with an LRPT picture decoder) and `vor_receiver`.
- **Lane S (shell C# + app WinUI):** a protocol client, the four view-models and controls, a **Decoders** section (the spec's "+ Add tool" picker), a bottom **output pane** with one tab per running decoder, the pager notice, picture saving and decoder presets. All of it is built against the contract written below and a `FakeEngine` until the merge points.

**No ABI change:** the engine stays at ABI **3** and the renderer at ABI **2**. Everything goes through `zse_call`, telemetry, `zse_enable_instance`, `zse_tune_vfo` and `zsr_set_vfo_label`, which already exist (P3).

**Tech Stack:** Unchanged from 3a/3b: .NET SDK 10.0.404, Windows App SDK 1.8 (`Microsoft.WindowsAppSDK.WinUI` 1.8.260803003), CommunityToolkit.Mvvm 8.4.2, System.Text.Json (source-generated), MSTest 4.5.3, FlaUI.UIA3 4.0.0; C++20, CMake, vcpkg. Pictures use WinUI `WriteableBitmap` and `Windows.Graphics.Imaging.BitmapEncoder` (both in the SDK). No new NuGet package and no new vcpkg port (P13).

**Spec:** `docs/superpowers/specs/2026-11-15-zeesdr-design.md`. Binding sections:
- §6.3, custom views: `table`, `log`, `image`, `meter`; "Modules declare which they use; the shell renders them. No module draws its own UI."
- §8, the Decoders row; §9 item 4.
- §5.1, the engine C ABI ("custom views: pull frames"); §5.3, "+ Add tool".
- §6.1–§6.5: descriptors with full help, Simple vs Advanced, task presets (`weather-satellites`, `pagers`), and the security note.
- §1 (product rules), §3 (constraints: RTL-SDR only), §12 (testing).

Inputs:
- The 3a plan `2026-11-20-phase3a-listening-tools.md` and its pre-flight rulings (B1 engine tasks, B2 doorbell plus `hits` method, I6 files to update for new modules). The 3b plan and its pre-flight rulings.
- `docs/module-porting.md` on `phase3a-native`, especially "Telemetry", "Module methods (ABI v3)", "Engine tasks" and the **hard rule**, and "Folder settings".
- `engine/zeesdr/abi/zeesdr_engine.h` (ABI 3), `engine/zeesdr/engine.cpp` (`kDefaultModules`, `kBundledModules`, `ensureBundledModules`).
- The scanner on `phase3a-native` (`misc_modules/scanner/src/{main.cpp,scan_logic.h}`: `HitRing`, `hitsMethod`, `_test` method), which is the model for rings and doorbells.
- `engine/sdrpp/decoder_modules/*/src/*` (upstream, unported).
- `app/src/ZeeSDR.Shell/{Engine/IEngineClient.cs,Scanning/FmStationFinder.cs,Settings/SectionMapper.cs,Settings/AppDisplaySchema.cs,Presets/*}` and `app/src/ZeeSDR.App/Views/RecordingsSection.cs` on `phase3a-shell`.

**Owner decisions applied (2026-11-20):**
- The owner is a beginner with an RTL-SDR only, in New Zealand. Decoders are ranked by what that person can receive and enjoy (P1).
- Phase 4 is split into **4a** (this plan: the highest-value decoders plus the custom-views infrastructure) and **4b** (the rest, outlined in ROADMAP.md).
- Beginner rules carry through: help for every setting, presets for decoders, a plain explanation of what each decoder shows, and no growth of the Simple view.
- Decoders use no CPU unless the user turns them on.
- ABI changes are additive only, and 4a needs none.
- Local tests are the gate, and hardware checks go to the owner's [HW] batch.

## Global Constraints

- Every new source file starts with an SPDX line: `// SPDX-License-Identifier: GPL-3.0-or-later` (C#, C++), `<!-- … -->` (XAML, csproj, Markdown), `# …` (CMake, PowerShell, YAML). JSON data files can't carry one.
- **Platform, projects, packages:** as 3a. Windows 10 1809+, x64. Package versions live only in `app/Directory.Packages.props`. No new NuGet package and no new vcpkg port. Vendored source is allowed only under P13's rule.
- **ABIs:** `zse_abi_version() == 3` and `zsr_abi_version() == 2` throughout. Nobody edits `engine/zeesdr/abi/zeesdr_engine.h` or `render/include/zeesdr_render.h`. A task that finds it needs an ABI change stops and reports. The change would be ABI v4, additive, and confined to one task that also bumps `ShellComposition.EngineAbi` in the same commit.
- **Decoder protocol 1** (Shared contracts) is the only engine↔shell surface for decoder output. Its JSON shapes are as frozen as an ABI: fields may be added and never renamed or removed, and `describe` reports `"protocol": 1`.
- **Lanes and file ownership:**
  - Lane N owns `engine/**`, `render/**` and `test-data/decoders/**`.
  - Lane S owns everything under `app/**` and `presets/**`.
  - Neither lane touches `ShellComposition.cs` constants.
  - A task that must touch the other lane's files says so in its Files list.
- **CPU (owner rule):**
  - A decoder instance that is not enabled creates no VFO, starts no DSP block and runs no thread. The constructor registers settings, methods and config only; `enable()` builds and starts the chain.
  - Bundled decoder instances are **disabled by default**, on fresh configs and when `ensureBundledModules` adds them to existing ones.
  - Applying a preset never enables a decoder (P10).
  - Each decoder module has a `_test` method (only under `ZEESDR_TESTING`) returning `{"runningBlocks": n, "threads": n}`. Its test asserts zeros while the decoder is disabled.
- **Threading:** as 3a/3b plus ruling B1.
  - DSP and worker threads never take `Engine::apiMutex()`. They write into `DecoderOutput` (its own mutex, held only for copies) and post engine tasks for anything that must go through the API.
  - Methods return within 100 ms.
  - Destructors and `disable()` follow the **hard rule** in `docs/module-porting.md`: join the posting threads, `unregisterOwner`, then `cancelEngineTasks` again.
  - Shell: every `zse_*` call runs on the `EngineWorker`. Doorbell handling coalesces: at most one `rows`/`image` fetch in flight per decoder, plus a follow-up when the doorbell rang meanwhile.
  - Pixel conversion and PNG encoding run on the thread pool, never on the UI thread or the engine worker.
- **No XAML work after `Window.Close`:** every new timer, dispatcher callback, dialog continuation, picker continuation and PNG-save continuation returns at once when `UiLifetime.IsClosed` and joins `QueueUiWorkForClose`. Every UI test that closes the app asserts exit code 0.
- **Controls never send a value the user didn't pick.** Loading the Decoders section, the output pane, a preset card or a decoder's settings sends nothing to the engine. A decoder is turned on only by its **Turn on** button, the palette's "Turn on …" item or a preset card's "Turn on the decoder" button. The 1c `settings-untouched` self-test step still passes with the new section expanded.
- **Untrusted input:** everything a decoder decodes is untrusted. That covers pager text and addresses, LRPT packets and their lengths, and image dimensions.
  - Engine: `zeesdr::decoders::cleanText` (Shared contracts) on every text cell, log line and status. Every length is checked before it indexes, and every ring and image is bounded.
  - Shell: `DecoderProtocol` re-validates every shape and size and runs text through `NameSanitizer.Clean`.
  - Both sides: a malformed item is dropped and counted, never thrown past the client.
- **Privacy (P4):**
  - Pager message text and addresses exist only in memory. Neither the engine log (`flog`, `ZSE_EVT_LOG`), the shell `FileLog`, telemetry, the self-test output nor screenshots ever contain real ones.
  - Sensitive views offer no Copy, Save or Export, and are cleared when the decoder is turned off and at exit.
  - Docs and tests use synthetic messages only.
- **Product rules (§1):**
  - Every new descriptor has `help.short`; every non-readOnly one also has `detail`, `effect` and `whenToChange` (engine `Lint.*`, shell `SchemaLint`, `HelpCoverage.EveryRowSettingHasFullHelp`).
  - Shell copy lives in the help pack under keys pinned in `HelpKeys`.
  - **The Simple setting count stays exactly 10** (`UiSettings.SimpleShowsAboutTenControls`). Every decoder descriptor and every `app.decoders/*` setting is advanced-tier. The Decoders section's cards and the output pane are section UI, like Bookmarks and Recordings.
  - Jargon is explained where it first appears: "POCSAG" is "the pager system most networks use"; "LRPT" is "the digital picture signal Meteor satellites send"; "VOR" is "an aircraft navigation beacon"; "radial" is "the direction from the beacon to you".
- **Tests** (as 3a):
  - Every test has `[Timeout(ms, CooperativeCancellation = true)]` and passes `TestContext.CancellationToken` to every `Bounded` wait. Shell tests ≤ 10 000 ms, Native ≤ 60 000, App ≤ 180 000.
  - Real conditions, never fixed sleeps.
  - Engine module tests run in `zeesdr_module_tests` on the default `module_env` config and restore any decoder they enable.
  - Native and App assemblies stay `[assembly: DoNotParallelize]`. Tests never play sound.
  - UI tests start with `UiSession.RequireDesktop()`, run at 1024 DIP, and pass `--skip-onboarding`.
  - Tests never need hardware, a GPU (WARP), elevation, the network or audio devices.
  - A test named here without listed assertions still needs one assertion that fails if the named behaviour is removed.
- **Build** (from `. scripts/devshell.ps1`, PowerShell 5.1, no `&&`):
  - Native: `cmake --build build/all-x64-<cfg> -j 6`; tests `ctest --test-dir build/all-x64-<cfg> -j 2 --output-on-failure [-R <regex>]`.
  - App: `scripts/build-app.ps1 -Configuration <cfg>` and `scripts/test-app.ps1 -Configuration <cfg> [-Filter <expr>]` (`MaxCpuCount` 2 in `app/tests/zeesdr.runsettings`; keep it).
  - C#: `TreatWarningsAsErrors`, nullable, `latest-recommended`, source-generated JSON only.

### CPU-throttle and workspace notes for implementers (read before every task)
- This machine is shared and both lanes build on it.
  - Native builds use `-j 6`. When both lanes build natively at once, set `$env:ZEESDR_JOBS = 3` in each shell. CTest uses `-j 2`, and `dotnet test` uses `MaxCpuCount` 2.
  - Never run two full app test runs at once. Run your task's filtered tests, and the full suites only at the batch points.
- **Never search the whole disk.** Search and read only inside your worktree (`G:\ZeeSDR-wt\phase4a-native` or `G:\ZeeSDR-wt\phase4a-shell`), with Grep/Glob rooted there. Never scan `C:\`, `G:\` or the user profile, and never enumerate the real `%USERPROFILE%` or Pictures folder from tests.
- Commits are signed with the owner's key.
- **Local tests are the gate.** CI is unavailable, so record local totals in the handoff. Push only at batch points, if at all: Lane N after Tasks 2 and 4, Lane S after Tasks 9 and 10.

## Review Focus

1. **Hostile or flooding decoder output.**
   - Cases: a pager burst of 1 000 messages in a second; a 10 KB alphanumeric message; text full of control characters, ANSI escapes, bidi overrides, NUL padding and bytes that aren't UTF-8; noise that happens to look like a sync word; LRPT packets that claim a length past the frame; an image chunk whose base64 doesn't match its row count.
   - Expected: rings stay bounded and the UI stays responsive (coalesced fetches). The table says "Some messages arrived too fast to show" when it skipped rows. Text is cleaned and clipped. Noise produces no messages (every codeword is BCH-checked) and no picture rows. Bad packets and chunks are dropped and counted.
   - Tests: Task 1 `DecoderOutput.RingBoundedAndGapReported`, `DecoderOutput.CleanTextRules`; Task 2 `Pager.NoiseMakesNoMessages`, `Pager.BurstStaysBounded`; Task 3 `LrptLink.OversizedPacketLengthDropped`; Task 6 `DecoderProtocol.ImageChunkSizeMismatchDropped`, `DecoderOutputClient.CoalescesDoorbells`, `DecoderOutputClient.GapRaisesNotice`.
2. **Turning decoders on and off while things happen.**
   - Cases: on/off twenty times while the source streams; turning off while the worker posts a task; the source stops or the dongle is unplugged mid-decode; the app closes while a decoder runs and while a picture is being saved; deleting a decoder instance while it decodes.
   - Expected: no deadlock and no crash. The decoder's VFO disappears on Off. Sensitive rows are cleared. A picture with rows is saved before the decoder stops (P9). The app exits with 0.
   - Tests: Task 1 `Decoders.ToggleWhileStreamingNoDeadlock` (`--repeat until-fail:20`); Task 2 `Pager.DeleteWhilePostingHardRule`; Task 4 `Meteor.DisableSavesNothingButKeepsRowsReadable`; Task 9 `UiDecoders.CloseWhileDecodingExitsCleanly`; Task 10 self-test `decoders-close`.
3. **The decoder's frequency drifts away from what you hear.**
   - Cases: "Follow the radio" is on and the user drags the radio VFO fast; the centre is retuned so the decoder VFO falls outside the band; a File source recording with a locked centre; the user drags the decoder VFO by hand while following; the radio VFO is turned off.
   - Expected:
     - Following sends at most 4 retunes a second, plus the final position. A drag of the decoder VFO turns following off and says so.
     - Outside the band, the decoder's status says "The decoder's frequency is outside what the radio is receiving" and the decoder posts nothing.
     - With a locked centre, following only moves inside the recording.
     - Decoder VFOs never become the selected VFO, so the station label and Radio section never follow a decoder.
   - Tests: Task 8 `DecodersViewModel.FollowThrottledToFourPerSecond`, `…ManualDragStopsFollowing`, `…OutOfBandStatus`; Task 1 `Decoders.DecoderVfoNeverSelected`.
4. **A picture that can't finish normally.**
   - Cases: the satellite sets mid-pass, so rows stop; the signal fades in and out, so rows are missing; the day channels change to night channels mid-pass; the pass runs past the 8 192-row cap; the pictures folder is missing, read-only or on a full drive; Save is pressed for a 0-row picture.
   - Expected:
     - Missing strips become black rows at the right height, so channels stay aligned.
     - Reaching the cap saves the picture and starts a new one (generation + 1).
     - The automatic save writes a valid PNG or one plain sentence that names the folder.
     - Save is disabled while the picture is empty.
   - Tests: Task 4 `LrptImage.MissingStripsKeepAlignment`, `Meteor.CapStartsNewPicture`; Task 7 `DecoderImageViewModel.EmptyCannotSave`; Task 10 `PictureSaver.FolderProblemsGiveSentence`, `DecoderImageViewModel.AutoSaveOnIdleAndOnGeneration`.
5. **Pager privacy and the law.**
   - Cases: the user declines the notice; a preset for pagers is applied; the decoder runs for an hour; the shell log, crash-report folder or self-test output is inspected afterwards; the app is reopened.
   - Expected:
     - Declining leaves the decoder off. Applying the preset only offers it.
     - The table never holds more than 500 messages.
     - No message text or address appears in any file ZeeSDR writes.
     - Reopening shows an empty table.
   - Tests: Task 2 `Pager.MessagesNeverLogged`; Task 6 `DecoderOutputClient.NeverLogsSensitiveRows`; Task 8 `DecodersViewModel.PagerNoticeDeclinedStaysOff`, `PresetApplier.DecoderPresetOnlyOffers`; Task 9 `UiDecoders.SensitiveTableHasNoCopyOrSave`.

## Planner's calls (decisions made without asking; cost if wrong in brackets)

- **P1. Decoder ranking for a beginner with an RTL-SDR in New Zealand.** Audit of every upstream decoder module (state found in `engine/sdrpp/decoder_modules/`):

  | Rank | Decoder | Upstream state | Receivable in NZ with an RTL-SDR? | Phase |
  |---|---|---|---|---|
  | 1 | **Pager** (`pager_decoder`) | POCSAG works, but only at 2400 baud (the baud combo is a `// TODO`). Messages only go to `flog::debug`; "Show Messages" and "Record" are dead buttons. FLEX is a stub with dummy streams | Yes. Paging networks run on VHF/UHF in every city and need any antenna. The fastest "it works!" moment | **4a** (POCSAG; P5) |
  | 2 | **Meteor-M LRPT** (`meteor_demodulator`) | A QPSK/OQPSK demodulator only. It shows a constellation and writes soft symbols (`.s`) for SatDump, and makes **no picture** | Yes. Meteor-M satellites pass several times a day at 137.1/137.9 MHz. It needs a simple V-dipole and a pass time. NOAA APT is gone (NOAA-15/18/19 retired in 2025) | **4a**, with a new LRPT picture decoder (P6) |
  | 3 | **VOR** (`vor_receiver`) | Works: bearing and quality as `ImGui::Text` | Near airports (108–117.95 MHz). "Which way is the beacon from me" is fun and costs little | **4a stretch** (Task 5) |
  | 4 | **M17** (`m17_decoder`) | Works: audio plus link-setup fields (source/destination callsigns). Needs **codec2**, which is not a dependency today | Rare: a few NZ hams run M17. Needs a ham signal nearby | **4b** (codec2 vendored or ported) |
  | 5 | **KG-SSTV** (`kg_sstv_decoder`) | Unfinished: a symbol diagram only. Written against the old DSP API (`dsp::Reshaper`, `dsp::HandlerSink`), so it doesn't compile | Very rare | **4b**: re-check upstream; not ported unless upstream finishes it |
  | 6 | **DAB/DAB+** (`dab_decoder`) | An experiment: it writes `sync4.f32` to the working directory. No service list, no audio | NZ has had only DAB+ trials, and upstream makes no sound anyway | **Not ported**; help points to welle.io. Revisit if upstream finishes it |
  | 7 | **Weather sat (NOAA HRPT)** (`weather_sat_decoder`) | HRPT only; old DSP API (`dsp/noaa/hrpt.h` no longer exists), so it doesn't compile | No: NOAA POES is retired, and HRPT needs a 1.7 GHz dish | **Not ported** |
  | 8 | **ATV** (`atv_decoder`) | PAL, ~14.8 MS/s (625 × 945 × 25) | No: beyond the RTL-SDR's 2.4–3.2 MS/s, and NZ analogue TV ended in 2013 | **Not ported** |
  | 9 | **Falcon 9** (`falcon9_decoder`) | 6 MS/s at ~2.2 GHz; pipes video to `ffplay` with `popen` | No: out of the RTL-SDR's range, and it needs a dish | **Not ported** (`popen` of an external program is also a security smell) |
  | 10 | **RyFi** (`ryfi_decoder`) | Packets go to `flog` only | No one transmits it | **Not ported** |

  The best beginner decoders missing from upstream are **analogue SSTV** (ISS SSTV events on 145.800 MHz, easy in NZ) and **APRS**. They go on the 4b candidate list as ZeeSDR-own decoders, which needs owner approval (spec issue). [If the owner values M17 above VOR, swap Task 5 for a 4b item. The infrastructure doesn't change.]
- **P2. Split, lanes and merge points.**
  - 4a runs in two worktrees from `phase4`. `phase4` is a branch made from the final merged Phase 3 result (3a plus 3b; 3c carry-over is not required because 4a needs no receivers UI):
    - `G:\ZeeSDR-wt\phase4a-native` (branch `phase4a-native`, Lane N);
    - `G:\ZeeSDR-wt\phase4a-shell` (branch `phase4a-shell`, Lane S).
  - Merge points (each merges `phase4a-native` into `phase4a-shell`):
    - **M1** after Tasks 1–2 (protocol library plus pager), before the integration steps of Task 9;
    - **M2** after Task 4, and Task 5 if it landed, before Task 10.
  - Lane S builds Tasks 6–8 against the Shared contracts and `FakeEngine` before M1. Lane S uses `ZEESDR_NATIVE_BIN` from the Phase 3 build until M1, then Lane N's build bin.
  - [A contract drift between lanes: the contract below is exact, and Task 6's `FakeEngine` replays JSON copied from it.]
- **P3. No ABI change; decoder protocol 1 over `zse_call`.** Spec §5.1's "custom views: pull frames" is met with methods instead of a binary function:
  - `describe`, `rows`, `image` and `clear` on the decoder's owner;
  - one telemetry doorbell, `outSeq`, the scanner's `hitSeq` pattern (3a B2);
  - telemetry `state` and `status`.

  Images travel as base64 in JSON, at most 384 KiB of pixels per call. LRPT produces about 10 KB of pixels a second, so the cost is negligible. Turning a decoder on and off uses `zse_enable_instance`, moving it uses `zse_tune_vfo`, and its chip label uses `zsr_set_vfo_label`. [If [HW] item 9 shows a JSON image path costs over 2 % CPU, a binary `zse_read_blob` becomes ABI v4 in 4b. `video` and `constellation` views, which need frames, are 4b.]
- **P4. Pager privacy and New Zealand law.**
  - In New Zealand it is an offence to use or pass on the content of a radio message you were not meant to receive (Radiocommunications Act 1989, s 133). Pager messages also carry health and personal information (Privacy Act 2020). Listening is not the act the law targets; using and disclosing is. ZeeSDR shows the user what the law says and designs the decoder so that keeping or sharing messages takes deliberate effort outside ZeeSDR. [The section number is the planner's reading; [HW] item 2 asks the owner to confirm the copy. The UI never cites a section, only the plain rule.]
  - **Notice before first use:** turning the pager decoder on for the first time opens a dialog (exact copy in Task 8). **I understand** turns the decoder on and saves `PagerNoticeAccepted`; **Cancel** leaves it off. The notice can be read again from the decoder's ⓘ.
  - **Memory only:** at most 500 messages; nothing is written to disk. The `messages` view is `sensitive`, so it has no Copy, Save or Export, no multi-select and no palette search. It is cleared when the decoder is turned off and at exit.
  - **Never logged:** upstream's `flog::debug("[{}]: '{}'", addr, msg)` is removed. The `activity` log view says "Message received (1200 baud)", never the text or address. The shell never passes sensitive rows to `FileLog`, notifications, coaching or the command palette.
  - **Synthetic only:** tests, the self-test fixture, screenshots and docs use the synthetic messages of Task 2.
- **P5. Pager decoder.**
  - POCSAG only. FLEX is a stub upstream and moves to 4b, where it would have to be written from the specification; the protocol enum isn't exposed.
  - `baud` auto (default) runs three demodulator chains (512, 1200 and 2400 baud) on the one 24 kS/s VFO stream through a splitter, and deduplicates identical (address, function, text) within 2 s.
  - Each chain's FIR becomes a boxcar of `round(24000 / baud)` taps. Upstream's 10 taps match 2400 baud only. The fix lives in the module's own `pocsag/dsp.h`, never `core/src/dsp/`, with a `// ZeeSDR:` comment.
  - `invert` swaps the tones for networks that send them the other way round.
  - Columns: Time, Pager number (address), Function (0–3), Kind ("Text", "Numbers", "Tone only"), Speed (baud), Message.
  - Tone-only pages (an address with no message) are hidden unless `showToneOnly` is on.
  - [Auto at 512 baud may need more than 46.875 samples per symbol of M&M clock-recovery tolerance; Task 2's synthetic-signal test at 512 baud with ±200 ppm clock error pins it, and [HW] item 1 confirms.]
- **P6. Meteor LRPT pictures** (the largest piece; Tasks 3–4).
  - The upstream demodulator is kept: a 150 kHz VFO, 72 000 symbols/s QPSK or OQPSK, int8 soft symbols.
  - New pure code in `meteor_demodulator/src/lrpt/` turns soft symbols into pictures:
    1. a Viterbi decoder, k = 7, r = 1/2, CCSDS polynomials 171/133 octal;
    2. a sync search for the attached sync marker `0x1ACFFC1D` across the 8 QPSK phase and IQ-swap ambiguities, which locks on 3 consecutive markers and drops after 8 misses;
    3. the CCSDS derandomiser, `h(x) = x⁸+x⁷+x⁵+x³+1`, 255-byte period;
    4. Reed–Solomon (255,223), interleave depth 4, dual basis, so that one 1 024-byte CADU = the 4-byte marker + a 1 020-byte VCDU;
    5. M_PDU reassembly into CCSDS source packets;
    6. the Meteor MSU-MR image packets of APIDs 64–69 (14 MCUs of 8 × 8 pixels per packet, 196 MCUs per 1 568-pixel line strip), decoded as baseline JPEG-style DCT blocks with the standard luminance Huffman tables and the per-packet quality factor;
    7. channel images of 1 568 pixels wide that grow in 8-row strips.
  - Picture views: one `gray8` view per APID (titles: "Channel 1 (visible light)", "Channel 2 (near infrared)", "Channel 3 (short-wave infrared)", "Channel 4 (mid infrared)", "Channel 5 (thermal infrared)", "Channel 6 (thermal infrared)"), plus `colour` (`rgb8`). The colour view is R = APID 65, G = APID 65, B = APID 64 (the usual false-colour "2-2-1" composite), and is produced only while APIDs 64 and 65 both arrive. Night passes show the infrared channels.
  - `modulation` auto (default) alternates QPSK and OQPSK every 8 s until frames sync, then keeps the one that synced for the rest of the enable.
  - `symbolRate` 72 000 (default) or 80 000.
  - Images grow lazily (no up-front allocation). A picture is capped at 8 192 rows, after which a new picture starts.
  - Satellite pass prediction is not in 4a (it needs orbital elements from the internet). The help names free pass predictors in general terms and explains what to do: "Look up the next Meteor-M pass for your town, turn the decoder on a few minutes before, and leave it."
  - [Which Meteor-M satellites are active and on which frequency, symbol rate and modulation changes over the years. The auto modulation and the 72k/80k setting cover what is known, and [HW] item 4 confirms with a real pass. If Task 4 can't reach synthetic end-to-end pictures within the task, it lands the link layer plus the `activity` log ("Frames: 1 234 good, 12 repaired") and the picture half moves to 4b. The handoff records it.]
- **P7. The custom views** (spec §6.3) in the shell, all driven by `describe`:
  - **table:** columns from `describe`, newest at the top, at most `maxRows`, virtualised `ListView`, fixed-width time and number columns.
  - **log:** one line per row, newest at the bottom with auto-scroll unless the user scrolled up, at most `maxRows`.
  - **image:** a `WriteableBitmap` that grows as rows arrive; Fit / 100 %; Rotate 180° (northbound passes arrive upside down); Save picture…; one tab per non-empty image view.
  - **meter:** style `compass` (the VOR radial plus quality) or `level` (a bar), reading the telemetry keys named in `describe`.

  The views live in a bottom **output pane** below the waterfall: one tab per enabled decoder, collapsible, with a height splitter saved in `shell.json` (`DecoderPaneHeight`, 120–600 DIP, default 240). The pane hides when no decoder is on. Pop-out windows are 4b.
- **P8. The Decoders section** (spec §5.3 "+ Add tool"):
  - One card per decoder in `DecoderCatalog` whose module is loaded. A card has the title, a one-sentence explanation, a **Turn on/Turn off** button and a status line (telemetry `status`). When on, it also has "Move to where I'm listening" and the decoder's advanced settings rows.
  - The section is `AlwaysShown` (like Bookmarks and Recorder), collapsed by default, and its cards are section UI, so the Simple count stays 10.
  - Turning on calls `zse_enable_instance(instance, 1)`, then `zse_tune_vfo(instance, radioHz)` when "Follow the radio" is on (default) and the radio frequency is inside the band. Then it sets the chip label (`Pager`, `Meteor`, `VOR`).
  - Turning off calls `zse_enable_instance(instance, 0)`.
  - Palette: "Turn on/Turn off the pager decoder", "Show weather satellite pictures", and so on.
- **P9. Saving pictures.**
  - The shell saves a PNG of each non-empty image view when a picture ends. A picture ends when no new row has arrived for 120 s after at least 64 rows, when the generation changes (cap or clear), or when the decoder is turned off.
  - Pictures go to `app.decoders/picturesFolder`. The default `""` means `%USERPROFILE%\ZeeSDR Recordings\Pictures`, created on first save (the same OneDrive reasoning as 3a P8).
  - File name `meteor_<yyyy-MM-dd_HH-mm>_<view>.png`, with ` (2)`… on a clash; create-new only.
  - `app.decoders/autoSavePictures` (default on) controls the automatic save; **Save picture…** always works.
  - The PNG is encoded off the UI thread with `BitmapEncoder`. Failures give one plain sentence: "ZeeSDR couldn't save the picture in “{folder}”. Pick another folder in the Decoders settings."
- **P10. Presets for decoders.**
  - Presets gain an optional `"decoder": "<module name>"` field (`PresetCatalog` parses it; unknown modules are ignored).
  - Applying such a preset sets the radio as today, never enables the decoder, and shows on the preset card and in the Decoders section a button "Turn on the {decoder title}". One click turns it on, through the pager notice when needed.
  - `weather-satellites.json` gets `"decoder": "meteor_demodulator"` and a new note: "NOAA's picture satellites stopped in 2025. Meteor-M satellites pass a few times a day: turn on Weather satellite pictures a few minutes before a pass and the picture builds up as it flies over."
  - `pagers.json` gets `"decoder": "pager_decoder"` and a note that names the law in plain words.
  - New `vor-beacons.json` (only if Task 5 lands): "Airport beacons (VOR)", 108–117.95 MHz, AM, 25 kHz bandwidth, 50 kHz step.
- **P11. Bundled instances.** These are added to `kBundledModules` with a new `enabledByDefault = false` field, so `ensureBundledModules` adds them disabled. They are also added to `kDefaultModules`, `test_engine_init.cpp`'s module list and `package.ps1`'s required files (3a I6):

  | Instance (= settings owner = VFO name) | Module | VFO | Chip label |
  |---|---|---|---|
  | `Pager Decoder` | `pager_decoder.dll` | 12.5 kHz, locked, 24 kS/s, snap 1 Hz | `Pager` |
  | `Meteor Decoder` | `meteor_demodulator.dll` | 150 kHz, locked, 150 kS/s | `Meteor` |
  | `VOR Receiver` | `vor_receiver.dll` (Task 5) | as upstream (`VOR_IN_SR`), locked | `VOR` |

  The selected-VFO fallback (`vfos()` when the selected VFO goes away) prefers radio instances and never picks a decoder VFO. [Users who want two pager decoders: `zse_create_instance` still works; the catalog shows only the bundled instances in 4a.]
- **P12. The `app.decoders` owner** (shell, `AppDecodersSchema`, all advanced, group "Decoders", full help):
  - `followRadio`: bool, default true, "Keep decoders on the frequency I'm listening to";
  - `autoSavePictures`: bool, default true;
  - `picturesFolder`: folder, default `""`, using 3a's folder rules and control.

  `shell.json` adds `PagerNoticeAccepted` (bool) and `DecoderPaneHeight` (double, clamped by `Sanitize`).
- **P13. Dependencies and vendored code.**
  - No new vcpkg port or NuGet package.
  - Task 3/4 code is written from the public specifications: CCSDS 131.0-B (TM synchronisation and channel coding), CCSDS 132.0-B, the CCSDS Reed–Solomon dual-basis tables, ITU-T T.81 for the DCT and Huffman, and published Meteor-M LRPT format notes. Logic may be ported from a GPLv3-compatible project (for example SatDump, GPLv3) with its copyright line kept in the file header and a row in `docs/upstream-sync.md`'s third-party table.
  - No code from a project whose licence the implementer can't confirm.
  - codec2 (M17) is 4b's problem.
- **P14. Help and plain explanations** (help pack `decoders.*`, `pager.*`, `meteor.*`, `vor.*`). Each decoder card's ⓘ answers four questions: what it shows, what you need (antenna, place, time), how to start, and why you might see nothing. Exact one-sentence summaries:
  - Pager: "Shows the short text and number messages that pager networks send to doctors, fire crews and businesses."
  - Meteor: "Turns the signal of a passing Russian Meteor-M weather satellite into a picture of the clouds below it."
  - VOR: "Tells you which direction you are from an airport's navigation beacon."

  No new TeachingTip is added (3a P16).
- **P15. Telemetry `state` values** (protocol 1): `off` (disabled), `waiting` (on, nothing decoded in the last 10 s), `receiving` (something decoded in the last 10 s), `outOfBand` (the decoder VFO's `signalDbfs` is null while the source runs). `status` is one plain sentence per state and decoder; the exact copy is in the module tasks.
- **P16. What is deliberately left out of 4a:** FLEX, M17, constellation and video views, Meteor `.s` soft-symbol recording ("Save raw data for SatDump"), pass prediction, pop-out output windows, a second instance of a decoder from the UI, and decoding a recording faster than real time.

## Spec issues found (for the owner)

- §8 "Decoders: … ATV, Falcon 9, KG-SSTV, others present upstream": ATV, Falcon 9, NOAA HRPT, DAB and RyFi are not ported. They are out of the RTL-SDR's range, broken or experimental upstream, or have no transmitters (P1). KG-SSTV is re-checked in 4b.
- §6.3 `constellation` and `video` views: 4b, or never for video (no receivable producer).
- §5.1 "custom views: pull frames": implemented as decoder protocol 1 over `zse_call`, with no new C function (P3).
- §3 "strictly sequential": 4a runs two lanes, as 3a and 3b did, on the owner's instruction.
- Not in SDR++ but the best beginner decoders: analogue SSTV and APRS. They are proposed for 4b as ZeeSDR-own modules, which needs owner approval.
- §6.5 lists "NOAA/Meteor weather satellites" as one preset; NOAA is gone, and the preset now points at Meteor (P10).

## Hooks for 4b

- `DecoderOutput` and the four shell views take any new decoder without shell changes beyond a `DecoderCatalog` entry and help keys.
- Planned uses:
  - an M17 call log (`log` plus `table`);
  - FLEX (the pager `messages` view, unchanged);
  - SSTV (`image`);
  - a constellation (a new `points` view kind: protocol 1 gains a field, additive).
- `outOfBand` and "Follow the radio" are generic.

---

## Shared contracts (written now so both lanes can code against them)

Tasks implement these exactly; bodies are the implementer's.

### Decoder protocol 1 (engine ↔ shell; JSON over `zse_call` and telemetry)

The owner is the decoder instance (P11). Errors use the ABI v3 rules: bad JSON types give `ZSE_ERR_TYPE_MISMATCH`, an unknown view or out-of-range number gives `ZSE_ERR_OUT_OF_RANGE`, and unknown methods give `ZSE_ERR_NOT_FOUND`.

**Telemetry** (readOnly descriptors in group "Status"):

| key | type | meaning |
|---|---|---|
| `state` | string | `off` \| `waiting` \| `receiving` \| `outOfBand` (P15) |
| `status` | string | one plain sentence, ≤ 200 bytes |
| `outSeq` | int | doorbell: +1 on every row, image change or clear in any view; never carries data |

**`describe {}`**:

```json
{"protocol": 1, "title": "Pager messages",
 "views": [
  {"id": "messages", "kind": "table", "title": "Messages", "sensitive": true, "maxRows": 500,
   "columns": [{"id": "time", "title": "Time", "kind": "time"}, {"id": "address", "title": "Pager number", "kind": "number"},
               {"id": "function", "title": "Function", "kind": "number"}, {"id": "type", "title": "Kind", "kind": "text"},
               {"id": "baud", "title": "Speed", "kind": "number"}, {"id": "text", "title": "Message", "kind": "text"}]},
  {"id": "activity", "kind": "log", "title": "What's happening", "sensitive": false, "maxRows": 200},
  {"id": "colour", "kind": "image", "title": "Colour", "sensitive": false, "width": 1568, "format": "rgb8", "maxHeight": 8192},
  {"id": "bearing", "kind": "meter", "title": "Direction", "sensitive": false, "style": "compass",
   "keys": {"value": "bearingDeg", "quality": "qualityPct"}}]}
```

(The four view kinds are shown in one example; each decoder declares its own.) Limits: at most 16 views, ids `^[a-z][a-zA-Z0-9]{0,31}$`, titles ≤ 64 bytes, at most 12 columns, `maxRows` 1–2000, `width` 1–4096, `maxHeight` 1–16384, `format` `gray8` (1 byte per pixel) or `rgb8` (3 bytes per pixel).

**`rows {"view": id, "sinceSeq": n, "max"?: m}`** (table and log views; `max` default 200, clamped 1–500; a negative `sinceSeq` counts as 0):

```json
{"generation": 3, "firstSeq": 41, "lastSeq": 57,
 "rows": [{"seq": 56, "whenMs": 1795600000000, "cells": [1795600000000, 1234567, 0, "Text", 1200, "TEST MESSAGE 1"]}]}
```

- Rows are returned oldest first, with `seq > sinceSeq`, up to `max`.
- **Gap rule:** `firstSeq > sinceSeq + 1` means rows were dropped before the reader saw them.
- Cell types follow the column kinds: `time` is ms since the Unix epoch (number), `number` a finite number, `frequency` Hz (number), and `text` a string of ≤ 1 024 bytes, already cleaned. A log row has one text cell of ≤ 300 bytes.
- `generation` changes on `clear`. A reader that sees a new generation drops its rows and reads from `sinceSeq` 0.

**`image {"view": id, "fromRow": r, "maxRows"?: k}`**:

```json
{"generation": 1, "width": 1568, "height": 640, "format": "gray8", "fromRow": 512, "rowCount": 128, "data": "<base64>"}
```

- `data` is the base64 of `rowCount × width × bytesPerPixel` bytes, rows top to bottom.
- `rowCount` is at most `k` (default 256), at most `height − fromRow`, and at most `floor(393216 / (width × bpp))`.
- `fromRow ≥ height` gives `rowCount` 0 and empty `data`.
- A new picture (cap or `clear`) increments `generation` and restarts `height` at 0.

**`clear {"view"?: id}`** → `null`. Clears one view or all, increments their generation and rings the doorbell.

### Engine C++ (`engine/zeesdr/decoders/decoder_output.{h,cpp}`, namespace `zeesdr::decoders`, exported with `ZEESDR_API`; Task 1)

```cpp
enum class ViewKind { Table, Log, Image, Meter };
enum class CellKind { Time, Text, Number, Frequency };
enum class PixelFormat { Gray8, Rgb8 };
enum class State { Off, Waiting, Receiving, OutOfBand };
struct Column { std::string id, title; CellKind kind; };
struct ViewSpec {
    std::string id, title; ViewKind kind; bool sensitive = false;
    std::vector<Column> columns; int maxRows = 500;                          // Table, Log
    int width = 0; PixelFormat format = PixelFormat::Gray8; int maxHeight = 8192; // Image
    std::string meterStyle; nlohmann::json meterKeys;                         // Meter
};
class ZEESDR_API DecoderOutput {
public:
    DecoderOutput(std::string owner, std::string title, std::vector<ViewSpec> views); // throws std::invalid_argument on a spec outside the limits
    bool registerMethods();          // describe, rows, image, clear; false if the owner already has one of them.
                                     // No unregister: the module's methods().unregisterOwner(name) removes them (hard rule order)
    // Any thread, never takes Engine::apiMutex(); the doorbell is published with publishIfStreaming:
    void addRow(std::string_view view, std::vector<nlohmann::json> cells);      // cells cleaned/validated per column kind
    void log(std::string_view text);                                            // to the first Log view, with the current time
    bool appendImageRows(std::string_view view, const uint8_t* pixels, int rows); // false (nothing appended) at maxHeight
    void newPicture(std::string_view view);                                     // generation + 1, height 0
    // Control threads (enable/disable, settings handlers):
    void clear();                                    // every view; also clears sensitive data
    void setState(State s, std::string_view status); // telemetry "state"/"status" (direct publish)
    int64_t outSeq() const;
};
ZEESDR_API std::string cleanText(std::string_view in, size_t maxBytes);
```

`cleanText` rules (Task 1 tests them):
- Invalid UTF-8 becomes U+FFFD.
- Trailing NUL, ETX (0x03) and EOT (0x04) are removed.
- TAB, CR and LF become one space.
- Other C0 controls, DEL and C1 controls (U+0080–U+009F) are removed. ESC is removed together with an ANSI CSI sequence that follows it (`ESC [` … final byte 0x40–0x7E).
- Bidi controls U+200E/F, U+202A–U+202E and U+2066–U+2069 are removed.
- Runs of spaces collapse; the result is trimmed and cut at `maxBytes` on a UTF-8 boundary.

### Module contracts (Tasks 2, 4, 5; read by Tasks 8–10)

**`Pager Decoder`** (all `Tier::Advanced`, group "Pager decoder"):

| key | type | values | default | notes |
|---|---|---|---|---|
| `baud` | enum | `auto` "Find it automatically", `512`, `1200`, `2400` | `auto` | P5 |
| `invert` | bool | | false | "Swap the two tones" |
| `showToneOnly` | bool | | false | "Show pages that carry no message" |
| `messages` | int | readOnly | | count since turned on |
| `state`, `status`, `outSeq` | | readOnly | | protocol 1 |

Views: `messages` (table, sensitive, 500, the columns above), `activity` (log, 200). Status copy:
- waiting: "Listening for pager messages. Tune the decoder onto a channel with short chirping bursts."
- receiving: "Receiving pager messages."
- outOfBand: "The decoder's frequency is outside what the radio is receiving."

**`Meteor Decoder`** (all `Tier::Advanced`, group "Weather satellite pictures"):

| key | type | values | default |
|---|---|---|---|
| `modulation` | enum | `auto` "Find it automatically", `qpsk` "QPSK", `oqpsk` "OQPSK" | `auto` |
| `symbolRate` | enum | `72000` "72k (usual)", `80000` "80k" | `72000` |
| `brokenModulation` | bool | upstream's option, help: "Leave off unless a guide for your satellite says to turn it on." | false |
| `locked` | bool | readOnly: frames are syncing | |
| `signalQuality` | int | readOnly, 0–100 (share of good frames over the last 10 s) | |
| `lines` | int | readOnly: rows in the current picture | |
| `channels` | string | readOnly, e.g. `"1, 2, 4"` | |
| `state`, `status`, `outSeq` | | readOnly | |

Views: `colour` (image, `rgb8`, 1568), `ch1`–`ch6` (image, `gray8`, 1568), `activity` (log, 200). Activity lines (exact):
- "Looking for the satellite's signal."
- "Locked onto the signal (QPSK, 72k)."
- "A new picture started."
- "Signal lost: the satellite may have gone below the horizon."
- "Frames: {good} good, {fixed} repaired, {bad} lost."

The last line is posted at most every 30 s while locked. Status copy:
- waiting: "Waiting for a Meteor-M satellite. Turn this on a few minutes before a pass."
- receiving: "Receiving a picture."
- outOfBand: as the pager's.

**`VOR Receiver`** (Task 5): readOnly `bearingDeg` (0–359.9, the radial: the direction from the beacon to you), `qualityPct` (0–100), `state`, `status`, `outSeq`. Views: `bearing` (meter, compass), `activity` (log).

### Shell (C#; Tasks 6–8)

```csharp
namespace ZeeSDR.Shell.Decoders;
public enum DecoderViewKind { Table, Log, Image, Meter }
public enum CellKind { Time, Text, Number, Frequency }
public enum PixelFormat { Gray8, Rgb8 }
public enum DecoderState { Off, Waiting, Receiving, OutOfBand }
public sealed record DecoderColumn(string Id, string Title, CellKind Kind);
public sealed record DecoderView(string Id, DecoderViewKind Kind, string Title, bool Sensitive, IReadOnlyList<DecoderColumn> Columns,
    int MaxRows, int Width, PixelFormat Format, int MaxHeight, string? MeterStyle, IReadOnlyDictionary<string, string> MeterKeys);
public sealed record DecoderDescription(int Protocol, string Title, IReadOnlyList<DecoderView> Views);
public readonly record struct DecoderCell(string? Text, double? Number);
public sealed record DecoderRow(long Seq, DateTimeOffset When, IReadOnlyList<DecoderCell> Cells);
public sealed record RowBatch(long Generation, long FirstSeq, long LastSeq, IReadOnlyList<DecoderRow> Rows);
public sealed record ImageChunk(long Generation, int Width, int Height, PixelFormat Format, int FromRow, int RowCount, byte[] Pixels);
public static class DecoderProtocol   // pure; every method returns null (and counts a drop) on any shape/limit violation
{
    public static DecoderDescription? ParseDescription(string json);
    public static RowBatch? ParseRows(string json, DecoderView view);
    public static ImageChunk? ParseImage(string json, DecoderView view);
    public static DecoderState ParseState(string? value);
}
public sealed class DecoderOutputClient : IDisposable
{
    public DecoderOutputClient(IEngineClient engine, string owner, IUiDispatcher ui, Action<string> log);
    public DecoderDescription? Description { get; }
    public Task<bool> StartAsync(CancellationToken ct);        // describe; false when the owner doesn't speak protocol 1
    public void OnTelemetry(string key, JsonElement value);    // outSeq rings the doorbell; state/status update properties
    public DecoderState State { get; } public string? Status { get; }
    public event Action<DecoderView, RowBatch, bool /*gap*/>? RowsArrived;
    public event Action<DecoderView, ImageChunk>? ImageArrived;
    public event Action<DecoderView>? ViewReset;               // new generation
    public Task ClearAsync(string? viewId);
}
public sealed record DecoderInfo(string Module, string Instance, string VfoLabel, string HelpPrefix, bool NeedsNotice, string? PresetId);
public static class DecoderCatalog { public static IReadOnlyList<DecoderInfo> Known { get; } }   // pager, meteor, vor (P11)

namespace ZeeSDR.Shell.Engine;   // IEngineClient gains (FakeEngine implements; EngineHost calls zse_enable_instance)
//   Task<EngineResult> EnableInstanceAsync(string instance, bool enabled);
//   Task<EngineResult<IReadOnlyList<ModuleInstanceInfo>>> ListInstancesAsync();   // parses zse_list_modules "instanceInfo"
// public sealed record ModuleInstanceInfo(string Module, string Instance, bool Enabled);
```

## File Structure

```
Lane N
engine/zeesdr/decoders/{decoder_output.h,decoder_output.cpp,clean_text.cpp}                CREATE (T1)
engine/zeesdr/{CMakeLists.txt,engine.cpp,view/vfo_registry.cpp}                             MODIFY (T1: library, bundled-disabled, selection fallback)
engine/CMakeLists.txt  engine/tests/CMakeLists.txt                                          MODIFY (T1, T2, T4, T5: options, zeesdr_module, tests)
engine/sdrpp/decoder_modules/pager_decoder/src/{main.cpp,decoder.h,pocsag/decoder.h,pocsag/dsp.h,pocsag/pocsag.cpp}  MODIFY (T2)
engine/sdrpp/decoder_modules/pager_decoder/src/pocsag/dedupe.h                              CREATE (T2)
engine/sdrpp/decoder_modules/meteor_demodulator/src/lrpt/{viterbi.h,viterbi.cpp,sync.h,sync.cpp,derandomise.h,
    reed_solomon.h,reed_solomon.cpp,vcdu.h,vcdu.cpp}                                        CREATE (T3)
engine/sdrpp/decoder_modules/meteor_demodulator/src/lrpt/{msumr.h,msumr.cpp,jpeg_mcu.h,jpeg_mcu.cpp,picture.h,picture.cpp}  CREATE (T4)
engine/sdrpp/decoder_modules/meteor_demodulator/{CMakeLists.txt,src/main.cpp}               MODIFY (T3: lrpt sources; T4: port)
engine/sdrpp/decoder_modules/vor_receiver/src/main.cpp                                      MODIFY (T5)
engine/tests/{test_decoder_output.cpp,test_decoders_bundled.cpp,test_pager.cpp,test_pocsag_logic.cpp,
    test_lrpt_link.cpp,test_lrpt_image.cpp,test_meteor.cpp,test_vor.cpp}                    CREATE (T1–T5)
engine/tests/support/{pocsag_encoder.h,lrpt_encoder.h}                                      CREATE (T2, T3)
engine/tests/test_engine_init.cpp                                                           MODIFY (T1)
test-data/decoders/pocsag-synthetic-48k.wav  test-data/decoders/README.md                   CREATE (T2)
scripts/package.ps1  docs/module-porting.md  docs/upstream-sync.md                          MODIFY (T1, T2, T4, T5; Lane N may touch package.ps1)

Lane S
app/src/ZeeSDR.Shell/
   Engine/IEngineClient.cs  Engine/ModuleInstanceInfo.cs (T6)
   Decoders/ DecoderProtocol.cs DecoderModels.cs DecoderOutputClient.cs DecoderCatalog.cs (T6)
   ViewModels/ DecoderTableViewModel.cs DecoderLogViewModel.cs DecoderImageViewModel.cs DecoderMeterViewModel.cs
               DecoderOutputPaneViewModel.cs (T7)  DecodersViewModel.cs DecoderCardViewModel.cs (T8)  MainViewModel.cs (T8)
   Decoders/ PictureNaming.cs (T7)  DecoderFollower.cs (T8)
   Settings/ AppDecodersSchema.cs SectionMapper.cs (T8)   Storage/AppSettings.cs (T8)
   Presets/  Preset.cs PresetCatalog.cs PresetApplier.cs (T8)   Palette/PaletteProvider.cs (T8)
   Help/help.en-US.json HelpKeys.cs (T7, T8)
app/src/ZeeSDR.Native/Engine/EngineHost.cs (T6)   app/src/ZeeSDR.Native/Render/RendererHost.cs (T8: chip label passthrough if missing)
app/src/ZeeSDR.App/
   Views/  DecodersSection.cs DecoderOutputPane.xaml(.cs) PagerNoticeDialog.cs (T9)  SidePanel.xaml(.cs) (T9)
   Controls/ DecoderTableView.cs DecoderLogView.cs DecoderImageView.xaml(.cs) CompassMeter.cs (T9; CompassMeter T10)
   Services/ PictureSaver.cs (T10)   MainWindow.xaml(.cs) AutomationIds.cs SelfTest/SelfTestRunner.cs (T9, T10)
presets/{weather-satellites.json,pagers.json} (T8)  presets/vor-beacons.json (T10, only with Task 5)
app/tests/ZeeSDR.Shell.Tests/ DecoderProtocolTests.cs DecoderOutputClientTests.cs (T6) DecoderViewModelTests.cs (T7)
   DecodersViewModelTests.cs PresetDecoderTests.cs AppDecodersSchemaTests.cs (T8) Fakes/FakeEngine.cs (T6)
   Fixtures/decoders/*.json (T6: copied from the Shared contracts)  Fixtures/schema-v3.json (regenerated after M1, M2)
app/tests/ZeeSDR.App.Tests/ UiDecodersTests.cs (T9, T10) PictureSaverTests.cs (T10) SelfTestTests.cs UiSession.cs (modify)
README.md docs/superpowers/phase4a-handoff.md docs/superpowers/plans/ROADMAP.md docs/INSTALL.md (T11)
```

---

## Run order and lanes

`[engine]` tasks are Lane N (worktree `phase4a-native`). `[shell]` (C#, no WinUI) and `[app]` (WinUI) tasks are Lane S (worktree `phase4a-shell`). Within a lane, run tasks in the order listed.

| # | Lane | Task | Depends on |
|---|---|---|---|
| 1 | N [engine] | Decoder output library, protocol 1 methods, decoders off by default | — |
| 2 | N [engine] | Pager decoder (POCSAG) on descriptors, synthetic POCSAG fixture | 1 |
| 3 | N [engine] | Meteor LRPT link layer (pure): Viterbi, sync, derandomiser, Reed–Solomon, packets | — (after 2 in the lane) |
| 4 | N [engine] | Meteor pictures: MSU-MR image decoding and the module port | 1, 3 |
| 5 | N [engine] | VOR receiver on descriptors (**stretch**) | 1 |
| 6 | S [shell] | Engine client additions, protocol parser, output client | — (contract) |
| 7 | S [shell] | Table, log, image and meter view-models; output pane view-model | 6 |
| 8 | S [shell] | Decoders section view-model, follow the radio, pager notice, `app.decoders`, decoder presets | 6, 7 |
| 9 | S [app] | Decoders UI: section, output pane, table/log/image controls, notice dialog (**pager complete**) | 8; M1 (1, 2) for its integration steps |
| 10 | S [app] | Pictures and meters: saving, compass, self-test steps, screenshots scene | 9; M2 (4, 5 if landed) |
| 11 | S [all] | Docs, handoff, roadmap, final verification | all; final merge |

Lane N runs 1 → 2 → 3 → 4 → 5 while Lane S runs 6 → 7 → 8 → 9 → 10 → 11.

**Priority if time runs short:**
- **Must:** 1, 2, 6, 7, 8, 9 (pager messages end to end, plus the table and log infrastructure).
- **Then:** 3, 4, 10 (Meteor pictures, plus the image infrastructure; P6's fallback applies).
- **Stretch:** 5 and the compass half of Task 10.

---

### Task 1: [engine] Decoder output library, protocol 1 methods, decoders off by default

**Files:**
- Create: `engine/zeesdr/decoders/{decoder_output.h,decoder_output.cpp,clean_text.cpp}`, `engine/tests/{test_decoder_output.cpp,test_decoders_bundled.cpp}`
- Modify: `engine/zeesdr/CMakeLists.txt`, `engine/zeesdr/engine.cpp` (`BundledModule.enabledByDefault`; `ensureBundledModules` and `defaultConfig` honour it; no decoder rows yet; Tasks 2/4/5 add theirs), `engine/zeesdr/view/vfo_registry.cpp` (selection fallback prefers radio instances), `engine/tests/{CMakeLists.txt,test_engine_init.cpp}`, `docs/module-porting.md` (new section "Decoders (Phase 4): protocol 1")

**Interfaces:**
- Produces: the engine C++ block and decoder protocol 1 of the Shared contracts; `BundledModule{module, instance, enabledByDefault}`. The fallback rule is: when the selected VFO is removed or disabled, select the first remaining VFO whose owner is a `radio` instance, else none. A decoder VFO is never selected except by an explicit `zse_select_vfo`.
- `docs/module-porting.md` gains "Decoders (Phase 4)": the four rules of the CPU constraint, the hard rule, sensitive views (P4), "never `flog` decoded content", the `_test` method, and the status/state vocabulary (P15).

- [ ] **Step 1: Write the failing tests.** Pure tests go in `zeesdr_tests`, engine tests in `zeesdr_module_tests`:
  - `DecoderOutput.SpecLimitsEnforced`: 17 views, a bad id, `width` 0 and 13 columns each throw `std::invalid_argument`.
  - `DecoderOutput.DescribeMatchesContract`: a spec with the four example views gives exactly the `describe` JSON of the Shared contracts (field names, order-insensitive).
  - `DecoderOutput.RowsSinceAndMax`: 10 rows; `rows {sinceSeq: 4, max: 3}` → seqs 5, 6, 7; `lastSeq` 10.
  - `DecoderOutput.RingBoundedAndGapReported`: `maxRows` 5, 12 rows → `firstSeq` 8; `sinceSeq` 2 → the gap rule holds.
  - `DecoderOutput.CellsValidatedPerKind`: a NaN number cell becomes `null` and a string in a number column becomes `null`. A 5 000-byte text cell is cut to ≤ 1 024 bytes at a UTF-8 boundary. A wrong cell count drops the row and counts it.
  - `DecoderOutput.ImageChunksAndCap`: a `gray8` 1568-wide view; append 300 rows; `image {fromRow: 0}` gives `rowCount` 250 (= floor(393216/1568)) and `data` decodes to 250 × 1568 bytes equal to what was appended. At `maxHeight`, `appendImageRows` returns false and appends nothing. `newPicture` gives generation + 1 and height 0.
  - `DecoderOutput.ClearBumpsGenerationAndDoorbell`.
  - `DecoderOutput.BadParamsErrors`: unknown view → `OUT_OF_RANGE`; `sinceSeq: "x"` → `TYPE_MISMATCH`; `fromRow: -1` → `OUT_OF_RANGE`.
  - `DecoderOutput.CleanTextRules`: each rule of the Shared contracts, with explicit byte strings: `"A\x1b[31mB"` → `"AB"`, `"HI\x03\x00"` → `"HI"`, `"a\tb\r\nc"` → `"a b c"`, `"\xff"` → U+FFFD, U+202E removed, 2 000 × "é" cut on a boundary.
  - `DecoderOutput.AddRowNeverTakesApiMutex`: a test thread holds `Engine::apiMutex()` while another calls `addRow` 1 000 times; the call completes within 1 s.
  - `Decoders.BundledDisabledByDefault`: a fresh config has every row with `enabledByDefault = false` disabled. An existing config missing the instance gets it added disabled. (The test registers a fake bundled row through a test seam, because no decoder module exists yet; Tasks 2/4/5 extend it with the real instances.)
  - `Decoders.DecoderVfoNeverSelected`: create a non-radio VFO (test seam), remove the selected radio's VFO → selection goes to another radio VFO, or none, never the decoder's.
  - `Decoders.ToggleWhileStreamingNoDeadlock`: added in Task 2 against the pager (named here so Task 2 can't skip it).
- [ ] **Step 2: Run** `ctest --test-dir build/all-x64-debug -j 2 -R "DecoderOutput|Decoders|EngineInit"` → FAIL.
- [ ] **Step 3: Implement.**
  - One mutex inside `DecoderOutput` guards rings and images. Methods copy what they need under it and build JSON outside it.
  - Base64 with the standard alphabet and padding.
  - The doorbell publishes via `zeesdr::publishIfStreaming` from data paths and directly from `clear`/`setState`.
- [ ] **Step 4: Run** the whole CTest suite (`-j 2`) → PASS (nothing else changed behaviour).
- [ ] **Step 5: Commit:** `feat(engine): decoder output library (protocol 1) and bundled decoders off by default`

### Task 2: [engine] Pager decoder (POCSAG) on descriptors, synthetic POCSAG fixture

**Files:**
- Create: `engine/sdrpp/decoder_modules/pager_decoder/src/pocsag/dedupe.h`, `engine/tests/support/pocsag_encoder.h`, `engine/tests/{test_pocsag_logic.cpp,test_pager.cpp}`, `test-data/decoders/{pocsag-synthetic-48k.wav,README.md}`
- Modify: `engine/sdrpp/decoder_modules/pager_decoder/src/{main.cpp,decoder.h,pocsag/decoder.h,pocsag/dsp.h,pocsag/pocsag.cpp}` (ImGui → descriptors and `DecoderOutput`; `flog` of messages removed; FLEX not built: drop it from the build and guard `flex/*` out without deleting the upstream files), `engine/CMakeLists.txt` (`OPT_BUILD_PAGER_DECODER` ON, `zeesdr_module(pager_decoder)`), `engine/zeesdr/engine.cpp` (`kDefaultModules` + `kBundledModules` row `Pager Decoder`, disabled), `engine/tests/{CMakeLists.txt,test_engine_init.cpp,test_decoders_bundled.cpp}`, `scripts/package.ps1` (required file), `docs/upstream-sync.md`

**Interfaces:**
- Consumes: Task 1.
- Produces: the `Pager Decoder` module contract.
  - `pocsag_encoder.h` (test support): `std::vector<uint32_t> pocsagCodewords(uint32_t address, int function, std::string_view text, bool numeric)` (preamble of 576 alternating bits, sync `0x7CD215D8`, idle `0x7A89C197`, BCH(31,21) + even parity) and `std::vector<dsp::complex_t> fskModulate(const std::vector<uint32_t>& cw, double baud, double sampleRate, double deviationHz, double clockPpm, double snrDb, uint32_t seed)`.
  - The committed fixture `test-data/decoders/pocsag-synthetic-48k.wav`: 16-bit IQ, 48 kHz, ≤ 4 s, centre recorded as `100000000Hz` in the file name convention. It carries the 1200-baud alphanumeric message "ZEESDR TEST 1" to address 1234567, function 3, placed +12.5 kHz from the centre. `README.md` states that it is synthetic, how it was generated (a test with `--write-fixture`) and that it contains no real traffic.
- The module (ZeeSDR port, the upstream DSP kept):
  - The constructor registers settings, methods and `DecoderOutput`, and loads config. It creates no VFO and starts nothing (`enabled = false`; upstream's `enabled = true` is changed and marked).
  - `enable()` creates the VFO at the saved offset (clamped into the band), builds one chain per active baud (`auto` → 512/1200/2400 through a splitter) and starts them. It then sets state `waiting`.
  - `disable()` stops and joins everything (hard rule), deletes the VFO, `clear()`s the output and sets state `off`.
  - A tick thread, running only while enabled, checks every 500 ms for `receiving` (a message in the last 10 s) and for `outOfBand` (the VFO's `signalDbfs` is null while the source runs). It reads VFO telemetry through `zeesdr::telemetry()`, not the API.
  - `baud`, `invert` and `showToneOnly` changes while enabled rebuild the chains inside a posted engine task.
  - The message handler runs `dedupe` (same address, function and text within 2 s across chains), then `addRow`, then `log("Message received (1200 baud)")` (no content), then `messages` + 1.

- [ ] **Step 1: Write the failing tests:**
  - `PocsagLogic.EncoderDecoderRoundTrip` (pure; codewords straight into `pocsag::Decoder`): alphanumeric "HELLO", numeric "0123456789", tone-only. Each gives the exact address, function, type and text.
  - `PocsagLogic.BchCorrectsTwoBitErrors` and `PocsagLogic.ThreeBitErrorsDropMessage` (no wrong text emitted).
  - `PocsagLogic.DedupeAcrossChains` (same message within 2 s → 1; after 2.1 s → 2).
  - `Pager.DecodesEachBaud`: an in-memory IQ stream (`fskModulate`, ±4.5 kHz, SNR 20 dB, ±200 ppm clock error) at 512, 1200 and 2400 baud with `baud` auto → each message exactly once, with the right Speed cell.
  - `Pager.InvertSetting`: an inverted signal decodes only with `invert` on.
  - `Pager.NoiseMakesNoMessages`: 60 s of noise → 0 rows and state `waiting`.
  - `Pager.BurstStaysBounded`: 1 000 messages → 500 rows kept, `firstSeq` 501.
  - `Pager.MessagesNeverLogged`: a `ZSE_EVT_LOG` capture during `DecodesEachBaud` contains neither "HELLO" nor the address digits.
  - `Pager.DisabledStartsNothing`: fresh config → instance listed disabled; no VFO named `Pager Decoder`; `_test` → `{runningBlocks: 0, threads: 0}`. Enable → VFO present with bandwidth 12 500 and locked; disable → gone, telemetry `state` `off`, `rows` empty with a new generation.
  - `Pager.OutOfBandState`: move the VFO outside the band (`zse_tune_vfo` beyond the span) while streaming → `outOfBand` with the exact status copy.
  - `Pager.FixtureDecodesThroughFileSource`: select File, open the committed fixture, start, enable the decoder, tune its VFO to +12.5 kHz → "ZEESDR TEST 1" within 10 s. (Task 10's self-test step relies on this.)
  - `Decoders.ToggleWhileStreamingNoDeadlock` (`--repeat until-fail:20`): enable/disable 20 times while the fixture plays.
  - `Pager.DeleteWhilePostingHardRule`: a `baud` change in flight while `zse_delete_instance` runs → no crash. The test re-creates the instance afterwards.
  - `Lint.PagerOwnerClean`; `EngineInit.ModuleListIncludesPager`.
- [ ] **Step 2: Run** `ctest -j 2 -R "PocsagLogic|Pager|Decoders|Lint|EngineInit"` → FAIL.
- [ ] **Step 3: Implement** the port and the encoder; generate the fixture once with the test's `--write-fixture` switch and commit it.
- [ ] **Step 4: Run** the filter, then the whole suite → PASS. Then `scripts/check-no-imgui.ps1` → 0.
- [ ] **Step 5: Commit:** `feat(pager): POCSAG pager decoder on descriptors — auto baud, messages table, never logged`
- [ ] **Step 6:** Lane N batch point. Tell Lane S that **M1** is ready.

### Task 3: [engine] Meteor LRPT link layer (pure)

**Files:**
- Create: `engine/sdrpp/decoder_modules/meteor_demodulator/src/lrpt/{viterbi.h,viterbi.cpp,sync.h,sync.cpp,derandomise.h,reed_solomon.h,reed_solomon.cpp,vcdu.h,vcdu.cpp}`, `engine/tests/support/lrpt_encoder.h`, `engine/tests/test_lrpt_link.cpp`
- Modify: `engine/sdrpp/decoder_modules/meteor_demodulator/CMakeLists.txt` (add `src/lrpt/*.cpp`; also compile them into `zeesdr_tests` through an object library), `engine/tests/CMakeLists.txt`, `docs/upstream-sync.md` (third-party row if logic was ported, P13)

**Interfaces** (namespace `lrpt`, no SDR++ or engine includes, so the code is pure and fast to test):
- `class Viterbi27 { public: explicit Viterbi27(); size_t decode(const int8_t* soft, size_t n, uint8_t* bitsOut); /* soft pairs → hard bits, traceback 35·k */ };`
- `class CaduSync { public: struct Out { std::array<uint8_t, 1020> vcdu; int rotation; bool swapped; }; void push(const int8_t* soft, size_t n, std::function<void(const Out&)> cb); bool locked() const; };` — tries the 8 ambiguities on the soft stream, Viterbi-decodes, finds `0x1ACFFC1D` (≤ 4 bit errors), derandomises, and emits 1 020-byte frames. It locks after 3 markers in a row at 1 024-byte spacing and unlocks after 8 misses.
- `void derandomise(uint8_t* data, size_t n);` (CCSDS PN, seed all ones).
- `struct RsResult { bool ok; int corrected; }; RsResult rsDecodeInterleaved(uint8_t* vcdu1020);` — depth 4, dual basis; ≤ 16 symbol errors per codeword are corrected.
- `struct Packet { uint16_t apid; uint16_t seq; std::vector<uint8_t> data; uint64_t timeMs; };` `class PacketAssembler { public: void push(const uint8_t* vcdu1020, std::function<void(const Packet&)> cb); int dropped() const; };` — the M_PDU first-header pointer, packets that span frames, the 11-bit APID and the 14-bit sequence. A declared length beyond 65 542 bytes or past what can be assembled is dropped and counted. Only VCID 5 (image data) is assembled; frame-count gaps reset the partial packet.
- `lrpt_encoder.h` (test support): `encodeCadus(const std::vector<Packet>&, uint32_t seed)` → soft symbols (packetise into M_PDUs, RS-encode, randomise, add the marker, convolutionally encode, map to QPSK soft ±127 with optional noise, rotation and swap).

- [ ] **Step 1: Write the failing tests** (`zeesdr_tests`):
  - `LrptLink.ViterbiRoundTrip`: 10 000 random bits → conv encode → decode = identical. With 3 % soft errors it is still identical. CPU: 1 s of 72k symbols decodes in < 250 ms in Release (the test asserts only in Release).
  - `LrptLink.SyncAllEightAmbiguities`: the same CADU stream under each of the 4 rotations × swap → frames identical, and `rotation`/`swapped` reported.
  - `LrptLink.SyncLocksAndUnlocks`: 3 good markers → locked; 8 frames of noise → unlocked; no frame is emitted from pure noise (10 s).
  - `LrptLink.DerandomiseKnownVector`: the first 8 PN bytes are `FF 48 0E C0 9A 0D 70 BC` (the CCSDS sequence); applying twice is the identity.
  - `LrptLink.ReedSolomonCorrectsSixteen`: 16 random symbol errors per interleaved codeword → `ok`, `corrected` 64; 17 in one codeword → that frame is not ok and not passed on.
  - `LrptLink.PacketsSpanFrames`: packets of 100, 900 and 2 500 bytes across frames, reassembled byte-exact with APID and seq.
  - `LrptLink.OversizedPacketLengthDropped`: a header claiming 70 000 bytes → dropped, counted, and the next packet is still assembled.
  - `LrptLink.FrameGapResetsPartialPacket`.
- [ ] **Step 2: Run** `ctest -j 2 -R LrptLink` → FAIL.
- [ ] **Step 3: Implement** (P13 for sources).
- [ ] **Step 4: Run** `-R LrptLink` in Debug and Release → PASS.
- [ ] **Step 5: Commit:** `feat(meteor): LRPT link layer — Viterbi, sync, derandomiser, Reed–Solomon, packet assembly`

### Task 4: [engine] Meteor pictures — MSU-MR image decoding and the module port

**Files:**
- Create: `engine/sdrpp/decoder_modules/meteor_demodulator/src/lrpt/{msumr.h,msumr.cpp,jpeg_mcu.h,jpeg_mcu.cpp,picture.h,picture.cpp}`, `engine/tests/{test_lrpt_image.cpp,test_meteor.cpp}`
- Modify: `engine/sdrpp/decoder_modules/meteor_demodulator/src/main.cpp` (ImGui, folder select and `.s` recording removed — recording is 4b, P16; descriptors; `DecoderOutput`; LRPT chain on the soft-symbol stream; `meteor_demodulator_interface` start/stop kept as no-ops logged once), `engine/CMakeLists.txt` (`zeesdr_module(meteor_demodulator)`), `engine/zeesdr/engine.cpp` (`Meteor Decoder` rows), `engine/tests/{CMakeLists.txt,test_engine_init.cpp,test_decoders_bundled.cpp}`, `scripts/package.ps1`, `docs/upstream-sync.md`

**Interfaces:**
- `jpeg_mcu.h`: `bool decodeMcus(const uint8_t* data, size_t n, int quality, int count, std::array<uint8_t, 64>* out);` — baseline DCT blocks with the ITU-T T.81 Annex K luminance DC/AC tables and the Meteor quantisation table scaled by `quality`. It returns false, with the output zero-filled, on a bad code.
- `msumr.h`: `struct Strip { uint8_t apid; int stripIndex; int firstMcu; std::array<uint8_t, 14 * 64> pixels; };` `bool parseImagePacket(const lrpt::Packet&, Strip&);` — reads MCU number, quality and header from the packet's secondary header. Lengths are checked first.
- `picture.h`: `class Picture { public: explicit Picture(int maxHeight = 8192); void add(const Strip&); /* places 8×112 pixels at row stripIndex·8 relative to the first strip seen; missing strips stay black */ int height() const; bool full() const; const std::vector<uint8_t>& channel(int apid) const; std::vector<uint8_t> colourRows(int from, int count) const; /* R=65, G=65, B=64; empty unless both are present */ std::string channelList() const; };`
- Module (ZeeSDR port):
  - The constructor registers settings, methods and output, and starts nothing.
  - `enable()` creates the VFO and starts demod → splitter → `CaduSync` worker thread → `PacketAssembler` → `Picture`.
  - Each completed strip appends to `ch<n>` and, when possible, to `colour`, through `appendImageRows`.
  - A false return (cap) calls `newPicture` on every image view and then appends.
  - `disable()` follows the hard rule. It does **not** clear image views (the shell saves them first, P9); `clear` happens on the next `enable()`.
  - Modulation `auto` alternates QPSK/OQPSK every 8 s until `CaduSync::locked()`.
  - Telemetry `locked`, `signalQuality`, `lines` and `channels` publish at most 2 per second. Activity lines and status copy are exactly as in the module contract.

- [ ] **Step 1: Write the failing tests:**
  - `LrptImage.FlatMcusDecodeToLevels`: hand-built DC-only blocks (DC diff codes + EOB) at quality 80 → 64 pixels each within ±1 of the expected level for 3 levels.
  - `LrptImage.BadHuffmanCodeZeroFills` (false, zeros, no read past `n`).
  - `LrptImage.PacketHeaderLengthsChecked`: truncated packets → false; no out-of-bounds (run under the Debug iterator checks).
  - `LrptImage.MissingStripsKeepAlignment`: strips 0, 1, 3 of APIDs 64 and 65 → height 32, rows 16–23 black in both channels, rows 24–31 present.
  - `LrptImage.ColourNeedsBothChannels`: only APID 64 → `colourRows` empty; 64 + 65 → pixel (R, G, B) = (ch65, ch65, ch64).
  - `Meteor.SyntheticPassMakesPicture`: `encodeCadus` of image packets (APIDs 64, 65, 66 with level patterns) → soft symbols fed into the module's link input through a `_test` method `feedSoft` (only under `ZEESDR_TESTING`) → `image` returns the expected rows in `ch1`, `ch2`, `ch3` and `colour`, with `lines` and `channels` "1, 2, 3".
  - `Meteor.DemodToPictureFromIq`: the same CADUs as a 72k QPSK IQ stream (RRC 0.6, 150 kS/s, a +2 kHz carrier offset, SNR 12 dB) through the real demodulator → at least 90 % of the strips arrive. This pins the upstream demod's parameters and the soft-symbol scaling.
  - `Meteor.AutoModulationFindsOqpsk`: an OQPSK synthetic stream with `modulation` auto → locked within 20 s, activity "Locked onto the signal (OQPSK, 72k)."
  - `Meteor.CapStartsNewPicture`: `maxHeight` lowered through `_test` to 64 → after 80 rows, generation + 1 on every image view.
  - `Meteor.DisableSavesNothingButKeepsRowsReadable`: after `disable()`, `image` still returns the rows; after `enable()`, generation + 1 and height 0.
  - `Meteor.NoiseMakesNoPicture`: 30 s of noise → height 0, state `waiting`.
  - `Meteor.DisabledStartsNothing` (as the pager's); `Lint.MeteorOwnerClean`; `EngineInit.ModuleListIncludesMeteor`.
- [ ] **Step 2: Run** `ctest -j 2 -R "LrptImage|Meteor|Lint|EngineInit"` → FAIL.
- [ ] **Step 3: Implement.** If `DemodToPictureFromIq` can't pass within the task, stop and apply P6's fallback: land the link layer and the activity log, and record it.
- [ ] **Step 4: Run** the filter, then the whole suite → PASS; `scripts/check-no-imgui.ps1` → 0.
- [ ] **Step 5: Commit:** `feat(meteor): Meteor-M LRPT pictures — channels and colour, line by line, protocol 1 views`
- [ ] **Step 6:** Lane N batch point. **M2** is ready, unless Task 5 follows at once.

### Task 5: [engine] VOR receiver on descriptors (stretch)

**Files:**
- Modify: `engine/sdrpp/decoder_modules/vor_receiver/src/main.cpp`, `engine/CMakeLists.txt` (`OPT_BUILD_VOR_RECEIVER` ON, `zeesdr_module(vor_receiver)`), `engine/zeesdr/engine.cpp` (`VOR Receiver` rows), `engine/tests/{CMakeLists.txt,test_engine_init.cpp,test_decoders_bundled.cpp}`, `scripts/package.ps1`, `docs/upstream-sync.md`
- Create: `engine/tests/test_vor.cpp`

**Interfaces:**
- Produces: the `VOR Receiver` contract.
  - `bearingDeg` = upstream's `onBearing` radians converted to degrees and normalised to [0, 360); `qualityPct` = quality × 100, clamped. Both are published at most 2 per second via `publishIfStreaming`.
  - State is `receiving` while quality ≥ 50 %.
  - Status copy:
    - receiving: "You are on the {deg}° radial: the beacon is to your {compass point}." The compass point is the opposite direction of the radial, as one of 8 words: north, north-east, east, south-east, south, south-west, west, north-west.
    - waiting: "Tune the decoder onto an airport beacon (108–117.95 MHz)."
  - The activity log gets "Beacon found." and "Beacon lost.", once per change.

- [ ] **Step 1: Write the failing tests:** `Vor.SyntheticBeaconBearing` (a synthetic VOR baseband — 30 Hz AM reference and 9 960 Hz subcarrier FM-modulated by 30 Hz, phase offset 135° — through upstream's receiver → `bearingDeg` 135 ± 3, status "…the beacon is to your north-west."), `Vor.CompassWordOpposite` (pure: 0 → south, 90 → west, 225 → north-east), `Vor.DisabledStartsNothing`, `Lint.VorOwnerClean`.
- [ ] **Step 2: Run** `ctest -j 2 -R "Vor|Lint"` → FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the whole suite → PASS.
- [ ] **Step 5: Commit:** `feat(vor): VOR receiver on descriptors — the direction to an airport beacon`

### Task 6: [shell] Engine client additions, protocol parser, output client

**Files:**
- Create: `app/src/ZeeSDR.Shell/Decoders/{DecoderModels.cs,DecoderProtocol.cs,DecoderOutputClient.cs,DecoderCatalog.cs}`, `app/src/ZeeSDR.Shell/Engine/ModuleInstanceInfo.cs`, `app/tests/ZeeSDR.Shell.Tests/{DecoderProtocolTests.cs,DecoderOutputClientTests.cs}`, `app/tests/ZeeSDR.Shell.Tests/Fixtures/decoders/{describe-pager.json,describe-all-kinds.json,rows-gap.json,image-gray.json,image-mismatch.json}`
- Modify: `app/src/ZeeSDR.Shell/Engine/IEngineClient.cs`, `app/src/ZeeSDR.Native/Engine/EngineHost.cs` (`zse_enable_instance` is already imported since 1a; check `ZseApi.cs` and add only the call), `app/tests/ZeeSDR.Shell.Tests/Fakes/FakeEngine.cs` (instances with enabled flags; scripted `describe`/`rows`/`image` replies; telemetry injection), `app/src/ZeeSDR.Shell/Settings/ShellJsonContext.cs`

**Interfaces:**
- Consumes: the Shared contracts (decoder protocol 1, shell block).
- Produces: the shell block, plus:
  - `DecoderProtocol` enforces every limit of protocol 1. A violation returns null and increments `DecoderProtocol.Dropped` (an `int` exposed for tests and the diagnostics line). Base64 is decoded with `Convert.TryFromBase64String` into a buffer sized from the declared counts, and a length mismatch is a violation.
  - `DecoderOutputClient`:
    - `StartAsync` calls `describe`; a `protocol` other than 1 → false, with one log line naming the owner.
    - Each doorbell (`outSeq` changed) starts one fetch round if none is running, else sets a "ring again" flag.
    - A round fetches each table/log view (`rows` from the last seq, up to 5 pages of 500) and each image view (`image` from the current height, up to 8 chunks). It then runs again if the flag is set.
    - Events are raised on the UI thread through `IUiDispatcher`.
    - A changed generation raises `ViewReset` before the new data.
    - `Dispose` cancels the round and returns at once.
  - **Logging rule:** the client logs owner, view id, counts and errors only, never cell text. That holds for sensitive and non-sensitive views alike, which makes the test simple.
  - `DecoderCatalog.Known` (exact):
    - `("pager_decoder", "Pager Decoder", "Pager", "pager", NeedsNotice: true, PresetId: "pagers")`;
    - `("meteor_demodulator", "Meteor Decoder", "Meteor", "meteor", false, "weather-satellites")`;
    - `("vor_receiver", "VOR Receiver", "VOR", "vor", false, "vor-beacons")`.

- [ ] **Step 1: Write the failing tests:**
  - `DecoderProtocol.ParsesContractExamples`: each fixture (copied verbatim from the Shared contracts) gives the exact records.
  - `DecoderProtocol.LimitsEnforced`: 17 views, a bad id, a 65-byte title, `width` 4097, 13 columns, an unknown `kind`/`format` → null and `Dropped` + 1 each. An unknown extra field is ignored, so protocol 1 stays additive.
  - `DecoderProtocol.RowCellsFollowColumnKinds`: a number in a text column → the row is dropped; text is cleaned with `NameSanitizer` and clipped at 1 024 bytes.
  - `DecoderProtocol.ImageChunkSizeMismatchDropped`: `image-mismatch.json` → null.
  - `DecoderOutputClient.FetchesOnDoorbellFromLastSeq` (FakeEngine records `rows` calls with `sinceSeq` 0, then 57).
  - `DecoderOutputClient.CoalescesDoorbells`: 50 doorbells while a fetch is blocked → at most 2 rounds after it unblocks.
  - `DecoderOutputClient.GapRaisesNotice` (`gap` true when `firstSeq > sinceSeq + 1`).
  - `DecoderOutputClient.GenerationResetsView` (`ViewReset` raised before the rows of the new generation).
  - `DecoderOutputClient.ImageChunksAppendInOrder`.
  - `DecoderOutputClient.ProtocolMismatchStartsFalse`.
  - `DecoderOutputClient.NeverLogsSensitiveRows`: a capturing log after rows with "SECRET 42" contains no "SECRET".
  - `DecoderOutputClient.DisposeDuringFetchReturnsFast` (≤ 1 s).
  - `EngineClient.ListInstancesParsesInstanceInfo` and `EngineClient.EnableInstanceRoundTrips` (FakeEngine).
- [ ] **Step 2: Run** `scripts/test-app.ps1 -Filter "FullyQualifiedName~Decoder|FullyQualifiedName~EngineClient"` → FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the filter → PASS; the Native filter `FullyQualifiedName~EngineHost` → PASS.
- [ ] **Step 5: Commit:** `feat(shell): decoder protocol 1 client — describe, rows and image fetches on the doorbell`

### Task 7: [shell] Table, log, image and meter view-models; output pane view-model

**Files:**
- Create: `app/src/ZeeSDR.Shell/ViewModels/{DecoderTableViewModel.cs,DecoderLogViewModel.cs,DecoderImageViewModel.cs,DecoderMeterViewModel.cs,DecoderOutputPaneViewModel.cs}`, `app/src/ZeeSDR.Shell/Decoders/PictureNaming.cs`, `app/tests/ZeeSDR.Shell.Tests/DecoderViewModelTests.cs`
- Modify: `app/src/ZeeSDR.Shell/Help/{help.en-US.json,HelpKeys.cs}` (`decoders.view.*`: "Some messages arrived too fast to show.", "Nothing yet.", "Save picture…", "Rotate", "Fit", "Picture saved in {folder}."), `app/tests/ZeeSDR.Shell.Tests/HelpPackTests.cs`

**Interfaces:**
- Consumes: Task 6.
- Produces:
  - `DecoderTableViewModel(DecoderView view)`:
    - `Columns`; `Rows` (`ObservableCollection<DecoderTableRow>`, newest first, at most `MaxRows`);
    - `ShowGapNotice` (true for 10 s after a gap); `IsEmpty`;
    - `CanCopy`/`CanSave` = `!view.Sensitive`; `Clear()`.
    - `DecoderTableRow` has `Cells` formatted for display: `time` is local `HH:mm:ss`, `frequency` uses `FrequencyText.Short`, and `number` is invariant with no grouping, because pager numbers aren't quantities.
  - `DecoderLogViewModel(DecoderView view)`: `Lines` (oldest first, at most `MaxRows`), `FollowTail` (true until the view reports the user scrolled up, true again at the bottom).
  - `DecoderImageViewModel(DecoderView view)`:
    - `Width`, `Height`, `Format`, `Generation`; `Bgra` (a `byte[]` of `Width × Height × 4` that grows in 512-row blocks, converted from gray8/rgb8 on the thread pool);
    - `RowsChanged(int from, int count)` event; `Rotated` (bool); `CanSave` (Height > 0); `IsEmpty`;
    - `PictureEnded` event (the P9 rules: 120 s idle after ≥ 64 rows — using an `ITimeSource` for tests —, a generation change, or `EndNow()` when the decoder turns off). Its payload is a `PictureSnapshot(byte[] Bgra, int Width, int Height, string ViewId, DateTimeOffset Started)`.
  - `DecoderMeterViewModel(DecoderView view)`: `Value` (double?), `Quality` (double?), `Style`; it reads the telemetry keys named in `MeterKeys` from `OnTelemetry`.
  - `DecoderOutputPaneViewModel`:
    - `Tabs` (one `DecoderTabViewModel` per enabled decoder: title, status, `Views` as the four view-models above, image views shown only once non-empty);
    - `IsVisible` (any tab); `SelectedTab`;
    - `Height` (P7 clamp, saved via `AppSettings.DecoderPaneHeight`).
  - `PictureNaming.FileName(string decoderPrefix, DateTimeOffset started, string viewId)` → `meteor_2026-11-20_14-03_colour.png`; `PictureNaming.Unique(string folder, string name, Func<string,bool> exists)` → ` (2)`, ` (3)`… The name is sanitised like 3a's recorder names.

- [ ] **Step 1: Write the failing tests:**
  - `DecoderTableViewModel.NewestFirstAndCapped`.
  - `…FormatsCellsByKind` (a time at 2026-11-20T01:02:03Z in Pacific/Auckland via an injected `TimeZoneInfo` → `14:02:03`; number 1234567 → `1234567`).
  - `…GapNoticeShowsThenHides`.
  - `…SensitiveCannotCopyOrSave`.
  - `…ResetClears`.
  - `DecoderLogViewModel.CappedAndFollowsTail`.
  - `DecoderImageViewModel.Gray8ToBgra` (pixel 0x80 → `80 80 80 FF`).
  - `…Rgb8ToBgra` (R, G, B → B, G, R, FF).
  - `…GrowsInBlocks`.
  - `DecoderImageViewModel.EmptyCannotSave`.
  - `DecoderImageViewModel.AutoSaveOnIdleAndOnGeneration`: `PictureEnded` after 120 s fake idle with 64 rows, not with 63; and at once on a generation change with rows.
  - `DecoderMeterViewModel.ReadsNamedKeys`.
  - `DecoderOutputPane.TabsFollowEnabledDecoders`.
  - `…HeightClamped`.
  - `PictureNaming.NamesAndUnique`.
  - `HelpPack.EveryKeyResolves`.
- [ ] **Step 2: Run** `-Filter "FullyQualifiedName~DecoderTable|FullyQualifiedName~DecoderLog|FullyQualifiedName~DecoderImage|FullyQualifiedName~DecoderMeter|FullyQualifiedName~DecoderOutputPane|FullyQualifiedName~PictureNaming|FullyQualifiedName~HelpPack"` → FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the filter → PASS.
- [ ] **Step 5: Commit:** `feat(shell): table, log, image and meter views for decoder output`

### Task 8: [shell] Decoders section view-model, follow the radio, pager notice, `app.decoders`, decoder presets

**Files:**
- Create: `app/src/ZeeSDR.Shell/ViewModels/{DecodersViewModel.cs,DecoderCardViewModel.cs}`, `app/src/ZeeSDR.Shell/Decoders/DecoderFollower.cs`, `app/src/ZeeSDR.Shell/Settings/AppDecodersSchema.cs`, `app/tests/ZeeSDR.Shell.Tests/{DecodersViewModelTests.cs,PresetDecoderTests.cs,AppDecodersSchemaTests.cs}`
- Modify:
  - `app/src/ZeeSDR.Shell/Settings/SectionMapper.cs`: `SectionIds.Decoders = "decoders"`, in `DefaultOrder` after Recorder, `AlwaysShown`. Decoder owners map to the Decoders section, rendered inside their card. `app.decoders` maps there too.
  - `app/src/ZeeSDR.Shell/Storage/AppSettings.cs`: `PagerNoticeAccepted`, `DecoderPaneHeight`, `Sanitize`.
  - `app/src/ZeeSDR.Shell/Presets/{Preset.cs,PresetCatalog.cs,PresetApplier.cs}`: `Decoder` (string?); `PresetResult` gains `OfferDecoder` (string?).
  - `app/src/ZeeSDR.Shell/Palette/PaletteProvider.cs`.
  - `app/src/ZeeSDR.Shell/ViewModels/MainViewModel.cs`: owns `DecodersViewModel` and `DecoderOutputPaneViewModel`; routes decoder telemetry; `VfoTracker` ignores decoder VFOs for the station label and the Radio section.
  - `app/src/ZeeSDR.Shell/Help/{help.en-US.json,HelpKeys.cs}`: `decoders.*`, `pager.*`, `meteor.*`, `vor.*`, `app.decoders.*`.
  - `presets/{weather-satellites.json,pagers.json}` (P10).
  - `app/tests/ZeeSDR.Shell.Tests/{PresetCatalogTests.cs,PresetApplierTests.cs,SectionMapperTests.cs,AppSettingsStoreTests.cs,HelpPackTests.cs,MainViewModelTests.cs}`.

**Interfaces:**
- Consumes: Tasks 6, 7.
- Produces:
  - `DecodersViewModel(IEngineClient, AppSettingsStore, DecoderOutputPaneViewModel, IUiDispatcher, IDialogs)`:
    - `Cards`: catalog entries whose module is loaded, from `ListInstancesAsync`, refreshed on `ZSE_EVT_MODULES_CHANGED`.
    - `TurnOnAsync(DecoderInfo)`:
      - For `NeedsNotice` and `!PagerNoticeAccepted`, it awaits `IDialogs.ShowPagerNoticeAsync()`. Cancel → returns, nothing sent.
      - Then `EnableInstanceAsync(instance, true)`.
      - When `followRadio` is on and the radio's frequency is inside the band, `TuneVfoAsync(instance, radioHz)`.
      - Then sets the chip label through `IWaterfall.SetVfoLabel(instance, VfoLabel)` and starts a `DecoderOutputClient`, which adds the pane tab.
      - A refusal shows its sentence on the card.
    - `TurnOffAsync(DecoderInfo)`: ends pictures first (`EndNow`, so they save), clears sensitive views, then `EnableInstanceAsync(instance, false)`, then disposes the client.
    - `MoveToRadioAsync(DecoderInfo)`.
  - `DecoderCardViewModel`: `Title`, `Summary` (help pack), `IsOn`, `Status` (from telemetry `status`), `State`, `Error`, the commands, `OfferedByPreset` (bool; shows "Turn on the {title}").
  - `DecoderFollower`:
    - While `followRadio` is on, a radio retune moves each enabled decoder's VFO to the radio frequency. Moves are throttled to 4 per second, the last one is always sent, and moves outside the band are skipped.
    - A `ZSE_EVT_VFO_CHANGED` for a decoder VFO that the follower didn't cause (an offset change not within 1 Hz of its last request) turns `followRadio` off. It posts the notice "Decoders stopped following the radio because you moved one. Turn it back on in the Decoders settings."
  - `AppDecodersSchema` (P12; owner `app.decoders`, with full help).
  - **Pager notice copy** (help pack `pager.notice.*`, exact):
    - Title: "Before you read pager messages"
    - Body: "Pager messages are private. In New Zealand, and in many other countries, it is against the law to use or pass on a message you weren't meant to receive. Messages can include people's health and personal details. ZeeSDR shows them only on this screen: it never saves, copies or shares them, and it forgets them when you turn the decoder off."
    - Buttons: "I understand" / "Cancel".
  - Presets: `PresetCatalog` reads `"decoder"` (string, must be a `DecoderCatalog` module, else ignored with a log line). `PresetApplier.Apply` returns `OfferDecoder` and **never** calls `EnableInstanceAsync`.

- [ ] **Step 1: Write the failing tests:**
  - `DecodersViewModel.CardsOnlyForLoadedModules` and `…LoadingSendsNothing` (FakeEngine records no calls).
  - `DecodersViewModel.TurnOnEnablesTunesAndLabels` (the call order: enable, tune, label).
  - `…TurnOnSkipsTuneWhenRadioOutOfBand`.
  - `DecodersViewModel.PagerNoticeDeclinedStaysOff` (no enable call; `PagerNoticeAccepted` false) and `…PagerNoticeAcceptedOnce` (the second turn-on shows no dialog).
  - `DecodersViewModel.TurnOffEndsPicturesThenDisables` (`PictureEnded` raised before the disable call) and `…TurnOffClearsSensitiveRows`.
  - `DecodersViewModel.FollowThrottledToFourPerSecond`: 40 radio retunes in 1 s (fake clock) → ≤ 5 tune calls, the last at the final frequency.
  - `DecodersViewModel.ManualDragStopsFollowing` (setting off and notice text exact).
  - `DecodersViewModel.OutOfBandStatus` (telemetry `state` outOfBand → the card shows the status sentence).
  - `MainViewModel.DecoderVfoIgnoredForStationLabel`.
  - `PresetDecoderTests.WeatherAndPagerPresetsOfferDecoders` (repo `presets/`).
  - `PresetApplier.DecoderPresetOnlyOffers` (no `EnableInstanceAsync`).
  - `PresetCatalog.UnknownDecoderIgnored`.
  - `AppDecodersSchema.FullHelpAndAdvanced`.
  - `SectionMapper.DecoderOwnersMapToDecoders`.
  - `AppSettingsStore.DecoderFieldsRoundTripAndClamp`.
  - `UiSettingsCount.SimpleStillTen` (the shell-side count over the merged catalog with decoder owners present in `FakeEngine`).
- [ ] **Step 2: Run** `-Filter "FullyQualifiedName~Decoders|FullyQualifiedName~Preset|FullyQualifiedName~AppDecodersSchema|FullyQualifiedName~SectionMapper|FullyQualifiedName~AppSettingsStore|FullyQualifiedName~MainViewModel|FullyQualifiedName~HelpPack"` → FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the filter → PASS.
- [ ] **Step 5: Commit:** `feat(shell): Decoders section — turn on and off, follow the radio, pager notice, decoder presets`

### Task 9: [app] Decoders UI — section, output pane, table/log/image controls, notice dialog

**Prerequisite for Steps 4–6:** M1 (merge `phase4a-native` after Task 2; regenerate `Fixtures/schema-v3.json` from the merged engine).

**Files:**
- Create: `app/src/ZeeSDR.App/Views/{DecodersSection.cs,DecoderOutputPane.xaml,DecoderOutputPane.xaml.cs,PagerNoticeDialog.cs}`, `app/src/ZeeSDR.App/Controls/{DecoderTableView.cs,DecoderLogView.cs,DecoderImageView.xaml,DecoderImageView.xaml.cs}`, `app/tests/ZeeSDR.App.Tests/UiDecodersTests.cs`
- Modify: `app/src/ZeeSDR.App/Views/SidePanel.xaml(.cs)` (the Decoders section with its cards; a decoder's settings rows inside its card through the existing `SettingRow`), `app/src/ZeeSDR.App/MainWindow.xaml(.cs)` (the pane row under the waterfall with a splitter), `app/src/ZeeSDR.App/AutomationIds.cs`, `app/src/ZeeSDR.App/Services/ShellServices.cs` (`IDialogs.ShowPagerNoticeAsync` through `DialogGate`), `app/src/ZeeSDR.App/SelfTest/SelfTestRunner.cs`, `app/tests/ZeeSDR.App.Tests/{SelfTestTests.cs,UiSettingsTests.cs}`

**Interfaces:**
- Consumes: Tasks 7–8; the pager module (M1).
- Produces:
  - AutomationIds: `DecodersSection`, `DecoderCard:<instance>`, `DecoderToggle:<instance>`, `DecoderMove:<instance>`, `DecoderStatus:<instance>`, `DecoderPane`, `DecoderTab:<instance>`, `DecoderTable:<instance>:<view>`, `DecoderLog:<instance>:<view>`, `DecoderImage:<instance>:<view>`, `DecoderSavePicture`, `DecoderRotate`, `PagerNoticeAccept`, `PagerNoticeCancel`.
  - The table control is a virtualised `ListView` with a header row from `Columns`. A sensitive table has no context menu, `SelectionMode.None`, and `IsTextSelectionEnabled` false on cells. Narrator reads each row as "Time 14:02:03, Pager number 1234567, …".
  - The image control is an `Image` with a `WriteableBitmap` whose rows are updated through `PixelBuffer` on `RowsChanged`, with Fit/100 %, Rotate and Save picture… (Save is wired in Task 10; until then it is hidden).
  - Self-test step `pager-decode` (late, restoring):
    1. select File with the committed fixture `test-data/decoders/pocsag-synthetic-48k.wav` (the app build copies it to `<exe>\selftest\`; App test only);
    2. pre-accept the notice through the view-model for the self-test only;
    3. turn the pager decoder on and move it to +12.5 kHz;
    4. wait ≤ 15 s for the table row "ZEESDR TEST 1";
    5. turn it off and check that the table is empty and the VFO gone;
    6. restore the source and file.
- `ZeeSDR.App.csproj` copies `test-data\decoders\pocsag-synthetic-48k.wav` to `selftest\` in Debug and Release. `package.ps1` does **not** ship it (Lane N owns `package.ps1`; this task only asserts it is absent from the package list).

- [ ] **Step 1: Write the failing tests:**
  - `UiDecoders.SectionShowsCardsCollapsedByDefault`.
  - `UiDecoders.PagerNoticeCancelLeavesOff` (no VFO chip "Pager"; the toggle reads "Turn on").
  - `UiDecoders.PagerDecodesFixture`: accept the notice → the row appears in `DecoderTable:Pager Decoder:messages`, and the status text is "Receiving pager messages."
  - `UiDecoders.SensitiveTableHasNoCopyOrSave` (no context menu, no Save button in the pager tab).
  - `UiDecoders.PaneHidesWhenAllOff`.
  - `UiDecoders.CloseWhileDecodingExitsCleanly` (exit code 0).
  - `UiSettings.SimpleShowsAboutTenControls` stays exactly 10 with the section expanded.
  - `SelfTest.PassesWithFileSource` includes `pager-decode` and `settings-untouched` still passes.
- [ ] **Step 2: Run** `-Filter "FullyQualifiedName~UiDecoders|FullyQualifiedName~SelfTest|FullyQualifiedName~UiSettings"` → FAIL.
- [ ] **Step 3: Implement** the section, pane and controls against `FakeEngine`-backed view-models first (Steps 1–3 of the UI can run before M1 with the decoder module absent: the section then shows no cards).
- [ ] **Step 4: After M1**, run the filter → PASS; run the full app suite (batch point) and record the self-test duration (raise the `--self-test` deadline if headroom drops below 50 %, 1d R14).
- [ ] **Step 5: Commit:** `feat(app): Decoders section and output pane — pager messages end to end`
- [ ] **Step 6:** Lane S batch point (**the pager deliverable is complete**).

### Task 10: [app] Pictures and meters — saving, compass, self-test steps, screenshots scene

**Prerequisite:** M2 (Task 4; Task 5 if it landed).

**Files:**
- Create: `app/src/ZeeSDR.App/Services/PictureSaver.cs`, `app/src/ZeeSDR.App/Controls/CompassMeter.cs` (only with Task 5), `app/tests/ZeeSDR.App.Tests/PictureSaverTests.cs`, `presets/vor-beacons.json` (only with Task 5)
- Modify: `app/src/ZeeSDR.App/Controls/DecoderImageView.xaml(.cs)` (Save picture…), `app/src/ZeeSDR.App/Views/DecoderOutputPane.xaml(.cs)` (image tabs per non-empty view; meter view), `app/src/ZeeSDR.App/SelfTest/SelfTestRunner.cs`, `app/src/ZeeSDR.App/CommandLine.cs` (`--screenshot-scene decoders`), `app/src/ZeeSDR.App/AutomationIds.cs`, `app/tests/ZeeSDR.App.Tests/{UiDecodersTests.cs,SelfTestTests.cs}`, `app/tests/ZeeSDR.Shell.Tests/PresetDecoderTests.cs` (VOR preset, only with Task 5)

**Interfaces:**
- Consumes: Tasks 7–9; the Meteor (and VOR) modules (M2).
- Produces:
  - `PictureSaver.SaveAsync(PictureSnapshot, string folder, string decoderPrefix, CancellationToken)` → `Task<(bool Ok, string? Path, string? Error)>`. It creates the folder (refusing reparse points and anything `FolderPath` refuses), picks a unique name (Task 7), encodes PNG with `BitmapEncoder` on the thread pool (rotated when `Rotated`), and writes create-new. It returns the P9 sentence on failure. `DecodersViewModel` wires `PictureEnded` → `PictureSaver` when `autoSavePictures` is on; Save picture… always goes through a `FileSavePicker` seeded with that folder and name.
  - `CompassMeter`: a rose with N/E/S/W, a needle at the beacon direction (radial + 180°), the radial in degrees, and the quality as a bar. Narrator name: the status sentence.
  - Self-test steps:
    - `decoders-off-cost`: early, after `settings-untouched`. Every catalog decoder is disabled and no VFO named after a decoder exists.
    - `decoders-close`: last before the close steps. The pager decoder runs on the fixture while the app closes; this is the existing close-with-exit-0 check extended.
  - Screenshot scene `decoders`: a `FakeEngine`-free scene that feeds the image view a generated gradient picture and the pager table two synthetic rows. Real Meteor data isn't available offline, and real pager data must never be used.

- [ ] **Step 1: Write the failing tests:**
  - `PictureSaver.SavesValidPng`: decode the written file with `BitmapDecoder` → same size and the pixel at (10, 10).
  - `PictureSaver.RotatesWhenAsked`.
  - `PictureSaver.UniqueNames`.
  - `PictureSaver.FolderProblemsGiveSentence` (a read-only folder, a path `FolderPath` refuses, a file where the folder should be → `Ok` false and the exact sentence).
  - `UiDecoders.MeteorSectionAndImageTabs` (turn on Meteor with the File source fixture of Task 9: status "Waiting for a Meteor-M satellite…", no image tab while empty).
  - `UiDecoders.ImageViewSaveDisabledWhenEmpty`.
  - With Task 5: `UiDecoders.VorCompassShowsStatus` (a FakeEngine-driven view-model test is enough when no VOR fixture exists) and `PresetDecoderTests.VorPresetOffersDecoder`.
  - `SelfTest.PassesWithFileSource` includes `decoders-off-cost` and `decoders-close`.
- [ ] **Step 2: Run** `-Filter "FullyQualifiedName~PictureSaver|FullyQualifiedName~UiDecoders|FullyQualifiedName~SelfTest|FullyQualifiedName~PresetDecoder"` → FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the filter → PASS; run the full app suite (batch point) and record the self-test duration.
- [ ] **Step 5: Commit:** `feat(app): weather-satellite pictures saved as PNG, the VOR compass, decoder self-test steps`

### Task 11: [all] Docs, handoff, roadmap, final verification

**Files:**
- Create: `docs/superpowers/phase4a-handoff.md`, `docs/superpowers/phase4a/*.png`
- Modify: `README.md` (status; "Decoders" paragraph: pager messages and the law, weather-satellite pictures and what you need, the VOR if landed), `docs/INSTALL.md` (the pictures folder), `docs/superpowers/plans/ROADMAP.md` (4a → Done with links; 4b next), `docs/module-porting.md` (the Task 1 section is present; add the pager and Meteor as examples)

- [ ] **Step 1: Final merge:** merge `phase4a-native` into `phase4a-shell`, then build both configurations.
- [ ] **Step 2: Full verification, Debug and Release:**
  - `cmake --build build/all-x64-<cfg> -j 6` and `ctest --test-dir build/all-x64-<cfg> -j 2 --output-on-failure`. Only the earlier phases' expected skips are allowed.
  - `scripts/build-app.ps1` and `scripts/test-app.ps1`.
  - `scripts/package.ps1 -Version 0.4.0 -NoInstaller`: its self-test passes from the packaged folder; `pager_decoder.dll` and `meteor_demodulator.dll` (and `vor_receiver.dll`) are in `modules\`; `selftest\pocsag-synthetic-48k.wav` is **not** in the package.
  - Record the totals.
- [ ] **Step 3: Screenshots** with `--screenshot --screenshot-scene decoders`, dark and light: `decoders.png` (section with cards), `pager.png` (synthetic rows only), `picture.png` (the generated scene picture). Inspect each with the Read tool: nothing clipped, brand colours, no real message content.
- [ ] **Step 4: Write the handoff** in the 3a handoff's structure:
  - what shipped and the decoder ranking (P1);
  - expected skips;
  - known limitations: POCSAG only; no pass prediction; P6's outcome; VOR if skipped;
  - deferred minors;
  - P1–P16 with changes;
  - the owner [HW] batch below;
  - 4b notes (Hooks for 4b).
- [ ] **Step 5: Commit:** `docs: Phase 4a handoff, README decoders section, roadmap`
- [ ] **Step 6:** Do not merge into `phase4`; the owner decides.

## Phase 4a exit criteria

- **Pager messages (first deliverable, after Task 9):**
  - Turning on the pager decoder shows the notice once.
  - POCSAG messages at 512, 1200 and 2400 baud appear in a live table with time, pager number, kind, speed and text.
  - Nothing is saved, copied or logged, and the table empties when the decoder is turned off.
  - The Pagers preset offers the decoder.
- **Weather-satellite pictures:** turning on Weather satellite pictures before a Meteor-M pass builds the picture line by line, in colour where the day channels arrive and per channel otherwise. It is saved as PNG when the pass ends, and the Weather satellites preset offers it. If P6's fallback applied instead, the activity log reports frames and the handoff records it.
- **Custom views:** table, log, image and meter views are driven only by `describe`; adding a decoder needs a catalog entry and help keys, not new view code.
- **CPU:** with every decoder off, no decoder VFO, block or thread exists (tests and the self-test). Decoders start only when the user turns one on.
- **Beginner rules:** every decoder setting has full help and is advanced; each decoder card explains in one sentence what it shows; the Simple view still has exactly 10 setting rows.
- **ABIs:** engine 3 and renderer 2, unchanged; decoder protocol 1 documented in `docs/module-porting.md`.
- **Build and tests:** all CTest and `dotnet test` suites pass locally in Debug and Release (local totals recorded).

## Risks

- **LRPT is the largest piece and can't be checked against a real pass offline.** Synthetic encoders test every stage; a real pass is [HW] item 4. P6's fallback keeps 4a shippable.
- **Meteor parameters change** (which satellite, frequency, 72k/80k, QPSK/OQPSK); covered by auto modulation, a rate setting and [HW].
- **Auto baud at 512** may decode worse than a dedicated chain; pinned by a synthetic test with clock error and [HW] item 1.
- **Pager legality and copy**: the plain rule is shown, nothing is kept; the owner confirms the wording ([HW] item 2).
- **UI throughput:** a busy pager channel or fast image rows could flood the UI thread; mitigated by coalesced fetches, capped rings and block-wise bitmap updates (Review Focus 1).
- **Memory:** a full 8 192-row picture is about 13 MB per gray channel plus 38 MB colour in the engine, and as much again as BGRA in the shell. Both grow lazily, and a new picture frees the old one after it is saved.
- **Two lanes on one machine:** the CPU-throttle notes above.

## Owner [HW] batch (needs you, the RTL-SDR, an antenna and an unlocked desktop)

From the `phase4a-shell` worktree after `. scripts/devshell.ps1`, `cmake --build build/all-x64-release -j 6` and `scripts/build-app.ps1 -Configuration Release`. Run `app\src\ZeeSDR.App\bin\x64\Release\net10.0-windows10.0.26100.0\win-x64\ZeeSDR.exe`.

1. **Find a pager channel:** choose the Pagers preset and look across 148–175 MHz for short bursts of chirping every few seconds. Tune to one and turn on the pager decoder from the preset card. Note the frequency, whether messages appear, the speed column (512, 1200 or 2400), and whether `invert` was needed. Don't write down or share any message.
2. **The notice:** read the pager notice. Does it say clearly, in words you'd use, what is allowed? Suggest changes. If you know the current NZ rule better than the plan's reading (P4), say so.
3. **Nothing kept:** after a few minutes of messages, turn the decoder off and on: the table is empty. Close ZeeSDR, then open `%LOCALAPPDATA%\ZeeSDR\logs` (or the log folder named in About). Search the newest log for a word you saw in a message: it isn't there.
4. **A Meteor pass:** build a V-dipole (two 53 cm rods at 120°, horizontal, the open side facing south or north along the pass), or use any 137 MHz antenna, outdoors. Look up the next Meteor-M pass for your town (any satellite-pass website or app). Ten minutes before, choose the Weather satellites preset and turn on Weather satellite pictures.
   - Note whether it says "Locked onto the signal", with which modulation and rate, and how many frames were good.
   - Note whether a picture builds up and the PNG lands in `ZeeSDR Recordings\Pictures`.
   - Repeat for a pass of the other satellite if you can.
5. **A night pass:** do the same on a night pass. The colour tab stays away and the infrared channel tabs fill.
6. **An airport beacon (only if VOR shipped):** near an airport, choose the Airport beacons (VOR) preset and turn on the VOR decoder. Does the compass point roughly at the airport? Note the radial.
7. **Follow the radio:** with a decoder on, tune with the frequency box: the decoder's chip follows. Drag the decoder's chip: following stops with the notice. Turn it back on in Decoders settings.
8. **Out of band:** with the Meteor decoder on, tune the radio 2 MHz away. The card says the decoder's frequency is outside what the radio receives.
9. **CPU:** in Task Manager, note ZeeSDR's CPU with all decoders off, with the pager decoder on, and with the Meteor decoder on during a pass.
10. **Close while busy:** close ZeeSDR while each decoder runs and while a picture is being saved. There is no "ZeeSDR stopped working" and no 0xc000027b in the Application log, and the picture saved.
11. **Narrator and keyboard:** Narrator reads the decoder cards, the pager notice, a table row and the compass. Turn a decoder on and off using only the keyboard.
12. **Still pending:** the 1d, 1e, 3a and 3b [HW] batches.
