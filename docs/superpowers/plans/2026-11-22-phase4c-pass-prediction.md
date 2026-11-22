<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# ZeeSDR Phase 4c: Satellite pass prediction Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Status:** DRAFT for a pre-flight review. Nothing here has been built or run. Satellite frequencies, NORAD numbers and CelesTrak rules are the planner's reading of public pages on 2026-11-22 and are marked **[verify]** where the implementer must re-check them before text ships.

**Goal:** Tell a beginner with an RTL-SDR in New Zealand *when* a satellite they can actually hear or decode is overhead, and make "listen to this pass" one click.
1. **Satellite list** with downlink frequencies, modes and an honest "can ZeeSDR decode this?" flag.
2. **Next passes** (AOS, LOS, maximum elevation, duration, countdown, low-pass flag) for the user's location.
3. **Sky track** (a polar plot of the pass) as an additive shell view.
4. **Tune and start** per pass, offering the right preset and decoder.
5. **Doppler correction** that makes the VFO follow the satellite.
6. **Data freshness:** a bundled orbit snapshot with its date, a staleness warning, and an opt-in, off-by-default "Update satellite data" button.

**Owner's decision (Option 2):** SGP4 is implemented in the engine (offline, tested against the published SGP4 verification vectors); a TLE snapshot is bundled with its date; one explicit button fetches fresh data over HTTPS and falls back to the snapshot on any failure; no automatic or background updates; no Windows location services.

## Architecture (summary of the rulings below)

- **Engine owns the maths only.** A pure library `zeesdr_orbit` (`engine/zeesdr/orbit/`): TLE parser, SGP4/SDP4, frame conversion, look angles, Doppler, pass finder. It has **no network code, no files, no threads and no clock** (time is always a parameter). A thin ZeeSDR-own module `Satellite Predictor` (`engine/zeesdr_modules/satellite_predictor/`) exposes it through `zse_call` methods.
- **Shell owns data, network and UI.** Catalog, bundled snapshot, city list, location, the optional fetch, staleness, the section, the sky view, "Tune and start" and Doppler following all live in `ZeeSDR.Shell` and `ZeeSDR.App`.
- **The fetch is done by the shell with `HttpClient`**, not the engine (decision D1).
- **No ABI change:** engine ABI stays **3**, renderer ABI **2**, decoder protocol **1**. Doppler uses the existing `zse_tune_vfo_exact` (through `EngineHost.TuneVfoExactAsync`).

