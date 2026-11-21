<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# Phase 1d handoff (beginner experience)

Completed 2026-11-20 on branch `phase1d` (draft PR #4). Plan: [2026-11-19-phase1d-beginner-ux.md](plans/2026-11-19-phase1d-beginner-ux.md).
Packaging (Phase 1e) ran in parallel and is merged into the same branch; see [the Phase 1e handoff](phase1e-handoff.md).

**ABI unchanged:** `zse` 2 (engine) and `zsr` 1 (renderer). The engine changes in 1d are descriptors, a settings-registry
hook and a new module, not ABI.

Test totals recorded in the ledger (this machine, WARP for GPU and app tests; the final verification run is the
reviewers', not repeated here):
- **Native (CTest, superbuild):** 685 passed + 4 skips after the rtl_tcp fix wave (the 1b expected skips plus
  `BoundedTcp.CancelDuringNameLookup`, see Known flakes).
- **App (`scripts/test-app.ps1`):** after Task 16, Shell 483 passed + 2 expected skips, Native 76, App 59. The final fix wave
  adds tests; its totals belong to the final verification.
- The app self-test takes about 10 s of its 160 s budget.

## What shipped
- **Help pack, â“˜, tooltips, F1** (Tasks 6, 13). A help pack in JSON (not `.resw`; `WithCulture=false`) with a resolver, value
  meanings ("Now: ... , ...") and a coverage test (`HelpCoverage.EveryRowSettingHasFullHelp`). Every setting row has an â“˜
  button and a tooltip; F1 opens the same flyout for rows and toolbar controls (`HelpPresenter`).
- **Presets and the "What are you listening to?" picker** (Tasks 8, 9, 14). Ten shipped presets in `presets\`: FM broadcast,
  airband, shortwave broadcast, HF ham SSB, ham 2 m / 70 cm, marine VHF, pagers, PMR446/FRS, weather satellites and ADS-B,
  plus Custom. Your own presets go in `%APPDATA%\ZeeSDR\presets`. A preset changes only its own fields, keeps an in-range
  station and is refused if its file carries anything else. The picker is on the toolbar and in the "More" menu at narrow
  widths. The title bar drags by every empty pixel, and a title-bar click closes the command palette.
- **Coaching and TeachingTips** (Tasks 10, 11, 15). The coach reacts to clipping, a closed squelch and silence after start;
  it is rate-limited, mutable and never changes a setting. Six TeachingTips show once each, one at a time, with target
  fallback; Advanced, General, Help has "Show the tips again". Tips are held back while the wizard is pending.
- **Driver detection and the elevated helper** (Tasks 5, 7, 16). A read-only SetupAPI probe classifies an RTL-SDR as Ready,
  Needs a driver or Not found. One shared `DriverSetupViewModel` drives the driver dialog: an explained page, a user
  click, then `zeesdr-driver-helper.exe` through the Windows UAC prompt. Every other outcome leads to the Zadig steps.
  Nothing elevates on its own, and no test runs the helper without `--dry-run`.
  - The helper installs Windows' inbox `winusb.inf` on one RTL-SDR interface 0 (`USB\VID_xxxx&PID_yyyy&MI_00` only, never
    the composite parent). It is `asInvoker`, uses the static CRT and system-DLL imports only (a CTest checks the PE imports),
    and reads the hardware ids itself after elevation.
  - **Exit codes 0-8, frozen:** 0 installed; 1 installed, restart needed; 2 bad arguments; 3 not an RTL-SDR interface 0;
    4 not elevated; 5 device not present; 6 inbox WinUSB driver node not found; 7 install failed (anything this run changed
    is restored); 8 another install is running. `--dry-run` validates and looks up only.
  - Rule added beyond the plan: the device part of the instance id must equal one of the device's hardware ids, and the dry
    run also checks the hardware ids (exit 3).
- **First-run wizard** (Tasks 12, 16). A fresh config root opens it: radio check, driver step, task preset, Start listening.
  Finish applies the preset through the picker and starts; Skip only marks it done. It never shows again.
- **rtl_tcp** (Tasks 2, 3). `rtl_tcp_source` on descriptors with a bounded network layer (connect, send, receive and name
  lookup each have a deadline) and a plain message per failure. The engine tests and the app self-test stream from a
  loopback server. A config repair adds newly bundled modules to an existing config.
- **Core IQ settings** (Task 1). DC block, invert IQ and decimation, as Advanced settings in the Source section.
- **Renderer nits** (Task 4). The VFO chip reads in full; the centre line no longer crosses the axis numbers.
- **Self-test coverage.** The app self-test covers the wizard, the driver dialog (without elevation), the rtl_tcp loopback,
  TeachingTips and the help paths.

## Final fix wave
Landed in 9a271e71 (A1-A4: driver), ee277185 (C1, C2, D: CI-tolerant waits, File path re-fit) and 0edd4613 (B1-B6,
E1-E10). Highlights:
- **Driver:** a dongle already on Zadig's libusbK or libusb0 counts as ready, and the probe state is read on the UI thread.
- **Wizard:** the focus trap is fixed. Tab cycles inside the card, the window's shortcuts are blocked while it shows, the
  focus goes to Start when it closes, and it never opens under a dialog.
- **Presets:** a second preset apply is refused while one is running.
- **Keyboard-only test:** the keyboard-only wizard test takes the rtl_tcp path when a real RTL-SDR is plugged in.

Not taken:
- **B1's "update only when dirty"** for the title-bar regions. It made later settings-panel changes fail inside WinUI during
  the self-test, so it was reverted and the regions are still recomputed on every layout pass.
- **Failing-first tests** for E1, E4, B4 and B5. These would need new UI-automation scenarios.

Verification after the wave:
- **Shell tests:** 488 passed, 2 skipped.
- **Native tests:** 76/76 passed.
- **SelfTestTests:** 7/7 passed.
- **Packaged release:** passed `--self-test` (`scripts/package.ps1`).
- **App UI tests:** 58/59. The keyboard-driven tests (`WizardKeyboardOnly`, sometimes `InfoButtonOpensFlyout`) failed on the
  dev desktop at a different keypress on each run, because the test window wasn't in the foreground (Windows Search /
  Explorer held it). Rerun them on an idle desktop or in CI.
- **CI:** the CI run for 05861d42 did not start, because the GitHub account's billing or spending limit blocked Actions.
  Once that is fixed, rerun it.
## Review rounds and outcomes (from the ledger)
- **Pre-flight:** 2 blocking (the helper's bare VID/PID match could WinUSB the composite parent; rtl_tcp would become the
  default source on a fresh config), 15 important, 26 minor. All proposed rulings R1-R40 and D1-D3 were accepted and
  folded into the plan; R1 was made stricter (`MI_00` only).
- **Task 1:** approved with minors (see Deferred).
- **Batch 2-4 (engine rtl_tcp, renderer):** approve, 0 Critical/Important. Minors fixed in 4c6875ef: per-address connect
  budget, leading-zero IPv4 octets, cancel tests assert still running.
- **Batch 6, 8-12 (shell):** approve with fixes, fixed in a1763468, 14bb1264 and 2397e4ef: the wizard applies through the
  picker, tips target only shown rows, a part-applied preset says what changed, preset text cannot forge log lines.
- **Batch 5 + 7 (helper, driver):** approve, 0 Critical/Important; the minors went to the final wave.
- **Batch 13 + 14 (help UI, picker):** approve with fixes (two important, the rest minor) to the final wave.
- **Batch 15 + 16 (window wiring, wizard):** approve once I1 is fixed (wizard focus not trapped); E2-E10 to the final wave.
- **CI on d1532ca3:** two failures, `RendererHostTests.DisposeFromOtherThreadThrows` and `UiImportTests.FromFixtureFolder`;
  the failed jobs were re-run to tell a flake from a regression.

## Expected skips and known flakes
- **Native:** the 1b expected skips, and `BoundedTcp.CancelDuringNameLookup`, which skips locally because the resolver
  here answers too fast to cancel.
- **App:** the 1c ones (`SkipsFileLinkEntries`, `PresetCatalog.SkipsReparsePoints` without the symlink privilege, "no
  interactive desktop" on CI).
- **Flaky:** `CtrlKOpensAndTunes` when run alone (pre-existing). A settings-controls path-fit step in the self-test was
  seen flaky once (299 px of 179 px; the File path box clipped).

## Known limitations
- The help pack is JSON; the move to `.resw` is deferred to Phase 5 (spec deviation, accepted).
- The spec said libwdi for the driver; 1d uses Windows' signed inbox WinUSB driver through a helper, with Zadig as the
  fallback (spec deviation, accepted). If `DiInstallDevice` cannot bind WinUSB on some PC, the helper exits 6 and the app
  shows the Zadig steps; later the helper's internals can change without changing the app (same exit codes).
- **The helper has not run on hardware:** `install_winusb.cpp` is exercised only by [HW] item 2. Concern: the `winusb.inf`
  match is by `InfFileName`; a driver-store path would be a safe exit 6.
- A local process could squat the helper's `Global\` mutex name (accepted, commented in code).
- One illustration only in the help; upconverter offsets are Phase 2; regional preset values are best effort.
- The engine has no "stopping" flag of its own for the rtl_tcp Stop race (the shell guards it).

## Deferred minors and accepted items
- **Task 1:** M1 FFT span label versus data during a decimation change; M2 a very low effective rate gives reshaper keep=0
  (check the crash risk); M3 the test does not prove the VFO is outside the band; M4 dcBlock/invert reaching DSP is unproven;
  M5 setting the same value restarts DSP; M6 copy nits.
- **Batch 2-4:** m4 (the rtl_tcp instance is dropped when its DLL is missing) accepted and documented. Concerns:
  `ServerCloseReportsLost` uses a fixed timer; `sendAll` has its own deadline on a non-blocking socket; a leaked name lookup
  is only logged.
- **Task 3 deviations:** a `SettingsRegistry::rejectReason` hook (an engine change beyond the file list, ABI the same);
  `ensureBundledModules` seeds an instance only for a newly appended module; a `gainDb` key; bookmark chips capped at 160 DIP.
- **Task 6:** the help pack uses `WithCulture=false`; `FakeEngine.Post` is opt-in async.
- Anything in the review lists above that the final fix wave does not take stays parked here; the reconciliation names which.

## Notes for Phase 1e
- The installer ships `zeesdr-driver-helper.exe` beside `ZeeSDR.exe` and installs per machine (Program Files), so the
  elevated helper sits in an admin-only folder. The portable zip carries the inherent risk of an unsigned elevated exe in
  a user-writable folder (R10). The exit codes 0-8 are frozen. See [phase1e-handoff.md](phase1e-handoff.md).
- `presets\` and the new `modules\rtl_tcp_source.dll` ship in the app folder (`scripts/package.ps1` copies them).

## Owner [HW] batch (needs you, the RTL-SDR and an unlocked desktop)
From the worktree after `. scripts/devshell.ps1`, `cmake --build build/all-x64-release` and
`scripts/build-app.ps1 -Configuration Release`; run
`app\src\ZeeSDR.App\bin\x64\Release\net10.0-windows10.0.26100.0\win-x64\ZeeSDR.exe`. "Fresh" means add
`--config-root C:\ZeeSDR-trial-<n>` (a new folder each time) so your own settings stay untouched.

1. **First listen:** fresh, RTL-SDR plugged in. The wizard says it is ready; choose FM broadcast and Start listening. Time
   launch to hearing a station (goal under 2 minutes). When the tip points at the waterfall, click a bright line.
2. **Driver install via UAC (optional, about 10 minutes, reversible):** in Device Manager uninstall the RTL-SDR's driver
   (tick "Attempt to remove the driver") and replug. Fresh ZeeSDR: the wizard says it needs a driver. Read the explanation
   and press Install driver. Answer the UAC prompt **No**: nothing changes, the Zadig steps appear, no second prompt. Press it
   again and answer **Yes**: "Driver installed", then Start listening plays. If it fails, note the message and follow the
   Zadig steps (they must work as written).
3. **In use elsewhere:** with SDR++ holding the dongle, press Start: the message says it is in use, with no driver offer.
4. **Tooltips and help:** hover Gain, Bandwidth, Squelch level and Volume (tooltip after about half a second); â“˜ on
   Bandwidth (the animation plays, and stands still with Animation effects off); F1 in the frequency box.
5. **Coaching:** clipping at maximum manual Gain; squelch dragged to the top (after 20 s); no antenna on an empty frequency,
   Stop and Start (after 30 s, the checklist; "Don't show this again" survives a restart).
6. **Presets:** try each; note any frequency, mode or band plan that is wrong for your country. ADS-B only shows
   information. After tuning away, the picker shows Custom.
7. **TeachingTips:** fresh; six tips, one at a time, never again after a restart; "Show the tips again" restores them.
8. **rtl_tcp (optional, needs `rtl_tcp.exe`):** run `rtl_tcp -a 127.0.0.1`, pick RTL-TCP and Start: it plays. A wrong port
   says nothing is listening. Closing the server while playing says it closed the connection and the button returns to
   Start. Try a second PC on your network.
9. **IQ settings:** "Remove the centre spike" removes the middle spike; Decimation 2x halves the visible width; "Swap I and Q"
   mirrors the spectrum.
10. **Title bar:** drag by the gaps between controls and by the name; at minimum width the picker is in the "â‹¯" menu; a
    title-bar click closes Ctrl+K.
11. **Waterfall labels:** the VFO chip reads in full; the VFO line does not cross the axis numbers.
12. **Narrator:** reads the tip, the flyout and every wizard page; the wizard works with Tab, Enter and Esc only.
13. **No crash on close:** close once with a tip showing, once with the wizard open and once with a flyout open; no
    "ZeeSDR stopped working" and no Application-log error 0xc000027b.
14. **Packaged build:** repeat items 1 and 2 from the installed copy ([phase1e-handoff.md](phase1e-handoff.md)).
15. **Still pending:** the 1c [HW] batch ([phase1c-handoff.md](phase1c-handoff.md)), the 1b and 1a batches and the Phase 0
    checklist.