**Lanes (parallel worktrees, created from this one when execution starts):**
- **Lane N (native, C++)** `G:\ZeeSDR-wt\phase4c-native`: Tasks 1 to 3.
- **Lane S (shell C# and app WinUI)** `G:\ZeeSDR-wt\phase4c-shell`: Tasks 4 to 10, coded against the Task 3 method contract with a `FakeEngine` satellite stub until the merge point.
- This planning worktree is `G:\ZeeSDR-wt\phase4c` (branch `phase4c`).
- Merge points: **M1** after Task 3 plus Tasks 4 to 6 (real engine under the shell's data layer), **M2** after Tasks 7 to 9.

**Spec / inputs:** `docs/superpowers/specs/2026-11-15-zeesdr-design.md` (§6 views and beginner UX, §1 product rules, §3 RTL-SDR only, §12 testing); [ROADMAP.md](ROADMAP.md) (owner rulings, beginner rules, "Pass prediction"); the 4a and 4b plans (decoder protocol 1, presets that only *offer* a decoder, Meteor 72 000/80 000 notes, ISS SSTV 145.800, APRS); the 3b plan's Security baseline (`zeesdr_net`, off by default, bounded reads, deadlines); the shell's section and card conventions (`DecoderCatalog`, `DecodersViewModel`, `StarterListCatalog`, `AppPaths`, `LanGuard`).

## Global Constraints (from 4a/4b/3b; they bind every task)

- SPDX line on every new source file. Package versions only in `app/Directory.Packages.props`. **No new NuGet package and no new vcpkg port.**
- **ABIs frozen** (`zse_abi_version() == 3`, `zsr_abi_version() == 2`). A task that needs more stops and reports.
- **Everything off by default.** No network until the user presses **Update satellite data**. No timer or thread runs while the Satellites section is not visible and no Doppler session is active. The `Satellite Predictor` module has no VFO, no DSP block and no thread, and is added to `kBundledModules` (`enabledByDefault = false`), `kDefaultModules`, `test_engine_init.cpp`'s list and `package.ps1`'s required files; a `_test` method (under `ZEESDR_TESTING`) returns `{"runningBlocks":0,"threads":0}`. If a disabled module refuses `zse_call`, the shell enables it the first time the section opens (Task 3 confirms which).
- **Every setting has help** (`help.short`, plus `detail`, `effect`, `whenToChange` unless read-only). **The Simple view stays at exactly 10 settings:** every new `app.satellites/*` row is advanced; the Satellites section follows the Decoders section's visibility rule and is section UI, not a setting row. Jargon is explained where it first appears ("AOS is when the satellite rises above your horizon, LOS when it sets", "TLE is a short text description of an orbit", "Doppler is the small shift in frequency caused by the satellite's speed").
- **Privacy first.** The location is stored only in `shell.json`, rounded to 2 decimals (about 1 km), never logged (`FileLog`, `ZSE_EVT_LOG`, telemetry, self-test output), never sent anywhere, and never put in a notification. The fetch request contains no location, no identifier, no cookies and no custom headers beyond a fixed generic `User-Agent`.
- **Untrusted input:** a downloaded or user-supplied TLE file is untrusted. Size, line count, line length, character set, checksum and numeric ranges are validated before use; a bad record is dropped and counted, never thrown.
- **Synthetic or published test data only.** SGP4 numbers come from the published verification vectors. Geometry tests use synthetic satellites on analytic orbits. No test touches the network, the real clock, Windows location services, or the user profile.
- **Tests are silent and light.** Nothing opens an audio device or a window beyond the UI suite; ctest `-j 2`; `MaxCpuCount` 2 for .NET; the UI suite only on release candidates; **every test has a timeout** (`TIMEOUT` in CMake, `[Timeout]` in MSTest), waits on real conditions, and has at least one assertion that fails if the behaviour is removed. **Never search the whole disk;** work only in your lane's worktree. Signed commits; no attribution lines of any kind.

## Planner's calls (decisions made without asking; cost if wrong in brackets)

- **D1. Where the fetch runs: the shell, with `System.Net.Http.HttpClient`.**
  - *Why not the engine:* `zeesdr_net` is plain TCP and UDP with no TLS. Adding TLS to the engine means either WinHTTP/SChannel code (a second, hand-written native HTTPS client to audit), or a new vcpkg port (OpenSSL/mbedTLS: a new dependency and certificate-store problem). That grows the engine's attack surface for one button.
  - *Why the shell:* .NET's `HttpClient` already ships with the app, uses Windows' own TLS (SChannel) and certificate store, TLS 1.2/1.3, and system proxy settings, with no new package. The engine stays free of any outbound-connection code, which is the strongest possible privacy statement ("the radio engine never connects to the internet").
  - *Hardening (Task 6):* one allow-listed host (`celestrak.org`), `https` only, `AllowAutoRedirect = false` (a redirect is a failure), no cookies, no credentials, 10 s overall timeout, response read as a stream with a hard **256 KiB** cap and abort, `Content-Type` must be text, HTTP 200 only, a certificate error is a failure (no override option), `User-Agent: ZeeSDR`.
  - [If wrong: a future need for engine-side fetch (a headless `zeesdr-server` refreshing data) would need a native client then. Not needed now.]
- **D2. Source: CelesTrak GP data, TLE format.** Facts read on 2026-11-22 from celestrak.org's public documentation **[verify the policy page at implementation]**:
  - URL pattern `https://celestrak.org/NORAD/elements/gp.php?GROUP=<group>&FORMAT=TLE` (or `CATNR=<n>`); use `celestrak.org`, not `.com` (which redirects).
  - Data refreshes **every 2 hours**; clients must download at most once per update and cache the file.
  - Since 2026-03-26 a repeat request before the next update returns **HTTP 403**; 403/404/301 responses count toward a 50-per-2-hours limit that firewalls the address; more than about 100 MB a day may be blocked. Check for HTTP 200 and stop on error.
  - No formal terms are on the data page; it points to a usage policy and privacy policy which the implementer reads and quotes.
  - **Etiquette built in:** the button asks at most **3 small group requests** (`STATIONS` for the ISS, `AMATEUR`, `WEATHER` for Meteor), once, in sequence, and only when the cached file is more than 2 hours old (otherwise "Your satellite data is already up to date"); the first non-200 stops the whole update (no retry, no second attempt, a plain sentence); a per-process guard allows one update per 2 hours; results are filtered to the catalog's NORAD numbers so only the ~20 wanted records are kept (a few KB).
  - **Alternative considered: SatNOGS DB** (`db.satnogs.org/api/tle/`), which also carries transmitter data and is community-run. Not chosen as the default because the planner could not verify its rate limits and the TLE API's authentication from public documentation; the catalog's frequencies are still **checked against SatNOGS by hand** when the catalog is written (Task 4). [Owner can ask for SatNOGS instead; only `TleUpdater`'s URL and parser change.]
  - Fewer requests are possible if the owner prefers "one file" strictly: `GROUP=AMATEUR` alone omits Meteor. Recommendation stays at three requests, because Meteor and the ISS are the two satellites this app can decode.
- **D3. Doppler runs in the shell, never in the DSP path.** A `DopplerFollower` service computes the target frequency from `Satellite Predictor.look` (a few microseconds, no DSP involvement) and moves the VFO with `EngineHost.TuneVfoExactAsync` (the same call as the waterfall's double-click). DSP threads never wait on it: `zse_tune_vfo_exact` takes the API mutex that DSP threads never take (4a hard rule). Update rate **4 Hz** while a Doppler session is on (VHF/UHF rate of change is at most about 40 to 100 Hz per second, so the staleness error is at most about 25 Hz, below an SSB or NFM channel's tolerance); the timer is a thread-pool timer, not the UI thread, and each tick is skipped if the previous call has not returned. [The rigctl route (Gpredict) stays available to users who prefer it; nothing here blocks it.]
- **D4. Doppler is a per-pass opt-in with sensible defaults.** On for FM voice satellites and the ISS voice and SSTV downlinks; **off for Meteor LRPT** (the decoder's Costas loop handles about plus or minus 3 kHz, and moving the decoder's locked VFO under it would only upset it) and offered as an advanced option for SSB and CW linear satellites. The help says what it does in one sentence.
- **D5. "Can ZeeSDR decode this?" flags are exactly one of four, with a plain reason:**
  - **Pictures** (Meteor-M LRPT at 72 000 symbols/s; marked Experimental, 80 000 not decoded, as in 4b);
  - **Decoder** (ISS SSTV, ISS APRS packets: the 4b decoders; SSTV only during announced events);
  - **Listen only** (FM voice or SSB/CW linear: you can hear it, no decoder needed, and an RTL-SDR cannot transmit so you cannot talk through it);
  - **Can't decode** (digital modes ZeeSDR has no decoder for, listed so the user is not left wondering).
  - **NOAA 15/18/19 APT is not offered:** it ended in 2025 (4a ranking). The catalog has a `retired` list so the help can say "NOAA's picture satellites have stopped" instead of silently omitting them.
- **D6. Passes are computed on demand and cached in memory only.** Window: now to +24 h (setting `passHours`, 12/24/48, default 24, advanced). Minimum useful height: default **10 degrees** (setting `minElevation`, advanced). Flags: below **15 degrees** "Low pass: may be weak", **30 degrees or more** "Good pass" (and Meteor needs about 30 degrees for a decent picture, from 4b's Q3).
- **D7. Accuracy statement (goes in help, in plain words):** with fresh data, pass times are accurate to a few seconds; the orbits drift, so data older than **7 days** gets a notice ("Pass times may be off by a minute or more") and older than **14 days** a stronger warning with the update button next to it. The ISS and Meteor satellites change orbit occasionally; no software can predict a manoeuvre.
- **D8. Location input:** latitude and longitude typed in decimal degrees (both `.` and `,` accepted, as 5a's culture rules; range checked), or a nearby city picked from a bundled list (NZ-first: about 40 towns and cities from Cape Reinga to Bluff plus Chatham Islands and Stewart Island, then Australian capitals and a few world cities, about 80 in all). City coordinates are public facts written by hand and listed in `data/cities.json` with a README. There is **no Windows location services** call, ever. Altitude is fixed at 0 m (the effect on passes is a fraction of a second; the help says so). Nothing about the location leaves the machine.
- **D9. The sky view is a shell view kind, additive.** `SkyTrackView` is a XAML control (no Win2D, no new package): azimuth around a circle with north up and an elevation scale in rings, the pass path as a polyline, AOS and LOS ticks, and a marker for the satellite's position now. It is a shell-only view; protocol 1 is unchanged. A **text alternative** (a small table of azimuth and elevation each minute, with compass words) is the accessible form and the UIA name carries AOS/LOS summary (5a rules).
- **D10. No automatic anything.** No background refresh, no startup fetch, no pass alarms by default. Stretch Task 10 adds an in-app "remind me 5 minutes before" notification, off by default, only while ZeeSDR is open.
- **D11. Time:** passes use the PC clock (UTC internally) and show local time with a UTC switch. The section warns if the clock looks wrong only in the one case it can know: the bundled snapshot is *newer* than the PC clock ("Your computer's date looks earlier than ZeeSDR's satellite data: check the clock").
- **D12. Left out of 4c:** satellite tracking of antenna rotators, a world map of footprints, radio schedules from other websites, transponder activity data, uplink control, SatNOGS observations, TLE sources beyond CelesTrak, decoding of any new mode, passes for the Moon or planets, and Doppler for two VFOs at once.

## Review Focus

1. **Numerical correctness of SGP4/SDP4** (the whole feature rests on it). Cases: near-earth and deep-space vectors, epoch edge cases (day 366 rollover, years 57 to 99 versus 00 to 56), decayed satellites (SGP4 error code 6), eccentricity at the limits, very high drag terms, negative epoch offsets. Expected: matches the published vectors within the stated tolerance; every error returns a status, never NaN, never an exception. Tests: Task 1 `Sgp4.PublishedVectors`, `Sgp4.DecayedSatelliteReportsError`.
2. **Self-consistent but wrong geometry.** The same author writing frame conversion and pass finder can share a misreading. Mitigation: analytic synthetic satellites (an equatorial circular orbit passing over an equatorial observer has a closed-form maximum elevation, duration and Doppler), published vector positions in TEME, and the [HW] check against a real pass of a bright satellite (the ISS) with the owner's eyes or an independent tracker. "Works" is never claimed from our own encoder alone.
3. **The network button.** Cases: no internet, DNS failure, a captive portal returning HTML, a certificate error, a redirect, HTTP 403 (rate limit), a server that streams forever, a 5 MB body, a slow drip of bytes, a body full of garbage or of TLE lines with bad checksums, pressing the button 20 times. Expected: the bundled data stays in use, one plain sentence names what happened ("Couldn't reach the satellite data site. ZeeSDR is using the data from <date>."), nothing is retried automatically, the cache file is never half-written, memory stays bounded. Tests: Task 6.
4. **Doppler and tuning.** Cases: the user retunes by hand mid-pass, the radio is stopped, the target leaves the tunable band, the source is a file, the VFO is deleted, ZeeSDR closes mid-pass, the receiver is switched, the pass ends. Expected: Doppler pauses with a plain note on a manual retune and offers **Resume**, stops at LOS, never fights the user, never throws, never blocks the UI or DSP. Tests: Task 9.
5. **Beginner honesty.** The list must not promise a picture or a voice that cannot arrive: low passes, night passes (visible channels), retired satellites, Experimental labels, "no uplink". Tests: `SatelliteCatalog.EveryEntryHasHonestFlag`, `HelpCoverage` rows.
6. **Toggling while things happen.** Open and close the section 20 times, delete the location mid-compute, change location mid-update, close the app while updating or following Doppler. Expected: exit code 0, no deadlock, no XAML work after `Window.Close`.

## Spec issues and owner decisions needed

1. **Approve the three-request update** (STATIONS, AMATEUR, WEATHER from `celestrak.org`, only on button press, only when the cache is over 2 hours old) or ask for SatNOGS or a single file (D2).
2. **Approve the shell as the place for HTTPS** (D1): the engine never connects to the internet.
3. **Approve the plain-language network note** (copy below) and the cities list (NZ-first).
4. **SGP4 source and licence.** The planner recommends porting the public reference implementation (Vallado, Crawford, Hujsak and Kelso, "Revisiting Spacetrack Report #3", AIAA 2006-6753; code is distributed free to use with attribution **[verify the current licence text at implementation]**). If the licence cannot be confirmed, the implementer writes SGP4 from the published equations of Spacetrack Report #3 and the 2006 revision instead, and the vectors still prove it. Either way a row goes in `licenses/third-party.json`.
5. **Frequencies and satellite list** are written from public listings and must be confirmed by the owner's [HW] listening ([verify], D5). Which satellites to include is the owner's call; the planner's candidates are in Task 4.
6. **Doppler defaults** (D4) and the opt-in pass reminder (Task 10).
7. Whether the bundled snapshot is **refreshed at every release** (planner recommends yes, by the maintainer running `scripts/make-tle-snapshot.ps1` by hand; it is never run in CI or by users).

**Network note (exact copy, owner to confirm the wording):** "Update satellite data connects to celestrak.org, a free public satellite-tracking website, over a secure (HTTPS) connection and downloads a small text file describing where the satellites are. Nothing about you or your location is sent. Like any website, celestrak.org can see your internet address when you connect. This only happens when you press the button. If it fails, ZeeSDR keeps using the data it already has."

---

## Owner decisions (2026-11-22, delegated to the maintainers' judgment)

1. **Three requests** (STATIONS, AMATEUR, WEATHER) approved, only on a button press, stopping on the first failure and never within 2 hours of the last fetch. One host: celestrak.org.
2. **Network note** approved as written above (it is plain, says what connects and that nothing about the user is sent).
3. **SGP4 is written from the published equations** (Spacetrack Report #3 and the public Vallado et al. paper) and checked against the published verification vectors; no third-party reference code is copied, so no licence question arises. Keep a note of the sources in the code header.
4. **Satellite list** ships only with frequencies and NORAD numbers re-checked against public listings (SatNOGS DB, AMSAT, WMO OSCAR) during Task 4, each with its source in the appendix; anything unverifiable is left out, not guessed. Decode flags stay honest: Meteor-M 80k modes say "not yet decodable".
5. The stretch pass reminder (Task 10) is in only if it can be done without a background process; otherwise drop it.
## Shared contracts

**Method contract (`Satellite Predictor`, `zse_call`, JSON; Lane N implements, Lane S's fake stub mirrors).** All inputs are validated; all arrays bounded; no method keeps the observer location beyond the call unless `setObserver` is used (kept in memory only, never logged).

| Method | Params | Result |
|---|---|---|
| `load` | `{"text": "<TLE lines>", "maxSats": 64}` (text ≤ 256 KiB) | `{"accepted": n, "rejected": m, "newest": "<epoch ISO>", "oldest": "<epoch ISO>", "ids": [norad,...]}`; replaces the in-memory set when at least one satellite was accepted (accepted 0 changes nothing and adds `"unchanged": true`); the text is not kept after parsing |
| `setObserver` | `{"lat": deg, "lon": deg, "altM": 0}` | `{}`; out of range is refused with a message |
| `passes` | `{"ids": [..≤32], "from": "<ISO UTC>", "hours": 1..72, "minElevation": 0..60}` | `{"passes": [{"id","aos","los","tca","maxEl","aosAz","losAz","tcaAz","durationS"}, ...]}` (≤ 200, sorted by AOS); a pass already in progress at `from` has `aos` = `from` and `inProgress: true`; a pass of a satellite that never sets ends at the scan end and carries `truncated: true`; `capped: true` and `note` may be added |
| `look` | `{"id", "time": "<ISO UTC>", "downlinkHz": f}` | `{"az","el","rangeKm","rangeRateKmS","dopplerHz","sunlit": bool}` (`dopplerHz` is the shift to add to `downlinkHz`, zero when `downlinkHz` is 0) |
| `track` | `{"id","from","to","stepS": 5..60}` | `{"points": [[tOffsetS, az, el], ...]}` (≤ 720 points) |
| `info` | `{}` | `{"count", "newest", "oldest", "algorithm": "SGP4"}` |

Errors are `{"error": "<plain sentence>"}` with the usual engine status. Time strings are strict `YYYY-MM-DDTHH:MM:SSZ`; anything else is refused.

**Data files (shell, shipped in `<exe>\satellites\`):**
- `satellites.json`: `[{"norad", "name", "aka", "downlinks": [{"label", "hz", "mode", "doppler": "default|off|optional", "note"}], "decode": "pictures|decoder|listen|none", "decoder": "meteor_demodulator|sstv_decoder|aprs_decoder|null", "preset": "<preset id or null>", "why": "<plain sentence>", "verifiedOn": "<date>", "retired": false}]`.
- `tle-snapshot.txt`: three-line TLEs for the catalog's NORAD numbers only, plus a first comment line `# snapshot <ISO date> source celestrak.org`.
- `cities.json`: `[{"name","region","lat","lon"}]`.
- The user's cache: `%APPDATA%\ZeeSDR\satellites\tle-cache.txt` (written atomically through `AtomicFile`).

---

## Tasks (ordered; lane in brackets)

### Task 1 [N]: TLE parser and SGP4/SDP4 core (`zeesdr_orbit`)

**Files:** new `engine/zeesdr/orbit/{tle,sgp4,time}.{h,cpp}`, `engine/zeesdr/orbit/CMakeLists.txt`; new `engine/tests/orbit_sgp4_test.cpp`; `test-data/orbit/{sgp4-ver.tle,sgp4-ver-expected.txt,README.md}` (the published verification vectors, with their source stated); `licenses/third-party.json` row.

- [ ] Strict TLE parser: 69-character lines, line numbers, matching catalogue numbers, modulo-10 checksums, digit and implied-decimal field parsing, two-digit year rule (57 to 99 is 19xx, else 20xx), optional name line (≤ 24 printable characters, control characters rejected). Errors are values (`TleError`), never exceptions.
- [ ] SGP4 near-earth and SDP4 deep-space propagation in WGS-72 constants as the published code does (improved mode), returning TEME position and velocity and an error code (decayed, eccentricity out of range, and so on). Pure functions on a plain `Satellite` struct, no globals, no dynamic allocation in the propagate path.
- [ ] Julian date and GMST helpers; UTC only (no leap-second table needed at this accuracy; the help states the few-second accuracy).
- [ ] Tests: `Tle.ParsesValidAndRejectsBadChecksum`, `Tle.YearRule`, `Tle.RejectsControlCharsAndLongLines`, `Tle.FuzzNeverCrashes` (seeded `mt19937(0x4C)`, 100 000 inputs from mutations and truncations), `Sgp4.PublishedVectors` (every record of the verification set compared to the published expected values, position tolerance **1e-5 km** and velocity **1e-8 km/s**, the tolerance stated as a literal), `Sgp4.DeepSpacePublishedVectors`, `Sgp4.DecayedSatelliteReportsError`, `Sgp4.NegativeAndHugeTsinceDoNotProduceNaN`.
- **Feasibility:** fully verifiable locally against published vectors. Deep-space (SDP4) is included only so the *full* published set passes; amateur and weather satellites are near-earth. If SDP4 cannot be made to match within the task's budget, ship near-earth only, say so in the handoff, and the catalog stays near-earth by construction (a `Satellite Predictor.load` refuses period ≥ 225 minutes with the plain sentence "This satellite's orbit type is not supported").

### Task 2 [N]: Frames, look angles, Doppler and pass finder

**Files:** `engine/zeesdr/orbit/{frames,passes}.{h,cpp}`; tests `orbit_passes_test.cpp`.

- [ ] TEME to ECEF through GMST (polar motion and nutation ignored: tens of metres, far below the accuracy that matters), WGS-84 observer geodetic to ECEF, topocentric south-east-zenith to azimuth, elevation and range; range rate from the relative velocity (including Earth's rotation), Doppler `f * (-rangeRate / c)`.
- [ ] Pass finder: coarse scan at 20 s steps over the window (never more than 72 h; a pass shorter than 20 s above `minElevation` can be missed, documented), bisection to 1 s on the horizon crossing at `minElevation`, golden-section for the time of closest approach; a pass in progress at the window start is clipped and flagged; cap 200 passes; a satellite that cannot be propagated yields no passes and a note.
- [ ] Sunlit flag from a low-precision Sun vector (the user wants to know "daylight pass" for Meteor visible channels); documented as approximate.
- [ ] Tests (synthetic analytic orbits built from a hand-made TLE): `Look.EquatorialOverheadIsNinetyDegrees`, `Passes.CircularEquatorialDurationMatchesClosedForm`, `Passes.MaxElevationMatchesGeometry`, `Passes.InProgressClippedAndFlagged`, `Passes.NoPassBelowMinElevation`, `Doppler.SignFlipsAtClosestApproach`, `Doppler.MatchesNumericalDerivativeOfRange`, `Doppler.ZeroDownlinkGivesZero`, `Passes.WindowCappedAt72Hours`, `Passes.CapAt200`, `Sun.DaylightFlagMatchesKnownNoonAndMidnight`. All run in milliseconds; the heaviest (a 72 h window) has a timeout and no timing assertion.
- **Feasibility:** analytic geometry is verifiable exactly; real-sky agreement is the [HW] check (Review Focus 2).

### Task 3 [N]: `Satellite Predictor` module (`zse_call` methods)

**Files:** new `engine/zeesdr_modules/satellite_predictor/{CMakeLists.txt,src/main.cpp}`; the bundled lists (`kBundledModules`, `kDefaultModules`, `test_engine_init.cpp`, `package.ps1`); `engine/tests/test_satellite_predictor.cpp`; `docs/module-porting.md` (a short note that this module is ZeeSDR-own).

- [ ] The methods in the shared contract, with every limit enforced before use (text size, array lengths, hour and step ranges, ISO strictness). No setting rows (nothing to configure engine-side; settings live in the shell). `info` and `look` are cheap; `passes` over 32 satellites and 72 h stays within a stated budget.
- [ ] Zero cost: no thread, no VFO, no block; `_test` reports zeros; the module never logs the observer location or any TLE content (`flog` and `ZSE_EVT_LOG` carry counts only).
- [ ] Decide and record whether a disabled module answers `zse_call`; if not, the shell enables it on first section open (a note for Task 7).
- [ ] Tests: `SatPredictor.LoadCountsAcceptedAndRejected`, `SatPredictor.OversizeTextRefused`, `SatPredictor.ObserverOutOfRangeRefused`, `SatPredictor.PassesWithoutObserverRefusedWithSentence`, `SatPredictor.TimeStringsStrict`, `SatPredictor.ResultSizesBounded`, `SatPredictor.NeverLogsLocationOrTle`, `SatPredictor.DisabledCostsNothing`, `SatPredictor.ToggleWhileCallingNoDeadlock` (`--repeat until-fail:20`), `EngineInit.ModuleListIncludesSatellitePredictor`, `Lint.SatellitePredictorOwnerClean`.
- **Feasibility:** fully testable. Gate: Task 1 to 3 suites once at `-j 2`, recorded in the handoff, then a review, bug-hunt and security pass over `engine/zeesdr/orbit/` (Review Focus 1 and 2).

### Task 4 [S]: Catalog, bundled snapshot, city list, staleness

**Files:** `app/src/ZeeSDR.Shell/Satellites/{SatelliteCatalog,SatelliteModels,TleSnapshot,Staleness,CityCatalog}.cs`; shipped `satellites/{satellites.json,tle-snapshot.txt,cities.json,README.md}`; `scripts/make-tle-snapshot.ps1` (maintainer-run, documented as the only script that touches the network, never run by tests or CI); help keys `satellites.*`; tests under `app/tests`.

- [ ] The catalog, one entry per row of D5, **candidates for the owner to confirm [verify against SatNOGS DB and AMSAT pages, with `verifiedOn`]**: ISS (25544: 145.800 MHz FM voice/SSTV, 145.825 MHz APRS packets), Meteor-M N2-3 (57166) and N2-4 (59051) LRPT at about 137.9 MHz, and amateur FM and linear satellites such as SO-50 (27607, 436.795 FM), AO-91 (43017), AO-95 (43770), RS-44 (44909, linear), FO-29 (24278, linear), AO-7 (7530, linear) and any the owner prefers. Satellites that are decommissioned at writing time are left out; the NOAA APT satellites are in `retired` with the "has ended" sentence.
- [ ] Snapshot loader (bundled, then the cache file when newer, by epoch not by file time), parsed through the engine's `load` (Task 3) so there is one parser. `Staleness` computes the age of the **newest epoch used** and returns `Fresh` (≤ 3 days), `Ageing` (≤ 7), `Old` (≤ 14, notice) or `VeryOld` (> 14, warning) with the plain sentences from D7, and the clock check of D11.
- [ ] City catalog: NZ first (about 40 towns, North Island to Bluff, Chatham Islands, Stewart Island), then Australia and a few world cities (about 80 in total), each with region and rounded coordinates; sorted so the nearest-first picker works from a typed latitude and longitude.
- [ ] Tests: `SatelliteCatalog.EveryEntryHasHonestFlag` (every entry has a `decode`, a `why` sentence, a `verifiedOn` date, downlink frequencies in a sane range 100 to 500 MHz, and a decoder or preset that exists), `SatelliteCatalog.RetiredNeverListed`, `SatelliteCatalog.DecoderFieldsMatchDecoderCatalog`, `TleSnapshot.BundledParsesAndCoversCatalog`, `TleSnapshot.NewerCacheWins`, `TleSnapshot.CorruptCacheFallsBackToBundled`, `Staleness.ThresholdsAndSentences`, `Staleness.ClockEarlierThanSnapshotWarns`, `CityCatalog.AllCoordinatesInRange`, `CityCatalog.NzFirstAndNoDuplicates`, `CityCatalog.NearestFirst`. Tests use temporary folders and a fake clock.
- **Feasibility:** all testable. Keeping the catalog true is a maintenance item, recorded in the handoff.

### Task 5 [S]: Location (typed or city), privacy

**Files:** `Satellites/ObserverLocation.cs`, `AppDecodersSchema`-style `AppSatellitesSchema` rows (`app.satellites/location*`, `minElevation`, `passHours`, advanced, full help), tests.

- [ ] Typed latitude and longitude with both separators, ranges −90..90 and −180..180, rejection of NaN and infinities, stored rounded to 2 decimals in `shell.json`; or "Pick a city". Empty means "not set" and the section shows one friendly prompt instead of an empty list.
- [ ] The location is never logged, never in notifications, never passed to `FileLog`, telemetry or the self-test output; **Clear location** removes it. A self-test's setting is never persisted (4a I5).
- [ ] Tests: `ObserverLocation.ParsesBothSeparatorsAndRejectsRanges`, `ObserverLocation.RoundsToTwoDecimals`, `ObserverLocation.NeverLogged` (a capturing `FileLog` sees no digits of the location), `ObserverLocation.ClearRemoves`, `HelpCoverage.EverySatelliteSettingHasFullHelp`, `UiSettings.SimpleShowsAboutTenControls` (still 10).
- **Feasibility:** all testable.

### Task 6 [S]: `TleUpdater` (the opt-in fetch)

**Files:** `Satellites/{TleUpdater,UpdatePolicy}.cs` (takes an injected `HttpMessageHandler`), `LanGuard`-style note dialog `SatelliteUpdateNoteDialog` (App, Task 7), tests.

- [ ] Hardening exactly as D1: allow-listed `celestrak.org` HTTPS URLs built from fixed group names only (never from user text), no redirects, no cookies or credentials, `User-Agent: ZeeSDR`, 10 s timeout, 256 KiB streamed cap, `200` and text only, sequential requests, **stop on the first failure**, one update per 2 hours per process and "already up to date" when the cache is under 2 hours old (the shell, not the server, enforces CelesTrak's rule).
- [ ] After a successful download the text is passed to `Satellite Predictor.load` as a trial; **only if at least one catalog satellite was accepted** is the filtered text (catalog NORAD numbers only) written atomically to the cache file; otherwise nothing changes. Any failure keeps the bundled or previous data and gives one plain sentence (no network, certificate problem, server refused ("The satellite data site asked ZeeSDR to wait; try again in a couple of hours"), unexpected reply, too large).
- [ ] The button shows the exact network note (above) in a confirmation dialog on every press ("Update" or "Cancel"); Cancel makes no request. Nothing sends on startup, on opening the section, or on a timer.
- [ ] Tests (no network; fake handlers): `TleUpdater.OnlyAllowListedUrlsAndFixedGroups`, `TleUpdater.RedirectIsFailure`, `TleUpdater.NonTextOrNon200IsFailure`, `TleUpdater.Http403StopsAllRequests`, `TleUpdater.OversizeBodyAbortsAtCap`, `TleUpdater.SlowDripHitsTimeout` (virtual time), `TleUpdater.GarbageBodyChangesNothing`, `TleUpdater.SuccessFiltersToCatalogAndWritesAtomically`, `TleUpdater.PartialWriteNeverVisible` (crash-injected `AtomicFile`), `TleUpdater.AlreadyFreshMakesNoRequest`, `TleUpdater.TwentyPressesMakeAtMostOneUpdate`, `TleUpdater.CancelMakesNoRequest`, `TleUpdater.RequestCarriesNoLocationOrIdentifiers` (inspects every header and query string on the fake handler), `TleUpdater.NothingRunsAtStartup` (no handler call from composition), `UiSatellites.UpdateConfirmShowsNoteAndCancelSendsNothing`.
- **Feasibility:** fully testable without the network. [HW]: one real press, confirming it works through the owner's network and that a second press within 2 hours does not call out.

### Task 7 [S]: Satellites section: list, next passes, countdown, flags

**Files:** `ViewModels/SatellitesViewModel.cs`, `Satellites/PassModels.cs`, `App/Views/SatellitesSection.cs`, `MainWindow.Satellites.cs`, help pack `satellites.*`, `AutomationIds`, tests.

- [ ] A collapsed card section like Decoders: a sentence at the top ("Shows when satellites you can listen to pass over you. You need to set your location once."), the **location** control (Task 5), the **data banner** ("Satellite data from 20 Nov 2026 (2 days old)" with the staleness notice and **Update satellite data** from Task 6), the **satellite list** (name, downlink, mode, the honest decode flag and its `why` on hover and in help), and the **Next passes** list (satellite, AOS and LOS in local time or UTC, maximum elevation, duration, a countdown, a "Low pass" or "Good pass" chip, and a "Daylight" chip for Meteor).
- [ ] Passes come from `Satellite Predictor.passes` on a background task; the list refreshes when the location, data or window changes and then once a minute **only while the section is visible** (a 1 s `DispatcherQueue` timer for the countdown that stops when hidden or the window closes). A pass in progress shows "Overhead now: ends in 6 min".
- [ ] Empty states are friendly sentences: no location, no passes in the window ("No passes in the next 24 hours above 10 degrees. Try a lower minimum height in Settings"), data too old.
- [ ] Tests: `SatellitesViewModel.NoLocationShowsPrompt`, `SatellitesViewModel.PassesSortedAndFlagged`, `SatellitesViewModel.LowAndGoodChipsAtThresholds`, `SatellitesViewModel.CountdownTextAndInProgress`, `SatellitesViewModel.TimerStopsWhenHidden`, `SatellitesViewModel.RefreshOnLocationChange`, `SatellitesViewModel.StaleBannerFollowsStaleness`, `SatellitesViewModel.DecodeFlagTextForEachKind`, `UiSatellites.SectionOpensAndClosesTwentyTimes`, `UiSatellites.ListIsKeyboardReachable` (F6, Tab order), `UiSatellites.HasNarratorNames`, `A11y.SatellitesContrastAndTextScale`, and the `settings-untouched` self-test with the section expanded. Time is injected (fake clock) everywhere.
- **Feasibility:** `FakeEngine` satellite stub; real engine at M1.

### Task 8 [S]: Sky track view

**Files:** `App/Controls/SkyTrackView.cs`, `Satellites/SkyTrackModel.cs` (pure: maps azimuth and elevation to plot points), tests.

- [ ] Selecting a pass shows its polar plot (zenith at the centre, horizon at the rim, north at the top, rings at 30 and 60 degrees, a polyline from `Satellite Predictor.track` at 10 s steps, AOS and LOS labels, a moving "now" marker while the pass is in progress). Draws with XAML shapes only; theme and high-contrast resources; reduced motion honoured (no animation of the marker).
- [ ] **Text alternative:** a table of time, azimuth (with compass words) and elevation each minute is available beside the plot and is what UI Automation exposes; the summary reads "Rises in the south-west at 14:03, peaks at 62 degrees in the north-west at 14:08, sets in the north-east at 14:13".
- [ ] Tests: `SkyTrackModel.NorthIsUpAndZenithIsCentre`, `SkyTrackModel.AzElToPointsRoundTrip`, `SkyTrackModel.CompassWordsAtBoundaries`, `SkyTrackModel.SummarySentence`, `UiSatellites.SkyViewHasNameAndTextAlternative`. A pixel-for-pixel screenshot test is **not** used (fragile); the model carries the logic.
- **Feasibility:** all testable; the look is the owner's [HW] eye.

### Task 9 [S]: Tune and start, and the Doppler follower

**Files:** `Satellites/{PassActions,DopplerFollower}.cs`, `SatellitesViewModel` actions, `App/Views/SatellitePassActions.cs`, tests.

- [ ] **Tune and start** on a pass row: sets the radio to the downlink frequency (mode from the catalog: narrow FM or the SSB mode) through the existing tune and mode paths, offers the entry's **preset** and **decoder** the same way 4a presets do (Apply preset only *offers* the decoder; the user presses **Turn on** in the card, and a decoder with a notice shows its notice first), and starts Doppler when D4's default says so. It never changes anything the user did not press. Before AOS it says "Ready: the satellite rises in 4 min" instead of tuning to silence. If the radio is a file source or not running, one plain sentence says why and does nothing.
- [ ] **`DopplerFollower`:** a thread-pool timer at 4 Hz; each tick calls `Satellite Predictor.look` for the corrected frequency and `EngineHost.TuneVfoExactAsync` for the VFO (the call is skipped if the previous one is pending, so ticks never queue up); the correction is applied around the **nominal downlink**, not accumulated. It stops at LOS, on **Stop Doppler**, when the section's session ends, and when the satellite is below the horizon. A manual retune (the VFO moves from anywhere but this service, noticed through `VfoTracker`) **pauses** it with "You changed the tuning, so Doppler following is paused. Resume?"; **Resume** continues. If the target is outside the tunable band it stops with "The satellite's frequency is outside what your radio can receive right now". A status chip shows the current shift ("Doppler −2.3 kHz") and nothing is logged beyond "Doppler started/stopped".
- [ ] Never on the UI thread, never blocks DSP, never throws; failures become one status sentence.
- [ ] Tests: `DopplerFollower.TargetIsNominalPlusShiftNotAccumulated`, `DopplerFollower.TicksNeverQueueWhenCallPending`, `DopplerFollower.ManualRetunePausesAndResumeContinues`, `DopplerFollower.StopsAtLos`, `DopplerFollower.OutOfBandStopsWithSentence`, `DopplerFollower.StoppedRadioOrFileSourceDoesNothing`, `DopplerFollower.CloseMidPassExitsClean`, `DopplerFollower.RuntimeIsLightOnCpu` (a fake-clock soak of a 10-minute pass in one second of test time asserts bounded calls, about 2 400), `PassActions.TuneAndStartOffersPresetAndDecoderOnly`, `PassActions.NothingTunedBeforeAosWithoutConfirm`, `PassActions.MeteorDefaultsDopplerOff`, `PassActions.NoticeShownBeforeDecoderWithNotice`, `UiSatellites.TuneAndStartThenCloseExitsCleanly`.
- **Feasibility:** all testable with `FakeEngine` (records every `TuneVfoExact`); the real Doppler tracking against a live satellite is [HW].

### Task 10 [S, stretch]: In-app pass reminder

- [ ] Off by default, advanced setting `app.satellites/reminderMinutes` (0 = off; 2, 5, 10), with full help. While ZeeSDR is open, a notification through `NotificationCenter` shows "ISS rises in 5 minutes (good pass)". No background service, no toast when the app is closed, never says the location.
- [ ] Tests: `PassReminder.OffByDefaultNeverNotifies`, `PassReminder.FiresOnceAtLeadTime`, `PassReminder.NoLocationNoReminder`, `PassReminder.StopsWhenSectionDataChanges` (fake clock).

### Task 11 [both]: Merge, review, docs, handoff

- [ ] **M1** after Tasks 1 to 6 (and the Task 3 gate); **M2** after Tasks 7 to 9 (Task 10 after M2 if time). Full local suites once per merge point (Native `ctest -j 2`, Shell, App; the UI suite only on a release candidate). A subagent review, bug-hunt and security pass after each merge point (Review Focus 3 and 4 get the network and the Doppler code).
- [ ] Third-party notices row for the SGP4 reference implementation (and its coverage check), the help pack (`satellites.*`), README feature list with the plain statement "The only internet use is the optional Update satellite data button", `docs/INSTALL.md` privacy line, and the shipped files in `package.ps1`'s required list.
- [ ] `docs/superpowers/phase4c-handoff.md`: what shipped, the evidence for each result (published vectors for SGP4; analytic geometry for passes; the [HW] sky check for the combination), the satellites list with `verifiedOn`, deviations, deferred.
- [ ] Mark ROADMAP row 4c Done only after the handoff.

## Owner [HW] batch (none blocks the build)

1. **A real pass, by eye or by a second tracker:** compare the ISS AOS, LOS and maximum elevation shown by ZeeSDR with an independent tracker for your town; expect agreement to within a few seconds on fresh data. Gates the claim "accurate".
2. **Doppler on a real FM satellite or the ISS voice downlink:** the signal stays centred through the pass without retuning; try a manual retune and Resume.
3. **Update satellite data, once:** works through your network; a second press within 2 hours says "already up to date" and makes no request.
4. **Frequencies in the catalog:** each downlink you try matches what you hear; report any that moved ([verify], D5).
5. **Meteor pass with Tune and start** (a daylight and a night pass, a high and a low one): the flags tell the truth.
6. **Wording:** the network note, the staleness sentences, the decode-flag reasons and the cities list.

## Risks

- **Orbital accuracy.** TLEs degrade with age and satellites manoeuvre; staleness warnings and the help text are the mitigation. Pass times are guidance, not a guarantee.
- **SGP4 transcription errors** are the classic failure. The published vectors and a tolerance of 1e-5 km are the guard; if the full set (SDP4) cannot match, the near-earth-only fallback in Task 1 applies.
- **Satellite facts drift:** frequencies, modes and which satellites are alive change (and some amateur satellites are shut down without notice). The catalog carries `verifiedOn`, the help says "check a current listing", and the owner's [HW] batch confirms.
- **CelesTrak policy changes** (it changed in March 2026): the shell enforces the 2-hour rule and stops on the first error, so a policy change costs a failed update, never a block. The bundled snapshot keeps the feature working offline. The implementer re-reads the usage policy before writing the note.
- **Network surprise.** Any code path that could call out at startup or in the background is a privacy bug; `TleUpdater.NothingRunsAtStartup`, the allow-list test and the headers test pin it.
- **RTL-SDR reality:** receive only, no uplink, and overload at 137 and 145 MHz without a filter (4b Q3). The flags and help say so.
- **Doppler fights the user.** Mitigated by pause on manual retune, nominal-plus-shift targets (no accumulation), and no Doppler for Meteor by default.
- **Test CPU load:** all engine tests are millisecond pure functions; the only long-running test is the fake-clock Doppler soak, bounded and fast; ctest `-j 2` throughout.
- **Scope creep:** maps, rotators, SatNOGS, other decoders and a multi-VFO Doppler are listed out (D12). If Lane S runs long, drop Task 10 first, then Task 8's moving marker.

---

## Appendix: Lane N notes (Tasks 1 to 3, 2026-11-22)

**Result.** SGP4 and SDP4 both match the published verification set (33 records, about 680 rows): worst difference 4e-6 km
and 1.8e-9 km/s (record 23333, mean motion 0.073 rev/day), most rows at the 5e-9 rounding of the printed vectors; the tests
use the plan's literals 1e-5 km and 1e-8 km/s. The full set passes, so no near-earth-only fallback and no period limit in
`load`. Written from the published equations (source note in `sgp4.h`); no third-party code copied, so no
`licenses/third-party.json` row is needed (the test vectors are test data and are not shipped; `test-data/orbit/README.md`).

**Method contract: deviations and additions for Lane S.**
- Errors: the engine's method registry nulls the result on an error, so the plain sentence travels in `zse_last_error()`
  with status `ZSE_ERR_REJECTED`, not as `{"error": ...}` in the result body. Out-of-range, wrong-type, missing, oversize,
  unknown-id and bad-time inputs are all refused this way and change nothing.
- Additive result fields (Lane S may ignore them): each pass has `inProgress` (always present, a bool) and `daylight`
  (the Sun is above the observer's horizon at the highest point); `look` has `sunElDeg`; `passes` may carry a `note`.
- `sunlit` in `look` means "the Sun is above the observer's horizon" (daylight where the user is, the thing a Meteor
  visible-channel pass needs), not "the satellite is outside Earth's shadow". Low-precision Sun, good to about 0.01 degree.
- `passes`: `aos`/`los`/`tca` are rounded to the nearest second; a pass in progress has `aos` exactly `from`. A pass that
  begins inside the window is reported whole (followed up to 45 minutes past the window end). Passes of several satellites
  are merged, sorted by AOS and capped at 200 in total. `durationS` is `los - aos` in seconds. `hours` 1..72 (a number),
  `minElevation` 0..60 (default 10), `ids` at most 32 whole numbers, all of which must be loaded; a repeated id is computed
  once. A pass whose satellite had not set when the scan ended (a geostationary one, followed 45 minutes past the window)
  has `"truncated": true` (present only then) and its `los`/`durationS` are the scan end, not a real set. The 20 s coarse
  scan can miss a pass that stays above `minElevation` for under 20 s in all (only near `minElevation` 0, at the very edge
  of visibility). When the 200-pass cap cuts the list the result carries `"capped": true` and a `note`. Orbit data older than the model
  allows (resonant orbits such as geostationary ones: more than 60 days from the epoch; all others: about 19 years) gives
  no passes for that satellite and a `note` sentence "Satellite N: orbit data too old for this satellite." One call stops
  after 5 seconds and returns what it has with a note ("Stopped early: ...").
- `load` and TLE parsing: trailing spaces and tabs after the 69 columns of a line are ignored (padded sources); everything else
  stays strict (a short line, other extra characters, leading blanks are still refused).
- `look.dopplerHz` is `downlinkHz * (-rangeRate / c)`; `downlinkHz` is 0..1e11 (0 or absent gives 0).
- `track`: `stepS` a whole number 5..60, span at most 6 hours and at most 720 points (721 refused).
- `load`: `maxSats` a whole number 1..64 (default 64); records beyond it and duplicate catalogue numbers (the newer epoch
  wins) count as rejected; the set is replaced only when at least one record was accepted: a load that accepts nothing
  (empty text, garbage body) keeps the previous set and answers `accepted: 0`, the `rejected` count and `"unchanged": true`
  (so a bad download changes nothing, as Task 6 relies on).
- **A disabled module answers `zse_call`.** The module registers its methods in its constructor, as every ZeeSDR module
  does, and the instance exists while switched off. The shell does not need to enable it (Task 7 note: no enable step).
- Time: a call may take longer than the registry's 100 ms guideline: `passes` over 32 satellites and 72 hours took 0.20 s
  in a Debug build here (about 13 000 propagations each); the shell should call it from a background task, as Task 7 says.
  `zse_call` holds the engine's API mutex for that time; DSP threads never take it.
- Observer and orbits are memory only; the module logs one line with counts ("loaded N orbits, M rejected") and never the
  place or any TLE text (`SatPredictor.NeverLogsLocationOrTle`).

**Not done / left for later.** Polar motion, nutation and leap seconds are ignored (documented, far below TLE accuracy).
Real-sky agreement (the [HW] ISS check) is still the owner's. The review, bug-hunt and security pass over
`engine/zeesdr/orbit/` named in Task 3 is for the controller to run.
## Appendix: catalog sources (Task 4, checked 2026-11-22)

Each frequency below was read from the SatNOGS DB public API (`https://db.satnogs.org/api/transmitters/?satellite__norad_cat_id=<n>`, only records with status active and alive), and the satellite's recent activity from the AMSAT status page (`https://status.amsat.org/`, daily report counts). The orbit data in `satellites/tle-snapshot.txt` is real CelesTrak data: one HTTPS GET per group (`GROUP=STATIONS`, `AMATEUR`, `WEATHER`, `FORMAT=TLE`, User-Agent ZeeSDR) made with curl on 2026-11-22, then filtered to the catalog's NORAD numbers by the same logic as `scripts/make-tle-snapshot.ps1` (run by hand in a shell rather than through the script; no element was typed or generated). Every listed satellite has a record (epoch 21 Nov 2026); all 14 lines pass the length 69 and checksum test.

| NORAD | Satellite | Downlink used (SatNOGS record) | Activity cross-check |
|---|---|---|---|
| 25544 | ISS | 145.800 MHz FM voice ("Mode V/V FM"), 145.800 MHz SSTV ("Mode V Imaging", updated 2025-10), 145.825 MHz APRS ("Mode V APRS") | AMSAT status: ISS [FM] has the most reports |
| 57166 | Meteor-M N2-3 | LRPT 137.900 MHz and 137.100 MHz, 72 and 80 kbps records both listed | CelesTrak WEATHER group lists it |
| 59051 | Meteor-M N2-4 | LRPT 137.900 MHz and 137.100 MHz, 72 and 80 kbps records both listed | CelesTrak WEATHER group lists it |
| 27607 | SO-50 | 436.795 MHz FM ("Mode V/U FM Voice CTCSS 67.0 Hz"; SatNOGS record dates from 2019) | AMSAT status: many daily reports |
| 44909 | RS-44 | transponder 435.610 to 435.670 MHz USB (centre 435.640) | AMSAT status: many daily reports |
| 24278 | FO-29 | transponder 435.800 to 435.900 MHz USB (centre 435.850) | AMSAT status: many daily reports |
| 7530 | AO-7 | mode B transponder 145.925 to 145.975 MHz USB (centre 145.950) | AMSAT status: many daily reports |

Left out because they could not be confirmed as working: **AO-91** (AMSAT status shows only a handful of reports) and **AO-95** (not on the AMSAT status page; SatNOGS data from 2019). Retired list: NOAA 15, 18 and 19 (APT ended in 2025, as ranked in the 4a plan). The 80 kbps Meteor mode is not decoded by ZeeSDR (4b), and the catalog says so. The owner's [HW] listening still confirms each downlink; the catalog's `verifiedOn` dates are 2026-11-22.

## Appendix: Lane S Task 9 handoff notes (2026-11-22)

- **Task 10 (pass reminder) was skipped.** It is a stretch task. It needs no background process, but it was not required and no time was left for it. Nothing else depends on it.
- **Owner [HW] item: Doppler moves only the selected receiver's VFO.** A decoder has its own VFO (ISS APRS and SSTV decoders, Meteor), and it may not follow the corrected frequency. Check on a real ISS pass that the APRS or SSTV decoder stays on the signal; if not, the follower needs to move the decoder's VFO too.
- Doppler is pinned to the receiver that was selected when it started; a different selected receiver pauses it. It never re-centres the tuner: a target outside the band stops it with a sentence.
