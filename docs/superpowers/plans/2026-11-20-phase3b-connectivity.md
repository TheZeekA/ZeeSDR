<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# ZeeSDR Phase 3b: Connectivity Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Let ZeeSDR work with other programs and other computers, safely, and finish what 3a deferred.
- **Connectivity:**
  - a **rigctl server**, so WSJT-X, Gpredict, fldigi and logging programs can read and set the frequency and mode;
  - a **rigctl client**, so ZeeSDR can drive a transceiver or follow its frequency;
  - an **IQ exporter**, which sends the raw radio signal to another program;
  - a **network audio sink**, which sends the sound to a decoder;
  - **`zeesdr-server.exe`**, which a stock SDR++ client connects to unchanged.

  Every listener is off by default, listens on this computer only by default, and needs an explained choice before other computers can reach it.
- **3a carry-over:**
  - more than one receiver;
  - scanning a bookmark list with lockouts;
  - the general scanner UI with its hits table;
  - the bookmark-chip hover card and "click a VFO to select it";
  - the recorder UI and "Find FM stations" if 3a's stretch work didn't land them.

**Architecture:** Two lanes in parallel git worktrees, meeting at three merge points (as in 3a).
- **Lane N (native, C++)** builds:
  - a shared, bounded network library, `zeesdr_net`, carved out of 1d's rtl_tcp client and extended with a listener;
  - the four SDR++ connectivity modules, ported in place to descriptors on top of it;
  - a pure SDR++ server-protocol library, `zeesdr_sdrpp_proto` (packet framing, a SmGui draw-list codec, and generation of the remote panel from descriptors);
  - the `zeesdr-server` console program;
  - scanner list mode;
  - the receiver guarantees;
  - renderer ABI 3.
- **Lane S (shell C# and app WinUI)** builds:
  - the Connections section, the LAN-warning guard and its dialog, and connection status;
  - the scanner, receiver and (if needed) recorder view-models and UI, coded against the contracts below.

**Engine ABI:** stays at **3**; no task in 3b changes `zeesdr_engine.h`. All new engine surface is settings, telemetry and `zse_call` methods.

**Renderer ABI:** goes to **3** (Task 7).

**Tech Stack:** Unchanged from 3a:
- .NET SDK 10.0.404, Windows App SDK 1.8, CommunityToolkit.Mvvm 8.4.2, System.Text.Json (source-generated), MSTest 4.5.3, FlaUI.UIA3 4.0.0;
- C++20, CMake, vcpkg; Winsock 2 (already linked by `zeesdr_core`); zstd (already a dependency).

No new NuGet package and no new vcpkg port.

**Spec:** `docs/superpowers/specs/2026-11-15-zeesdr-design.md`. Binding sections:
- §5.1a: a stock SDR++ client can connect to `zeesdr-server`, which emits SmGui generated from descriptors; no new ZeeSDR-only network protocol.
- §8, rows Sinks (network sink), Misc (rigctl server and client, IQ exporter, scheduler "if present upstream"), Server (`zeesdr-server.exe`, engine only) and Core (multiple VFOs).
- §9 item 3 (Tools).
- §6.1–§6.5: descriptors with full help, Simple/Advanced, presets never carrying `File`/`Folder` settings.
- §1 (product rules), §3 (constraints), §12 (testing).

**Inputs:**
- the 3a plan `docs/superpowers/plans/2026-11-20-phase3a-listening-tools.md`; its Global Constraints are the base of this plan's, and Tasks 1, 2, 4, 5, 6, 8 and 9 below implement its Tasks 11–17 with the amendments written here;
- the 3a pre-flight rulings `2026-11-20-phase3a-preflight.md`. B1, B2, I1–I8 still hold; B2 changes the hits contract the 3a plan describes;
- `docs/superpowers/phase3a-handoff.md` (written at 3a's end): what landed, the P11 feasibility outcome, deferred minors;
- `docs/module-porting.md`, especially "Module methods (ABI v3)", "Engine tasks (ABI v3, ruling B1)" and its **hard teardown rule**, and "Folder settings";
- upstream sources (unported):
  - `engine/sdrpp/misc_modules/{rigctl_server,rigctl_client,iq_exporter,scheduler}/src/*`
  - `engine/sdrpp/sink_modules/network_sink/src/main.cpp`
  - `engine/sdrpp/core/src/{server.cpp,server.h,server_protocol.h}`
  - `engine/sdrpp/core/src/gui/smgui.{h,cpp}` (the wire format only; ImGui is never built)
  - `engine/sdrpp/core/src/utils/proto/rigctl.{h,cpp}`
  - `engine/sdrpp/core/src/dsp/compression/sample_stream_compressor.h`
  - `engine/sdrpp/source_modules/sdrpp_server_source/src/sdrpp_server_client.cpp`: the client we must satisfy;
- 1d's rtl_tcp client, which provides the bounded TCP pattern: `engine/sdrpp/source_modules/rtl_tcp_source/src/{bounded_tcp.h,bounded_tcp.cpp,endpoint.h}`.

## Global Constraints

The 3a Global Constraints apply unchanged except where this section overrides them. They cover:
- SPDX lines; platform and packages;
- threading, including no XAML work after `Window.Close`;
- "controls never send a value the user didn't pick";
- untrusted input; §6.5 security; product rules;
- tests; build commands.

These are restated or added for 3b:

- **ABIs:**
  - `zse_abi_version() == 3` throughout 3b: `engine/zeesdr/abi/zeesdr_engine.h` is not modified. A task that finds it needs an engine header change stops and asks the controller; any change would be additive and bump to 4.
  - `zsr_abi_version() == 3` after Task 7, and only Task 7 touches `render/include/zeesdr_render.h`.
  - The app's startup check stays an exact match; the constant is bumped in the DLL's commit.
  - Additive only: no existing function signature, struct layout, event payload field, schema field, setting key, method or error meaning changes. The one exception is the scanner's `target` enum, which gains an option (`list`).
- **Lanes and file ownership:**
  - **Lane N** owns:
    - `engine/**`, `render/**`, `tools/zeesdr-server/**`, `docs/zeesdr-server.md`, `docs/module-porting.md`, `docs/upstream-sync.md`;
    - the new-file lines of `scripts/package.ps1` and `installer/zeesdr.iss` (Task 17 only);
    - in Task 7 only, the ABI touch-points `app/src/ZeeSDR.Native/Interop/{ZsrApi.cs,NativeVersions.cs}` and the `RendererAbi` constant in `app/src/ZeeSDR.App/Composition/ShellComposition.cs`.
  - **Lane S** owns everything else under `app/**`, plus `README.md`, `docs/INSTALL.md` and the handoff.
  - A task that must touch the other lane's files says so in its Files list.
- **Every network listener** (rigctl server, IQ exporter in TCP-server mode, network sink in TCP-server mode, `zeesdr-server`), and every outbound sender (rigctl client, IQ exporter TCP client/UDP, network sink UDP), follows the **Security baseline** below. Its tests include the fuzz-style tests named there.
- **Product rules:**
  - Every new engine descriptor is `Tier::Advanced` and has full help (`help.short`; plus `detail`, `effect` and `whenToChange` when not readOnly). `Lint.AllOwnersClean` covers the new owners.
  - **The Simple setting count stays exactly 10** (`UiSettings.SimpleShowsAboutTenControls`), and the Connections section never appears in Simple.
  - Shell copy (section text, dialogs, status templates, "how to connect WSJT-X" steps) lives in the help pack under keys pinned in `HelpKeys`. No new `app.*` setting is added in 3b.
  - Jargon on first use:
    - "IQ" is "the raw radio signal (IQ)";
    - "rigctl" is "rigctl (the radio-control protocol used by WSJT-X, Gpredict and fldigi)";
    - "port" is explained in the port setting's help;
    - "LAN" is never shown; the UI says "other computers on your network".
- **Network code:**
  - Upstream's `utils/networking.h` and `net.h` (`net::listen`, `readAsync`) are **not used** by any 3b module or tool; everything goes through `zeesdr_net`.
  - No module, worker or connection thread takes `Engine::apiMutex()` or calls `zse_*`. Work that must serialise with the C ABI is posted with `postEngineTask` (ruling B1), and the poster waits on a condition variable that also wakes on its stop flag, with a deadline.
  - Every module that posts tasks follows the hard teardown rule and has a "delete while posting" test, run with `--repeat until-fail:20`.
- **Tests:**
  - Never use a fixed port: `engine/tests/support/free_port.h` provides `int zeesdr::test::freePort()` (bind `127.0.0.1:0`, read the port, close).
  - Tests use the loopback interface only and never need the real network, a firewall prompt or elevation.
  - Fuzz-style tests use a fixed seed (`std::mt19937 rng(0x3B)`) and print the seed and the failing input in hex on failure.
- **CPU throttle and workspace (read before every task):**
  - Native builds use `cmake --build build/all-x64-<cfg> -j 6`. When both lanes build at once, set `$env:ZEESDR_JOBS = 3` in each shell.
  - Tests: CTest `-j 2`; `dotnet test` `MaxCpuCount` 2 (runsettings; keep it). Never run two full app suites at once.
  - **Never search the whole disk.** Search only inside your worktree (`G:\ZeeSDR-wt\phase3b-native` or `G:\ZeeSDR-wt\phase3b-shell`).
  - Commits are signed with the owner's key.
- **Testing is local only:** GitHub CI is unavailable, and the local suites are the gate.
  - Every batch point records local totals (CTest Debug and Release, `dotnet test` Debug and Release) in the handoff.
  - Don't push unless the controller asks.

## Security baseline for every listener and sender (the owner's rules, made exact)

| Rule | Exact requirement | Proved by |
|---|---|---|
| Off by default | `enabled` defaults to `false` and nothing binds or sends until the user turns it on. `zeesdr-server` exits with a usage message unless run explicitly. A preset, starter list or SDR++ import never sets `enabled` or `allowLan`. | `*.OffByDefaultBindsNothing` (Tasks 12–15); `SdrppImporter.NeverImportsNetworkSettings`, `PresetCatalog.NetworkFieldsRefused` (Task 18) |
| Localhost by default | Listeners bind `127.0.0.1` unless `allowLan` is true, in which case they bind `0.0.0.0`. There is **no typed bind address**; upstream's `host` key for listeners is dropped on config load. Senders accept only a loopback destination (`localhost`, `127.0.0.0/8`, `::1`) unless `allowLan` is true; any other destination is refused with "To send to another computer, turn on “Allow other computers” first." `zeesdr-server` binds `127.0.0.1` unless `--allow-lan`. | `NetPolicy.BindAddressFollowsAllowLan`, `NetPolicy.LoopbackHostRules`, `*.NonLoopbackDestinationRefusedWithoutAllowLan`, `ServerCli.LanNeedsFlag` |
| Explained opt-in | The shell shows the LAN warning dialog before it sends `allowLan = true`. Cancel sends nothing. `zeesdr-server --allow-lan` prints the same warning paragraph. Turning `allowLan` off closes every connection and rebinds to `127.0.0.1`. | `LanGuard.*`, `UiConnections.LanToggleAsksFirst`, `RigctlServer.AllowLanOffRebindsAndDropsConnections` |
| Bounded connections | rigctl server: 4. IQ exporter TCP server: 4. Network sink TCP server: 4. `zeesdr-server`: 1 (upstream: a second client gets `COMMAND_DISCONNECT`). Extra connections are accepted and closed at once, with a `notice`. | `NetListener.ExtraConnectionsClosed`, `ZeeSdrServer.SecondClientGetsDisconnect` |
| Input size limits | rigctl line ≤ 1024 bytes; an over-long line is discarded up to its newline and answered `RPRT 1`. Compound commands ≤ 8 letters. SDR++ packet `size` within [8, 65 536] client→server, otherwise disconnect. Draw-list strings ≤ 65 535 (protocol), ≤ 4096 elements. rigctl reply lines (client) ≤ 256 bytes. Data sent to IQ/audio senders is read and discarded in ≤ 4 KiB reads. | `RigctlProto.*`, `SdrppPacket.*`, `SmGuiCodec.*` |
| Timeouts | Accept loops wake every 200 ms to check stop. rigctl: idle 300 s. SDR++ server: first packet within 10 s of connect, each packet body within 5 s of its header, TCP keepalive on. Every send has a 3 s budget (`sendAll`); a streaming client whose queue makes no progress for 5 s is disconnected. rigctl client: resolve 5 s, connect 5 s, each reply 2 s. Engine-task waits ≤ 2 s (rigctl answers `RPRT 1` on timeout). | `NetListener.IdleTimeoutCloses`, `ZeeSdrServer.SilentClientDroppedAfter10s`, `IqExporter.StalledClientDisconnected` |
| Never block DSP | DSP and audio threads only push into a bounded per-connection queue. IQ: ≤ 1 s of data and ≤ 8 MiB; audio ≤ 1 s; `zeesdr-server` ≤ 2 s and ≤ 32 MiB. On overflow the oldest data is dropped and `droppedBytes` is counted. | `IqExporter.SlowClientDoesNotStallDsp`, `NetworkSink.StalledClientDoesNotStallAudio` |
| No crash on malformed input | Parsers are pure, take spans, never throw, never index past the input, and return an error value. Every parser has a seeded fuzz test of ≥ 100 000 inputs (random bytes, mutations of valid inputs, truncations, extreme numbers), and every listener has a live "garbage over the socket" test that checks the service still answers a valid request afterwards. | `RigctlProto.FuzzNeverCrashes`, `RigctlReply.FuzzNeverCrashes`, `SdrppPacket.FuzzNeverCrashes`, `SmGuiCodec.FuzzDecodeNeverCrashes`, `RemoteUi.FuzzActionsNeverCrash`, `RigctlServer.GarbageThenValidCommand`, `ZeeSdrServer.GarbageThenValidSession` |
| Least remote power | Remote SDR++ clients can change only the server's source picker and the selected source's `bool`/`int`/`float`/`enum` settings and actions. `string`, `file`, `folder`, `color` and `frequency` settings are never offered or accepted remotely (no remote path or host editing). Remote rigctl can tune, change mode and start/stop the radio only while `control` is on, and start/stop the recorder only while `recorderControl` is on (off by default). | `RemoteUi.NeverOffersPathsOrHosts`, `RemoteUi.ActionOnUnlistedIdRefused`, `RigctlServer.RecorderControlOffByDefault` |
| Plain failures | Port in use: "Port {port} is already used by another program. Pick another port, or close that program." Another bind failure: "ZeeSDR couldn't open port {port} ({code}). Try another port." Neither is ever a crash or a silent failure. | `NetListener.PortInUseSentence` |
| Privacy | Nothing is sent anywhere unless the user turned a tool on; there is no telemetry and no discovery broadcast. UDP broadcast and multicast destinations are refused (`SO_BROADCAST` never set). | `NetPolicy.BroadcastAndMulticastRefused` |

## Review Focus

1. **A hostile or broken peer on any port.**
   - Cases:
     - a port scanner opening 1000 connections;
     - a client that sends 50 MB without a newline;
     - a client that sends one byte a minute;
     - NUL bytes and UTF-16 in rigctl commands;
     - `F 1e400`, `F nan`, `F -5`, `M WFM 99999999999`;
     - an SDR++ packet claiming 4 GB;
     - a UI action for a widget the server never drew;
     - a draw-list string length running past the packet.
   - Expected: each is refused or closed with no crash. The service keeps answering the next valid request, the connection count never passes its cap, and memory stays bounded.
   - Tests:
     - Task 10: `NetListener.ExtraConnectionsClosed`, `NetListener.IdleTimeoutCloses`.
     - Task 11: `RigctlProto.FuzzNeverCrashes`, `RigctlProto.OverlongLineDiscarded`, `RigctlProto.ExtremeNumbersRefused`.
     - Task 12: `RigctlServer.GarbageThenValidCommand`.
     - Task 16: `SdrppPacket.FuzzNeverCrashes`, `SdrppPacket.OversizeHeaderIsFatal`, `RemoteUi.ActionOnUnlistedIdRefused`.
     - Task 17: `ZeeSdrServer.GarbageThenValidSession`.
2. **Port in use, firewall prompt, and the LAN opt-in.**
   - Cases:
     - another program (or a second ZeeSDR) holds 4532;
     - the user turns on "Allow other computers" and Windows asks about the firewall;
     - the user turns it off again while WSJT-X is connected from another PC.
   - Expected: a plain sentence in the tool's status; the warning dialog explains the firewall prompt before it appears. Turning the option off closes remote connections at once and rebinds to `127.0.0.1`.
   - Tests:
     - Task 10: `NetListener.PortInUseSentence`.
     - Task 12: `RigctlServer.AllowLanOffRebindsAndDropsConnections`.
     - Task 18: `LanGuard.ConfirmsOnlyTurningOn`.
     - Task 19: `UiConnections.LanToggleAsksFirst`.
3. **A consumer that stops reading.**
   - Cases: a decoder paused in a debugger; Wi-Fi dropping mid-stream; a UDP destination that doesn't exist; an SDR++ client on a slow link at 2.4 MS/s float32.
   - Expected: the audio and the waterfall never stutter; the queue drops the oldest data and counts it; a TCP client that makes no progress for 5 s is disconnected with a notice; UDP to nowhere costs nothing.
   - Tests:
     - Task 14: `IqExporter.SlowClientDoesNotStallDsp`, `IqExporter.StalledClientDisconnected`.
     - Task 15: `NetworkSink.StalledClientDoesNotStallAudio`.
     - Task 17: `ZeeSdrServer.SlowClientDropsNotStalls`.
4. **Two controllers at once.**
   - Cases:
     - WSJT-X tunes while the scanner runs;
     - Gpredict's Doppler updates arrive while the user drags the VFO;
     - the rigctl client follows a transceiver that ZeeSDR also tunes;
     - two rigctl programs connected at once.
   - Expected:
     - the last tune wins and nothing deadlocks;
     - a remote tune of the scanned receiver stops the scan, saying the frequency was changed;
     - in "follow the radio" mode ZeeSDR never echoes a tune back to the rig (no ping-pong);
     - commands from two connections are applied in arrival order.
   - Tests:
     - Task 3: `Scanner.ExternalTuneStopsScanWithReason`.
     - Task 12: `RigctlServer.TwoClientsSerialised`.
     - Task 13: `RigctlClient.FollowModeNoEchoLoop`, `RigctlClient.ToRigSendsEachUserTuneOnce`.
5. **Teardown while busy.**
   - Cases:
     - closing ZeeSDR with WSJT-X connected;
     - deleting the rigctl instance while a client floods it;
     - Ctrl+C on `zeesdr-server` mid-stream;
     - unplugging the RTL-SDR while an SDR++ client streams.
   - Expected: no hang longer than 5 s, no crash, no 0xC000027B, and the dongle is released.
   - Tests:
     - Task 12: `RigctlServer.DeleteWhileClientsPostingNoCrash` (`--repeat until-fail:20`).
     - Task 14: `IqExporter.DeleteWhileStreamingNoCrash`.
     - Task 17: `ZeeSdrServer.CtrlCWithClientExitsWithin5s`, `ZeeSdrServer.SourceLostTellsClientAndKeepsListening`.
     - Task 19: self-test `rigctl-loopback` followed by the close path (exit code 0).

## Planner's calls (decisions made without asking; cost if wrong in brackets)

- **P1 Lanes, worktrees and merge points.**
  - 3b starts from `phase3` after 3a's final merge, in `G:\ZeeSDR-wt\phase3b-native` (branch `phase3b-native`, Lane N) and `G:\ZeeSDR-wt\phase3b-shell` (branch `phase3b-shell`, Lane S).
  - Merge points are always a merge of `phase3b-native` into `phase3b-shell`; Lane N never merges Lane S:
    - **M1** after Task 3 (scanner list mode), before Task 5's integration steps.
    - **M2** after Tasks 6, 7 and 12 (receivers, renderer v3, rigctl server), before Task 9 and the integration steps of Task 18.
    - **M3** after Tasks 13–17, before Task 19's integration steps and Task 20.
  - Lane S uses `ZEESDR_NATIVE_BIN=G:\ZeeSDR-wt\phase3\build\all-x64-debug\bin` (the 3a result, ABI 3/2) until M1. After each merge point it uses `G:\ZeeSDR-wt\phase3b-native\build\all-x64-debug\bin`, once Lane N has built the merged commit.

  [A conflict at a merge point: the ownership rule confines each task to the files it lists.]
- **P2 Skippable carry-over tasks.**
  - Tasks 1, 2, 4 and 5 implement 3a Tasks 11–14, which 3a ran only as stretch work.
  - Each begins with a **skip check** against the merged `phase3` tree and `docs/superpowers/phase3a-handoff.md`: if every file the task creates exists and the handoff lists the task as done, the implementer runs only the task's "amendments" step (which can be empty) and its filter, and marks the rest done.
  - A partly landed task does only the missing steps.
  - The controller records skips in the handoff.

  [None.]
- **P3 One network library, `zeesdr_net`.**
  - A STATIC library in `engine/zeesdr/net/`, linked into each network module, `rtl_tcp_source` and `zeesdr-server`. It is not part of `zeesdr_core`: it holds no singletons and adds nothing to the core's export surface.
  - 1d's `BoundedTcp` and endpoint parser move there with `git mv` (rtl_tcp keeps working unchanged), and it gains the listener, the send queue, the UDP sender and the bind/destination policy (Shared contracts).

  [One more static library to link; avoids five copies of socket code.]
- **P4 The LAN opt-in is a setting with a fixed key, guarded by the shell.**
  - Every listener and sender module has the bool `allowLan` ("Allow other computers"). The engine enforces the bind and destination rules from it.
  - The shell's `LanGuard` shows the warning dialog before it sends `true` to any key named `allowLan`, whatever the owner, so later modules get the guard for free.
  - Users never type a bind address.

  [A module that names it differently loses the dialog; `Lint.NetworkOwnersHaveAllowLan` checks the four owners.]
- **P5 rigctl server.**
  - Port of upstream `rigctl_server` in place, as owner **`Rigctl Server`** (bundled instance).
  - Upstream's command set and response bytes are kept exactly, for compatibility with programs tuned against SDR++, including `RPRT 1` (not hamlib's `RPRT -1`) for errors, `\dump_state` and the `\get_powerstat` workaround for WSJT-X.
  - The parser is a new pure header, `rigctl_proto.h`: no exceptions, unlike upstream's `std::stoll`.
  - Every command runs as an engine task, and the connection thread waits ≤ 2 s for its answer:
    - `F`/`M`/`V` use `Engine::tuneVfo` and the radio's `mode` and `bandwidth` settings;
    - `f`/`m` read the VFO;
    - `\start`/`\stop` use `Engine::startSource`/`stopSource`;
    - `AOS`/`LOS` invoke the `Recorder` instance's `start`/`stop` actions. Upstream's modCom recorder interface is not ported; the meteor demodulator choice waits for Phase 4.
  - Up to 4 programs at once, serialised in arrival order.

  [Hamlib clients expecting negative error codes still treat non-zero as an error.]
- **P6 rigctl client.**
  - Port of upstream `rigctl_client`, owner **`Rigctl Client`**. Two directions:
    - **`toRig`** ("ZeeSDR tunes the radio", upstream behaviour, default): each user retune of the selected receiver sends `F <hz>`.
    - **`fromRig`** ("Follow the radio's frequency", the roadmap's panadapter use): polls `f` every `pollMs` and tunes the receiver through an engine task.
  - The panadapter IF (`panadapterIfHz`) defaults to 0, meaning off. Upstream's 8.83 MHz default would break an RTL-SDR used directly.
  - There is no automatic reconnect. A lost connection stops the client with a sentence.

  [Users of SDR++'s IF default must set it once; the help says so.]
- **P7 IQ exporter and network sink.**
  - Ports of upstream `iq_exporter` (owner **`IQ Exporter`**) and `network_sink`; the sink provider is **"Network"**, owner `sink.<stream>.Network`.
  - Wire formats are unchanged from upstream, so programs that read SDR++'s output read ours:
    - IQ: interleaved I/Q samples of the chosen type, little-endian, in packets of `packetSize` bytes;
    - audio: 16-bit little-endian PCM, mono or interleaved stereo, at the sink's `sampleRate`.
  - The TCP-server modes accept up to 4 clients (upstream: 1).
  - The status shows the bandwidth a stream needs ("about 4.8 MB/s, 38 Mbit/s").

  [None.]
- **P8 `zeesdr-server` uses its own config and only sources.**
  - A console program in `tools/zeesdr-server` that links `zeesdr_core` (in-tree, like `zeesdr-cli`). It drives the engine through the C ABI, plus core C++ for the IQ stream only (`sigpath::iqFrontEnd.bindIQStream`, under `Engine::apiMutex()`).
  - Default config root: `%LOCALAPPDATA%\ZeeSDR\server`, so it never edits the app's config. After `zse_init` it disables every instance whose module is not a source, which persists in its own config only.
  - One client at a time, as upstream. The source stops when the client disconnects (upstream leaves it running).
  - The draw list is generated from the selected source's schema by `zeesdr_sdrpp_proto` (P9).
  - It is not started by the app, and the app and the server can't share one RTL-SDR at once; the docs say so.

  [A source's settings that are strings (the rtl_tcp host) can't be changed remotely, by design (Security baseline).]
- **P9 Remote panel from descriptors.**
  - The draw list is:
    1. a source combo, disabled while running, as upstream;
    2. then, per visible setting of the selected source: `LeftLabel(label)` and the widget;
    3. a red `TextColored` line with the last start error, if any.
  - Widget per setting type:

    | Setting type | Widget |
    |---|---|
    | enum | `Combo` (option labels, `\0`-joined) |
    | bool | `Checkbox` |
    | int | `SliderInt` when max − min ≤ 1000, else `InputInt` |
    | float | `SliderFloat` |
    | action | `Button` |
    | readOnly | `Text` "label: value" |

  - Widget ids are `##zs.<key>` (the source combo: `##zs.source`), unique and ≤ 255 bytes.
  - A UI action is accepted only for an id in the last draw list sent, and only with the element type that widget takes.

  [Some upstream SDR++ sources draw richer UIs; ours is generic but complete for the RTL-SDR.]
- **P10 Scanner list mode** (Task 3): 3a's contract (`target` gains `list`, `setChannels`, `clearLockouts`, per-channel mode and bandwidth) with ruling B2's `hits` method. The manual-tune stop sentence becomes "Scan stopped because the frequency was changed (by you or another program)."

  [Changes one 3a sentence; the shell shows engine text verbatim.]
- **P11 Renderer ABI 3** (Task 7): the parts of 3a's P7 that 3a trimmed.
  - The bookmark `"hint"` is drawn in a hover card with "Tune here".
  - `ZSR_REQ_SELECT_VFO = 8` is added.
  - Both are additive; `ZSR_ABI_VERSION 3u`.

  [None.]
- **P12 Receivers** (Tasks 6, 8, 9): 3a Tasks 15–17 as written, with three amendments:
  - the rigctl server/client `vfo` enums follow instance changes like the recorder's and scanner's;
  - the IQ exporter's own VFO (VFO mode) is not a receiver and never counts toward the limit of 4;
  - if 3a's P11 gate failed (see the 3a handoff), Task 6 lands selection only and Tasks 8–9 drop per-receiver audio.

  [None.]
- **P13 Connections section.**
  - One advanced-only side-panel section, "Connections", holds the Rigctl Server, Rigctl Client and IQ Exporter owners. The network sink's rows stay in the Audio section with the stream's sink picker.
  - Each tool gets a card with:
    - its status sentence;
    - the connected programs (from the `connections` method, refreshed on the `clients` telemetry doorbell);
    - a "Copy address" button;
    - for the rigctl server, "How to connect WSJT-X / Gpredict / fldigi" steps from the help pack;
  - and below the card, the generated rows.

  [None.]
- **P14 Scheduler not ported.** Upstream `misc_modules/scheduler` is still unfinished (task and action headers, no working UI); §8 says "if present upstream". Recorded as a spec issue; re-checked at Phase 4's upstream audit.

## Spec issues found (for the owner)

- §5.1a and §8 "Headless server mode": upstream's server binds `0.0.0.0` with no authentication. `zeesdr-server` binds `127.0.0.1` unless `--allow-lan`, which prints a warning (P8 and the Security baseline).
- §8 "rigctl client": upstream drives the transceiver from SDR++ tuning; 3b adds the opposite direction, which the roadmap asked for (P6).
- §8 "scheduler (if present upstream)": still unfinished upstream; not ported (P14).
- §3 "strictly sequential": 3b runs two lanes, as 3a did, on the owner's instruction (P1).

---

## Shared contracts (written now so both lanes can code against them)

Tasks implement these exactly; the bodies are the implementer's.

### Network library (Task 10; C++, `engine/zeesdr/net/`, namespace `zeesdr::net`)

```cpp
// policy.h (pure)
enum class Scope { ThisComputer, Network };                       // from allowLan
const char* bindAddress(Scope s);                                  // "127.0.0.1" | "0.0.0.0"
bool isLoopbackHost(std::string_view host);                        // localhost, 127.0.0.0/8, ::1 (case-insensitive name)
bool isBroadcastOrMulticast(std::string_view host);                // 255.255.255.255, x.x.x.255 is NOT judged; 224.0.0.0/4, ff00::/8
std::string destinationProblem(std::string_view host, bool allowLan);  // "" or the sentence (lan / broadcast)
bool portValid(int port, int minPort);                             // minPort..65535
std::string portInUseText(int port);
std::string bindFailedText(int port, int wsaError);
std::string bandwidthText(double bytesPerSecond);                  // "about 4.8 MB/s (38 Mbit/s)"

// listener.h
struct ListenerLimits {
    int maxConnections;                         // extra accepts are closed at once
    std::chrono::milliseconds idleTimeout;      // no bytes received for this long -> closed (0 = none)
    std::chrono::milliseconds firstByteTimeout; // 0 = none
    bool keepAlive;
};
struct ConnectionInfo { std::string peer; int64_t sinceMs; uint64_t bytesIn, bytesOut; };
class Connection {                              // one accepted socket; its handler thread owns reads
public:
    const std::string& peer() const;
    int  recvSome(uint8_t* buf, size_t n, std::chrono::milliseconds timeout);  // >0 bytes, 0 timeout, <0 closed/cancelled
    bool sendAll(const uint8_t* buf, size_t n);                                 // 3 s budget; false = give up
    void cancel();                                                               // any thread
};
class TcpListener {
public:
    using Handler = std::function<void(Connection&)>;   // runs on the connection's own thread; return = close
    struct Started { bool ok; int boundPort; std::string error; };              // error: a policy.h sentence
    Started start(Scope scope, int port, ListenerLimits limits, Handler handler,
                  std::function<void(const std::string& notice)> onNotice);
    void stop();          // close the socket, cancel every connection, join the accept and connection threads.
                          // Idempotent; never called from a handler thread.
    std::vector<ConnectionInfo> connections() const;
    int count() const;
    ~TcpListener();       // stop()
};

// send_queue.h: DSP threads push, a connection thread drains
class SendQueue {
public:
    explicit SendQueue(size_t capBytes);
    void push(const uint8_t* data, size_t n);           // never blocks; drops oldest whole chunks beyond cap
    bool popWait(std::vector<uint8_t>& out, std::chrono::milliseconds timeout);
    void close();                                        // wakes popWait
    uint64_t droppedBytes() const;
};

// udp_sender.h
class UdpSender {
public:
    std::string open(const std::string& host, int port, bool allowLan);  // "" or a sentence; resolve <= 5 s
    bool send(const uint8_t* data, size_t n);                            // never blocks (non-blocking socket)
    void close();
};

// bounded_tcp.h, endpoint.h: moved from rtl_tcp_source unchanged (BoundedTcp, TcpError, parseRtlTcpEndpoint),
// plus: RtlTcpEndpoint parseEndpoint(std::string_view text, std::string_view scheme /* "" = none */);
```

Common listener and sender messages (exact). `{port}`, `{host}`, `{max}` and `{n}` are substituted. Telemetry `status` holds one of these:
- Off: "Off."
- Listening locally: "Listening on this computer only ({address})."
- Listening on the network: "Listening for other computers on port {port}. Anyone on your network can connect."
- Sending: "Sending to {host}:{port}."
- Connected (client): "Connected to {host}:{port}."
- `notice` when full: "A program tried to connect, but {max} are already connected."
- `notice` when stalled: "A program stopped reading, so ZeeSDR disconnected it."

### Common keys of the four network owners (all `Tier::Advanced`)

| key | type | values / range | default | notes |
|---|---|---|---|---|
| `enabled` | bool | | false | "Turn on". Listeners bind and senders connect on true. A failure sets it back to false with the sentence in `status`. |
| `port` | int | 1024–65535 (listeners), 1–65535 (destinations) | per owner | rejected while on |
| `allowLan` | bool | | false | "Allow other computers". A change while on rebinds at once and closes existing connections. |
| `status` | string | readOnly | | telemetry |
| `clients` | int | readOnly | | telemetry; the doorbell for `connections` |
| `address` | string | readOnly | | the bound address, e.g. `127.0.0.1:4532`; "" when off |
| `notice` | string | readOnly | | last notice (full, stalled) |

Methods on each of the four: `connections {}` → `{"connections": [{"peer", "sinceMs", "bytesIn", "bytesOut"}]}`; `disconnectAll {}` → `null`.

### Owner `Rigctl Server` (Task 12)

Extra keys:
- `vfo`: enum, `""` "The selected receiver" or each radio instance; default `""`.
- `control`: bool, "Let programs tune and change the mode", default true. It also covers `\start` and `\stop`.
- `recorderControl`: bool, "Let programs start and stop the recorder" (`AOS`/`LOS`), default false.
- Port default 4532.

Limits: 4 connections, idle 300 s, line ≤ 1024 bytes.

### Owner `Rigctl Client` (Task 13)

Extra keys:
- `host`: string, default `127.0.0.1`, parsed by `parseEndpoint`.
- `port`: default 4532.
- `direction`: enum `toRig` "ZeeSDR tunes the radio" / `fromRig` "Follow the radio's frequency"; default `toRig`.
- `vfo`: as in Rigctl Server.
- `pollMs`: int 200–5000, default 500, `visibleWhen` `direction=='fromRig'`.
- `panadapterIfHz`: frequency 0–1e9, default 0 (0 means off).
- Telemetry: `rigHz`.

Messages (exact):
- "Couldn't reach {host}:{port}. Is the radio program (rigctld) running?"
- "Lost the connection to {host}:{port}. Turn it off and on to try again."
- "{host}:{port} answered, but not like a rigctl server."

### Owner `IQ Exporter` (Task 14)

Extra keys:
- `mode`: enum `baseband` "The whole band (raw radio signal, IQ)" / `vfo` "One channel, with its own VFO"; default `baseband`. Rejected while on.
- `vfoSampleRate`: enum, upstream's list; default 1 000 000; `visibleWhen` `mode=='vfo'`.
- `protocol`: enum `tcpServer` "Programs connect to ZeeSDR (TCP)" / `tcpClient` "ZeeSDR connects to a program (TCP)" / `udp` "Send packets (UDP)"; default `tcpServer`.
- `host`: string, default `127.0.0.1`, `visibleWhen` `protocol!='tcpServer'`.
- `port`: default 1234.
- `sampleType`: enum `int8`/`int16`/`int32`/`float32`; default `int16`.
- `packetSize`: enum 8–32768 bytes in powers of two; default 1024.
- Telemetry: `bytesPerSecond`, `droppedBytes`.
- Method: `estimate {}` → `{"bytesPerSecond": n, "text": bandwidthText}`.

Limits: 4 TCP clients; a queue per client of ≤ 1 s and ≤ 8 MiB; disconnect after 5 s without progress.

### Owner `sink.<stream>.Network` (Task 15; sink provider "Network")

Extra keys:
- `protocol`: enum `udp` "Send packets (UDP)" / `tcpServer` "Programs connect to ZeeSDR (TCP)"; default `udp`, as upstream.
- `host`: default `127.0.0.1`, `visibleWhen` `protocol=='udp'`.
- `port`: default 7355.
- `stereo`: bool, default false.
- `sampleRate`: enum, upstream's list; default 48000.

Limits: 4 clients; ≤ 1 s queue.

### SDR++ protocol library (Task 16; `engine/zeesdr/sdrpp_proto/`, namespace `zeesdr::sdrpp`, pure, no ImGui)

```cpp
constexpr uint32_t kMaxInbound = 65536;            // client->server packet size cap (header included)
enum class PacketType : uint32_t { Command, CommandAck, Baseband, BasebandCompressed, Vfo, Fft, Error };
enum class Command : uint32_t { GetUi = 0, UiAction, Start, Stop, SetFrequency, GetSampleRate, SetSampleType,
                                SetCompression, SetSampleRate = 0x80, Disconnect };
enum class ErrorCode : uint8_t { None, InvalidPacket, InvalidCommand, InvalidArgument };
struct Packet { PacketType type; std::vector<uint8_t> payload; };      // payload excludes the 8-byte header
class PacketReader {                                // stream reassembly; feed any chunk sizes
public:
    enum class State { Ok, Fatal };                 // Fatal: size < 8 or > kMaxInbound (stream can't resync)
    State feed(std::span<const uint8_t> bytes, std::vector<Packet>& out);
    bool midPacket() const;                         // header seen, body incomplete (for the 5 s body deadline)
};
struct CommandPacket { Command cmd; std::span<const uint8_t> data; };
std::optional<CommandPacket> asCommand(const Packet& p);              // nullopt: not a command or too short
std::vector<uint8_t> encodeCommand(Command c, std::span<const uint8_t> data);
std::vector<uint8_t> encodeAck(Command c, std::span<const uint8_t> data);
std::vector<uint8_t> encodeError(ErrorCode e);
std::vector<uint8_t> encodeBaseband(std::span<const uint8_t> data, bool compressed);

// smgui_codec.h: wire-compatible with engine/sdrpp/core/src/gui/smgui.cpp (little-endian; ints/floats 4 bytes;
// strings uint16 length + bytes); our decoder checks every length, unlike upstream's loadItem.
enum class ElemType : uint8_t { Step, Bool, Int, Float, String };
enum class Step : uint8_t { FillWidth = 0x00, SameLine, BeginDisabled, EndDisabled, Combo = 0x80, Button, Columns,
    NextColumn, RadioButton, BeginGroup, EndGroup, LeftLabel, SliderInt, SliderFloatWithSteps, InputInt, Checkbox,
    SliderFloat, InputText, Text, TextColored /* ...upstream order, through SetNextItemWidth */ };
struct Elem { ElemType type; Step step{}; bool forceSync{}; bool b{}; int32_t i{}; float f{}; std::string str; };
std::optional<Elem> decodeElem(std::span<const uint8_t> in, size_t& used);
std::optional<std::vector<Elem>> decodeDrawList(std::span<const uint8_t> in);   // <= 4096 elements
std::vector<uint8_t> encodeDrawList(const std::vector<Elem>& list);
class DrawListBuilder { public: void combo(std::string id, int current, const std::vector<std::string>& items);
    void checkbox(std::string id, bool v); void sliderInt(std::string id, int v, int min, int max);
    void inputInt(std::string id, int v); void sliderFloat(std::string id, float v, float min, float max);
    void button(std::string id); void leftLabel(std::string text); void text(std::string text);
    void textColored(float r, float g, float b, float a, std::string text); void fillWidth(); void sameLine();
    void beginDisabled(); void endDisabled(); std::vector<Elem> take(); };
bool validatesLikeUpstream(const std::vector<Elem>& list);     // mirrors SmGui::DrawList::validate

// remote_ui.h
struct RemoteControl { enum Kind { Source, Setting, Action } kind; std::string key; std::string type; nlohmann::json options; };
struct RemoteUi { std::vector<Elem> list; std::map<std::string, RemoteControl> ids; };
RemoteUi buildRemoteUi(const std::vector<std::string>& sources, const std::string& selected, bool running,
                       const nlohmann::json& schema /* zse_get_schema of the selected source */,
                       const std::string& lastError);
struct RemoteChange { enum Kind { SelectSource, SetValue, Invoke } kind; std::string key; nlohmann::json value; };
std::optional<RemoteChange> mapAction(const RemoteUi& ui, const std::string& id, const Elem& value);
```

### `zeesdr-server` command line (Task 17)

```
zeesdr-server [--port <1024-65535>] [--allow-lan] [--config-root <dir>] [--source <name>] [--help]
  default port 5259 (SDR++'s), bind 127.0.0.1; --allow-lan binds 0.0.0.0 after printing the LAN warning
  exit codes: 0 stopped by Ctrl+C/close, 2 bad arguments, 3 port unavailable (sentence printed), 4 engine init failed
```

LAN warning (exact; also the help-pack text `connections.lanWarning`, with "this program" in place of "ZeeSDR server"):
"Other computers on your network will be able to connect to ZeeSDR server and control your radio. There is no password. Only do this on a network you trust, such as your home network. Windows may ask whether to allow ZeeSDR server through the firewall: choose “Private networks” only."

### Scanner additions (Task 3)

- `target` gains the option `list` ("Channels from a list") before `range`. The default stays `range`, so existing configs don't change.
- Methods:
  - `setChannels {"channels": [{"hz", "bandwidthHz"?, "mode"?}]}` → `{"accepted", "rejected"}`. A channel is rejected when it is non-finite, ≤ 0, > 1e12, or has a mode outside WFM, NFM, AM, DSB, USB, LSB, CW and RAW. At most 4096 are kept.
  - `clearLockouts {}` → `null`.
- Hits keep ruling B2: `hitSeq` doorbell and the `hits` method; `index` is the channel index in list mode.
- Start with `list` and no channels is refused: "Choose what to scan first: a bookmark list or a band."

### Renderer ABI 3 (Task 7; C)

```c
#define ZSR_ABI_VERSION 3u
/* ZSR_REQ_SELECT_VFO = 8: payload {"vfo": name}. Sent on press+release within the drag threshold over a VFO that is
 * not the selected one (its chip or passband). Since ABI v3. */
/* zsr_set_bookmarks_json: "hint" (<= 512 bytes, cut at a UTF-8 boundary) is drawn since ABI v3 in a hover card
 * (name, hint, "Tune here" -> ZSR_REQ_TUNE with the bookmark's frequency) after 400 ms over a chip. */
```

### Shell (C#; Tasks 18–19)

```csharp
namespace ZeeSDR.Shell.Connections;
public static class NetworkOwners { public static IReadOnlySet<string> Connections { get; } /* "Rigctl Server","Rigctl Client","IQ Exporter" */
    public static bool IsNetworkSink(string owner); }          // "sink.<stream>.Network"
public static class LanGuard
{
    public const string Key = "allowLan";
    public static bool NeedsConfirmation(SettingDescriptor d, JsonNode? newValue);   // key == allowLan && newValue is true
}
public sealed record ConnectionRow(string Peer, TimeSpan Connected, long BytesIn, long BytesOut);
public sealed class ConnectionToolViewModel   // one per owner in Connections, plus network sinks for status only
{   string Owner; string Title; string Status; string Notice; int Clients; string Address;
    ObservableCollection<ConnectionRow> Connections; IRelayCommand CopyAddressCommand; IAsyncRelayCommand DisconnectAllCommand;
    IReadOnlyList<string> HowToSteps; }       // rigctl server only: help-pack lines per program
public sealed class ConnectionsViewModel { ObservableCollection<ConnectionToolViewModel> Tools; bool IsVisible /* Advanced only */; }
// SectionIds gains Connections = "connections" (DefaultOrder: after Bookmarks, before General).
```

## File Structure

```
Lane N
engine/zeesdr/net/{policy.h,policy.cpp,listener.h,listener.cpp,send_queue.h,udp_sender.h,udp_sender.cpp,
                   bounded_tcp.h,bounded_tcp.cpp,endpoint.h,CMakeLists.txt}                 CREATE/MOVE (T10)
engine/sdrpp/source_modules/rtl_tcp_source/{CMakeLists.txt,src/*.cpp,src/*.h}              MODIFY (T10: includes, link zeesdr_net)
engine/sdrpp/misc_modules/rigctl_server/{CMakeLists.txt,src/main.cpp,src/rigctl_proto.h}    MODIFY/CREATE (T11, T12)
engine/sdrpp/misc_modules/rigctl_client/{CMakeLists.txt,src/main.cpp}                       MODIFY (T13)
engine/sdrpp/misc_modules/iq_exporter/{CMakeLists.txt,src/main.cpp}                         MODIFY (T14)
engine/sdrpp/sink_modules/network_sink/{CMakeLists.txt,src/main.cpp}                        MODIFY (T15)
engine/sdrpp/misc_modules/scanner/src/{main.cpp,scan_logic.h}                               MODIFY (T3)
engine/zeesdr/sdrpp_proto/{packet.h,packet.cpp,smgui_codec.h,smgui_codec.cpp,remote_ui.h,remote_ui.cpp,CMakeLists.txt}  CREATE (T16)
engine/zeesdr/{engine.cpp,engine_vfo.cpp,CMakeLists.txt}  engine/CMakeLists.txt                 MODIFY (T3, T6, T10, T12–T16)
engine/zeesdr/settings/lint.cpp                                                             MODIFY (T12: NetworkOwnersHaveAllowLan)
engine/tests/{CMakeLists.txt,test_engine_init.cpp,support/free_port.h}                      MODIFY/CREATE
engine/tests/{test_net_policy.cpp,test_net_listener.cpp,test_rigctl_proto.cpp,test_rigctl_server.cpp,test_rigctl_client.cpp,
              test_iq_exporter.cpp,test_network_sink.cpp,test_sdrpp_packet.cpp,test_smgui_codec.cpp,test_remote_ui.cpp,
              test_zeesdr_server.cpp,test_receivers.cpp}                                    CREATE
engine/tests/{test_scanner.cpp,test_scan_logic.cpp}                                         MODIFY (T3)
tools/zeesdr-server/{CMakeLists.txt,main.cpp,server_session.h,server_session.cpp,cli.h}     CREATE (T17)
render/include/zeesdr_render.h  render/src/**  render/tests/**                              MODIFY (T7)
app/src/ZeeSDR.Native/Interop/{ZsrApi.cs,NativeVersions.cs}  app/src/ZeeSDR.App/Composition/ShellComposition.cs (RendererAbi)  MODIFY (T7 only)
scripts/package.ps1 installer/zeesdr.iss (new-file lines)  docs/{zeesdr-server.md,module-porting.md,upstream-sync.md}  MODIFY/CREATE (T10–T17)

Lane S
app/src/ZeeSDR.Shell/
   Connections/{NetworkOwners.cs,LanGuard.cs,ConnectionRow.cs} (T18)
   ViewModels/{ConnectionsViewModel.cs,ConnectionToolViewModel.cs} (T18)  ViewModels/{RecorderViewModel.cs (T1),ScannerViewModel.cs (T4),ReceiversViewModel.cs (T8),MainViewModel.cs}
   Recording/** (T1)  Scanning/** (T4)
   Settings/SectionMapper.cs (T4, T8, T18)  Help/{help.en-US.json,HelpKeys.cs}  Engine/IEngineClient.cs (T1)
   Import/SdrppImporter.cs Presets/PresetCatalog.cs (T18: network fields refused)
app/src/ZeeSDR.Native/{Engine/EngineHost.cs (T1),Render/RendererHost.cs (T9)}
app/src/ZeeSDR.App/
   Views/{ConnectionsSection.xaml(.cs),LanWarningDialog.xaml(.cs)} (T19)  Views/{RecordingsSection,ScannerSection,FindStationsDialog,ReceiversBar}.xaml(.cs) (T2, T5, T9)
   Views/SidePanel.xaml(.cs)  Controls/{SettingRow.xaml(.cs),FolderPathControl.xaml(.cs)}  MainWindow.xaml(.cs)
   AutomationIds.cs  SelfTest/SelfTestRunner.cs
app/tests/ZeeSDR.Shell.Tests/{LanGuardTests.cs,ConnectionsViewModelTests.cs,Fakes/FakeEngine.cs, ...3a test files}
app/tests/ZeeSDR.App.Tests/{UiConnectionsTests.cs,UiScannerTests.cs,UiReceiversTests.cs,UiRecorderTests.cs,SelfTestTests.cs}
README.md docs/INSTALL.md docs/superpowers/phase3b-handoff.md docs/superpowers/plans/ROADMAP.md (T20)
```

---

## Run order and lanes

`[engine]`, `[renderer]` and `[tools]` tasks are Lane N; `[shell]` and `[app]` tasks are Lane S. Within a lane, run the tasks in the order of its sequence below.

| # | Lane | Task | Depends on |
|---|---|---|---|
| 1 | S [shell] | Recorder view-model, recordings catalog, engine client v3, `Folder` settings (3a T11; **skippable**) | 3a merged |
| 2 | S [app] | Recorder UI (3a T12; **skippable**) | 1 |
| 3 | N [engine] | Scanner list mode with lockouts | 3a merged |
| 4 | S [shell] | Scanner view-model: list/preset/range targets, hits, FM finder (3a T13; finder **skippable**) | 1; contract of 3 |
| 5 | S [app] | Scanner section with hits table, Find FM stations dialog (3a T14; dialog **skippable**) | 4; M1 for its integration steps |
| 6 | N [engine] | Receivers: selection, enum upkeep, removal rules (3a T15) | 3 |
| 7 | N [renderer] | Renderer ABI 3: chip hover card, select-VFO request | — |
| 8 | S [shell] | Receivers view-model (3a T16) | 1 |
| 9 | S [app] | Receivers UI, click a VFO to select it, chip hover card (3a T17) | 8; M2 |
| 10 | N [engine] | `zeesdr_net`: listener, send queue, UDP sender, policy | — |
| 11 | N [engine] | rigctl protocol: pure parser and formatter, fuzz tests | 10 (policy only) |
| 12 | N [engine] | rigctl server module | 10, 11 (Task 6 later adds its `vfo` enum upkeep) |
| 13 | N [engine] | rigctl client module | 10, 11 |
| 14 | N [engine] | IQ exporter module | 10 |
| 15 | N [engine] | Network audio sink | 10 |
| 16 | N [engine] | SDR++ protocol library: framing, SmGui codec, remote panel; fuzz tests | — |
| 17 | N [tools] | `zeesdr-server.exe` | 10, 16 |
| 18 | S [shell] | Connections: section, LAN guard, status view-models, help pack | 1 (`CallAsync`); M2 for its integration step |
| 19 | S [app] | Connections section UI, LAN warning dialog, rigctl self-test | 18; M3 |
| 20 | S [all] | Docs, handoff, final verification | all; final merge |

Lane N sequence: 3 → 10 → 11 → 12 → 6 → 7 (M2 ready) → 13 → 14 → 15 → 16 → 17 (M3 ready).

Lane S sequence: 1 → 2 → 4 → 5 → 8 → 18 → 9 → 19 → 20.

If Lane S reaches an integration step before its merge point, it does the next task's shell-only steps and returns. If Lane N finishes first, it reviews Lane S's open batch.

Batch points (full suites, local totals recorded):
- Lane N after Tasks 12, 7 and 17;
- Lane S after Tasks 5, 9 and 19.

---

### Task 1: [shell] Recorder view-model, recordings catalog, engine client v3 — 3a Task 11 (skippable)

**Skip check (P2):** skip this task if `app/src/ZeeSDR.Shell/ViewModels/RecorderViewModel.cs`, `app/src/ZeeSDR.Shell/Recording/RecordingsCatalog.cs` and `IEngineClient.CallAsync` exist, and the 3a handoff lists Task 11 done.

**Files, interfaces, steps:** as 3a Task 11, with these amendments:
- `IEngineClient` gains `CallAsync`, `SelectVfoAsync`, `CreateInstanceAsync` and `DeleteInstanceAsync`, if they are not already there.
- The schema fixture is regenerated as `schema-v3.json` from the 3a-merged engine. It now includes `Recorder` and `Scanner`; Task 12+ owners are added at M3 by Task 19.
- `EngineHost.CallRoundTripsAndFetchesLargeResult` runs against the real `Recorder` (it landed in 3a), not only `FakeEngine`.

- [ ] **Step 0:** Run the skip check; record the result in the task's commit message, or in the handoff when skipped.
- [ ] **Steps 1–5:** 3a Task 11, Steps 1–5 (tests named there; filter as there).

### Task 2: [app] Recorder UI — 3a Task 12 (skippable)

**Skip check:** skip if `app/src/ZeeSDR.App/Views/RecordingsSection.xaml` and `Controls/FolderPathControl.xaml` exist, and the self-test includes `record-audio`.

**Amendments:**
- The `record-audio`/`record-close` self-test steps run now (the engine recorder landed in 3a); there is no M2 wait.
- Push is replaced by recording local totals.

- [ ] **Step 0:** Skip check.
- [ ] **Steps 1–5:** 3a Task 12, Steps 1–5.

### Task 3: [engine] Scanner list mode with lockouts

**Files:**
- Modify: `engine/sdrpp/misc_modules/scanner/src/{main.cpp,scan_logic.h}`, `engine/tests/{test_scanner.cpp,test_scan_logic.cpp}`, `docs/upstream-sync.md`

**Interfaces:**
- Consumes: the 3a scanner (range mode, `hits` ring, lockouts, `Engine::tuneVfoExact` via engine tasks, frame gate I5) and the radio's `mode`/`bandwidth` settings, set from an engine task (never from the worker).
- Produces: "Scanner additions" from the Shared contracts.
  - `scan_logic.h` gains a channel-list mode of `ChannelCursor`: `ChannelCursor::fromList(std::vector<Channel>)` with `struct Channel { double hz; std::optional<double> bandwidthHz; std::optional<std::string> mode; }`. It wraps, skips lockouts and unreachable channels, and counts them in `passCompleted()`'s summary.
  - List mode measures the VFO's own level (`meter::vfoSignalInfo`), not the FFT peak.
  - A channel with `mode`/`bandwidthHz` sets them on the scanned radio in the same engine task as the retune, before the tune.

- [ ] **Step 1: Write the failing tests:**
  - Pure:
    - `ScanLogic.ListCursorWrapsSkipsLockoutsAndCountsUnreachable`: 4 channels, one locked out and one outside the band → visits 2 per pass; the summary says 1 unreachable.
    - `ScanLogic.ListCursorEmptyNeverAdvances`.
  - Live (3a's synthetic two-carrier File fixture):
    - `Scanner.ListStopsOnActiveChannel`: channels at centre +50, +100 and +200 kHz → `state` `listening` at +100 kHz within 5 s; a `hits` entry with `index` 1.
    - `Scanner.SkipMovesOnAndLockoutSticks`: `lockout` at +100 kHz → a full pass never stops there; `clearLockouts` → it does.
    - `Scanner.SetChannelsValidates`: NaN, 0, 2e12 and mode `"XYZ"` → `rejected` 4; 5000 valid → `accepted` 4096.
    - `Scanner.SetsModePerChannel`: a channel with `"mode":"AM"` → the radio's `mode` is `AM` while listening there.
    - `Scanner.StartListWithoutChannelsRefused`: exact sentence in `zse_last_error`.
    - `Scanner.ExternalTuneStopsScanWithReason`: `zse_tune_vfo` during a list scan → `state` idle, `notice` == "Scan stopped because the frequency was changed (by you or another program)."
    - `Scanner.DeleteWhileListScanningNoCrash` (`--repeat until-fail:20`).
- [ ] **Step 2: Run** `ctest --test-dir build/all-x64-debug -j 2 -R "ScanLogic|Scanner\."` → FAIL.
- [ ] **Step 3: Implement.** The `target` descriptor's help drops "scanning a list of your bookmarks comes later". The old manual-tune sentence is replaced wherever it appears, including 3a's range-mode test.
- [ ] **Step 4: Run** the filter with `--repeat until-fail:5`, then the whole suite, then `scripts/check-no-imgui.ps1` → PASS.
- [ ] **Step 5: Commit:** `feat(scanner): scan a list of channels, with lockouts and per-channel mode`. **M1** is available.

### Task 4: [shell] Scanner view-model, targets, hits, FM finder — 3a Task 13 (finder skippable)

**Skip check:**
- If `Scanning/FmStationFinder.cs` and its tests exist (3a stretch item 1), skip the finder steps.
- If `ScannerViewModel.cs` exists with list targets, skip the task.

**Amendments to 3a Task 13:**
- Hits come from ruling B2: on each `hitSeq` doorbell, `CallAsync("Scanner","hits",{"sinceSeq": last})`.
  - When `firstSeq > last + 1`, it counts the gap.
  - When `lastSeq < last`, it re-reads from 0.
  - `ScanHit` gains `Index`.
- A list target sends `target=list` and `setChannels` (Task 3's contract). Until M1, `FakeEngine` scripts the list scanner.
- The busy/stop notices are engine text shown verbatim.

- [ ] **Step 0:** Skip check.
- [ ] **Step 1: Write the failing tests:**
  - 3a Task 13's tests, minus the finder ones when skipped.
  - `ScannerViewModel.HitsPolledOnDoorbellWithGapCounted`: the fake ring jumps from 3 to 10 → 7 rows, "some hits were missed" note.
  - `ScannerViewModel.HitsResetWhenSeqRestarts`.
- [ ] **Step 2: Run** `-Filter "FullyQualifiedName~Scan|FullyQualifiedName~FmStationFinder|FullyQualifiedName~BookmarksViewModel"` → FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the filter → PASS; then all Shell tests.
- [ ] **Step 5: Commit:** `feat(shell): scanner view-model with list, preset and range targets and a hits table`

### Task 5: [app] Scanner section with hits table, Find FM stations dialog — 3a Task 14 (dialog skippable)

**Skip check:** skip the dialog steps if `FindStationsDialog.xaml` exists; skip the task if `ScannerSection.xaml` exists with `ScanHits`.

**Amendments:**
- Integration steps (`UiScanner.ListScanStopsOnCarrier`, self-test `scan-list`) need **M1**.
- `UiScanner.HitRowTunesAndBookmarks`: Enter on a hit row tunes there; its bookmark button opens the editor pre-filled.

- [ ] **Step 0:** Skip check.
- [ ] **Steps 1–5:** 3a Task 14, Steps 1–5, plus the test above. Batch point: full app suite; record the self-test duration.

### Task 6: [engine] Receivers — 3a Task 15

**Files:** as 3a Task 15, plus:
- `engine/sdrpp/misc_modules/rigctl_server/src/main.cpp`, if Task 12 has landed in the lane (it has, in the Lane N order);
- `engine/tests/test_receivers.cpp` (create).

**Amendments (P12):**
- `Receivers.EnumsListEveryRadio` also checks `Rigctl Server`/`vfo`.
- `Receivers.RemovingRigctlVfoFallsBackToSelected`: deleting the radio named in rigctl's `vfo` sets it to `""` with a `notice`.
- The feasibility gate result goes in the commit message and the handoff.

- [ ] **Steps 1–5:** 3a Task 15, Steps 1–5, with the two tests above. Batch point after Task 7 (M2 ready).

### Task 7: [renderer] Renderer ABI 3 — chip hover card, select-VFO request

**Files:**
- Modify:
  - `render/include/zeesdr_render.h`;
  - `render/src/abi/render_abi.cpp`;
  - `render/src/core/{host_data.h,host_data.cpp,interaction.h,interaction.cpp,layout.h,layout.cpp}`;
  - `render/src/gpu/{text_layer.cpp,renderer.cpp}`;
  - `render/tests/{test_host_data.cpp,test_interaction.cpp,test_overlays.cpp,test_abi_basics.cpp}`;
  - `render/tests/golden/*`, only the images the commit lists.
- Modify (cross-lane ABI touch, P1):
  - `app/src/ZeeSDR.Native/Interop/ZsrApi.cs` (the constant `ZSR_REQ_SELECT_VFO`);
  - `app/src/ZeeSDR.Native/Interop/NativeVersions.cs` (doc "3");
  - `app/src/ZeeSDR.App/Composition/ShellComposition.cs` (`RendererAbi = 3`);
  - any app test pinning 2.

**Interfaces:**
- Produces: "Renderer ABI 3" of the Shared contracts.
  - The bookmark `hint` is parsed: ≤ 512 bytes, cut at a UTF-8 boundary; a non-string is `ZSR_ERR_PARSE`.
  - The chip card reuses the band hover card's layout and button hit-testing.
  - The app ignores kind 8 until Task 9.

- [ ] **Step 1: Write the failing tests:**
  - `HostData.BookmarkHintParsedAndClipped`.
  - `Interaction.ChipHoverShowsCardWithTuneHere`: the card's button sends `TUNE` with the chip's Hz.
  - `Interaction.ClickOnOtherVfoSendsSelect`:
    - press and release on a non-selected VFO's passband → exactly one `SELECT_VFO` "Radio 2" and no `VFO_OFFSET`;
    - a drag past the threshold → `VFO_OFFSET` only;
    - a click on the selected VFO → nothing.
  - `Overlays.ChipHoverCardGolden` (a new golden).
  - `AbiBasics.VersionIsThree`.
- [ ] **Step 2: Run** `ctest -j 2 -R "HostData|Layout|Interaction|Overlays|AbiBasics"` → FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the render suite → PASS; build the app; `scripts/test-app.ps1 -Filter "FullyQualifiedName~Renderer|FullyQualifiedName~AbiVersion"` → PASS.
- [ ] **Step 5: Commit:** `feat(render): ABI 3 — bookmark hover card with Tune here; click selects a VFO`. Batch point (Lane N). **M2** is available once Task 12 is in.

### Task 8: [shell] Receivers view-model — 3a Task 16

**Amendment (P12):** `ReceiversViewModel` lists radio instances only. Test `ReceiversViewModel.IqExporterVfoNotAReceiver`: `FakeEngine` lists VFOs "Radio" and "IQ Exporter" → one item, and `CanAdd` is true.

- [ ] **Steps 1–5:** 3a Task 16, Steps 1–5, plus the test above.

### Task 9: [app] Receivers UI, click a VFO to select it, chip hover card — 3a Task 17

**Prerequisite:** M2.

**Amendments:**
- `RendererHost` raises `VfoSelectRequested(string)` for kind 8 (Task 7).
- `MainViewModel` sends the matched bookmark's `hint` (the band hint or the bookmark's notes, clipped to 160 bytes, per 3a ruling B3), now that renderer 3 draws it.
- `UiReceivers.ChipHoverCardTunes`: hovering a chip shows the card; "Tune here" tunes.

- [ ] **Steps 1–5:** 3a Task 17, Steps 1–5, plus the test above. Batch point: full app suite; record the self-test duration.

### Task 10: [engine] `zeesdr_net` — listener, send queue, UDP sender, policy

**Files:**
- Create:
  - `engine/zeesdr/net/{policy.h,policy.cpp,listener.h,listener.cpp,send_queue.h,udp_sender.h,udp_sender.cpp,CMakeLists.txt}`;
  - `engine/tests/{test_net_policy.cpp,test_net_listener.cpp,support/free_port.h}`.
- Move (`git mv`): `engine/sdrpp/source_modules/rtl_tcp_source/src/{bounded_tcp.h,bounded_tcp.cpp,endpoint.h}` → `engine/zeesdr/net/`.
- Modify:
  - `engine/sdrpp/source_modules/rtl_tcp_source/{CMakeLists.txt,src/main.cpp,src/rtl_tcp_client.h,src/rtl_tcp_client.cpp}` (include paths; link `zeesdr_net`);
  - `engine/zeesdr/CMakeLists.txt` (`add_subdirectory(net)`);
  - `engine/tests/{CMakeLists.txt,test_rtl_tcp.cpp}` (include path);
  - `docs/module-porting.md` ("Network modules": the Security baseline in short, and the rule that modules use `zeesdr_net`, never `utils/networking.h`).

**Interfaces:**
- Produces: the "Network library" contract and the common messages.
- Implementation rules:
  - The listener's accept loop uses `WSAPoll` with a 200 ms timeout so `stop()` is prompt.
  - Each connection has its own thread, so at most `maxConnections` connection threads exist.
  - Accepted sockets get `SO_SNDTIMEO` 3 s, `TCP_NODELAY` and optional `SO_KEEPALIVE`.
  - Listen sockets get `SO_EXCLUSIVEADDRUSE`, so a second ZeeSDR can't share the port silently.
  - `stop()` cancels each connection: `shutdown`, never `closesocket` under a running read, as in `BoundedTcp`.

- [ ] **Step 1: Write the failing tests:**
  - Pure (`zeesdr_tests`):
    - `NetPolicy.BindAddressFollowsAllowLan`.
    - `NetPolicy.LoopbackHostRules`:
      - `localhost`, `LOCALHOST`, `127.0.0.1`, `127.5.6.7` and `::1` → true;
      - `127.0.0.1.evil.com`, `0.0.0.0`, `192.168.1.2`, `pi.local` and `` → false.
    - `NetPolicy.BroadcastAndMulticastRefused`: `255.255.255.255`, `224.0.0.1` and `ff02::1` → a sentence even with `allowLan`.
    - `NetPolicy.DestinationNeedsAllowLan`: `192.168.1.2` with `allowLan` false → the exact sentence; true → "".
    - `NetPolicy.PortRules`: 1023 refused for listeners, 1 allowed for destinations, 65536 refused.
    - `NetPolicy.BandwidthText`: 2.4e6 × 2 bytes → "about 4.8 MB/s (38 Mbit/s)".
    - `SendQueue.DropsOldestAndCounts`: cap 10, three pushes of 6 → the newest stays and `droppedBytes` 12.
    - `SendQueue.PopWaitWakesOnClose`.
  - Loopback (`zeesdr_tests`; real sockets on 127.0.0.1 with `freePort()`):
    - `NetListener.AcceptsAndEchoes`: a handler that echoes; the bytes round-trip; `connections()` shows the peer.
    - `NetListener.ExtraConnectionsClosed`: max 2; a 3rd connect is closed by the server within 1 s; a notice with the full sentence; `count()` == 2.
    - `NetListener.IdleTimeoutCloses`: idle 300 ms → the client sees EOF within 1 s.
    - `NetListener.FirstByteTimeoutCloses`.
    - `NetListener.PortInUseSentence`: a second listener on the same port → `ok` false and `error` == `portInUseText(port)`.
    - `NetListener.StopWithBlockedHandlersReturnsFast`: 4 handlers blocked in `recvSome` with a 60 s timeout → `stop()` returns within 1 s.
    - `NetListener.ThousandConnectsBounded`: 1000 sequential connect/close cycles → no thread or handle growth (process handle count before and after within ±20).
    - `NetListener.BindsLoopbackOnlyByDefault`: `Scope::ThisComputer` → the bound address is 127.0.0.1.
    - `UdpSender.SendsToLoopback`.
    - `UdpSender.RefusesLanWithoutAllowLan`.
  - `RtlTcp.*` (existing) still pass after the move.
- [ ] **Step 2: Run** `ctest -j 2 -R "NetPolicy|SendQueue|NetListener|UdpSender|RtlTcp"` → FAIL (new) / PASS (moved).
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the filter with `--repeat until-fail:5`, then the whole suite → PASS.
- [ ] **Step 5: Commit:** `feat(net): zeesdr_net — bounded listener, send queue, UDP sender and the localhost-first policy`

### Task 11: [engine] rigctl protocol — pure parser and formatter

**Files:**
- Create: `engine/sdrpp/misc_modules/rigctl_server/src/rigctl_proto.h`, `engine/tests/test_rigctl_proto.cpp` (in `zeesdr_tests`; include dir added as for the scanner)

**Interfaces:**
- Produces (namespace `zeesdr::rigctl`, header-only, no exceptions, no allocation beyond the outputs):

```cpp
constexpr size_t kMaxLine = 1024; constexpr size_t kMaxCompound = 8;
class LineSplitter { public: // feeds bytes, yields complete lines; an over-long line yields Overlong once, then
    enum class Kind { Line, Overlong }; // is discarded up to its '\n'. '\r' before '\n' is dropped; NUL ends nothing.
    void feed(std::span<const uint8_t> in, std::vector<std::pair<Kind, std::string>>& out); };
enum class Op { SetFreq, GetFreq, SetMode, GetMode, SetVfo, GetVfo, ChkVfo, GetSplit /* s */, SetSplit /* S */,
                RecorderStart, RecorderStop, Quit, Start, Stop, DumpState, GetPowerstat, ModeQuery, Invalid };
struct Request { Op op; double hz = 0; std::string mode; int bandwidth = 0; std::string vfo; };
std::vector<Request> parseLine(std::string_view line);   // compound "fm" -> two requests; > kMaxCompound -> {Invalid}
std::string_view modeToRig(std::string_view zeesdrMode);  // NFM->"FM", WFM->"WFM", AM, DSB, USB, CW, LSB, RAW
std::optional<std::string> modeFromRig(std::string_view rigMode);
std::string reply(Op op, /* values for gets */ double hz, std::string_view mode, int bandwidth, int status);
std::string_view dumpState();                             // upstream's text, byte for byte
// client side (Task 13)
std::optional<double> parseFreqReply(std::string_view line);   // digits[.digits], finite, 0 < hz <= 1e12
std::optional<int> parseReport(std::string_view line);         // "RPRT <int>"
```

- Number rules:
  - `F` accepts a decimal number with an optional fraction (`14074000`, `14074000.000000`), parsed with `std::from_chars`, finite, 0 < hz ≤ 1e12, otherwise `Invalid`.
  - `M <mode> <bw>`: `bw` is an integer in −1–1 000 000, where −1 and 0 mean "keep".
  - Upstream's bandwidth character check is kept.
- Response bytes equal upstream's for every op. The tests pin them from `engine/sdrpp/misc_modules/rigctl_server/src/main.cpp`.

- [ ] **Step 1: Write the failing tests:**
  - `RigctlProto.ParsesUpstreamCommandSet`: every short and long form, with and without arguments.
  - `RigctlProto.CompoundExpands` (`fm` → GetFreq, GetMode), and `RigctlProto.CompoundOverLimitInvalid` (9 letters).
  - `RigctlProto.ExtremeNumbersRefused`: `F 1e400`, `F nan`, `F inf`, `F -5`, `F 0`, `F 1e13`, `F 12abc`, `M FM 99999999999` and `M FM 1.5` → `Invalid`.
  - `RigctlProto.OverlongLineDiscarded`: 5000 bytes then `\nf\n` → Overlong, then the line `f`.
  - `RigctlProto.CrLfAndSpaces`: `"  F   145800000 \r\n"` → SetFreq 145 800 000.
  - `RigctlProto.RepliesMatchUpstreamBytes`: get_freq `"145800000\n"`, get_mode `"FM\n12500\n"`, `RPRT 0`/`RPRT 1`, `\dump_state` (the full text compared to a fixture copied from upstream), `\get_powerstat` `"1\n"`, mode query `"FM WFM AM DSB USB CW LSB RAW\n"`.
  - `RigctlProto.ModeMapping`.
  - `RigctlReply.ParsesFreqAndReport`.
  - `RigctlProto.FuzzNeverCrashes`: 200 000 inputs (random bytes up to 2 KiB; mutations of valid lines; NUL, 0xFF and UTF-16 pairs) through `LineSplitter` and `parseLine`. No crash; every returned line ≤ `kMaxLine`; no request with a non-finite `hz`.
  - `RigctlReply.FuzzNeverCrashes`: 100 000 inputs through `parseFreqReply` and `parseReport`.
- [ ] **Step 2: Run** `ctest -j 2 -R "RigctlProto|RigctlReply"` → FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** → PASS.
- [ ] **Step 5: Commit:** `feat(rigctl): a pure rigctl parser and formatter, fuzz-tested`

### Task 12: [engine] rigctl server module

**Files:**
- Modify:
  - `engine/sdrpp/misc_modules/rigctl_server/{CMakeLists.txt,src/main.cpp}`: in place, with `// ZeeSDR:` markers; ImGui, `net::`, `gui::waterfall`, `tuner::` and modCom go;
  - `engine/CMakeLists.txt`: `OPT_BUILD_RIGCTL_SERVER` ON, `zeesdr_module(rigctl_server)`;
  - `engine/zeesdr/engine.cpp`: `kDefaultModules` += `rigctl_server.dll`; `kBundledModules` += `{"rigctl_server.dll", "rigctl_server", "Rigctl Server"}`;
  - `engine/zeesdr/settings/lint.cpp`: `NetworkOwnersHaveAllowLan`;
  - `engine/tests/{CMakeLists.txt,test_engine_init.cpp,test_lint.cpp}`;
  - `scripts/package.ps1` (required-file list);
  - `docs/upstream-sync.md`.
- Create: `engine/tests/test_rigctl_server.cpp` (in `zeesdr_module_tests`).

**Interfaces:**
- Consumes:
  - Task 10 (`TcpListener`, policy) and Task 11 (`rigctl_proto.h`);
  - `postEngineTask`/`cancelEngineTasks`;
  - `Engine::tuneVfo`, `startSource`, `stopSource`;
  - `settings().set` on the radio (`mode`, `bandwidth`), and for `Recorder` `start`/`stop` the same registry path `zse_invoke_action` uses (read `engine/zeesdr/abi/engine_abi.cpp`), all inside the task;
  - `methods()` for `connections`/`disconnectAll`.
- Produces: owner `Rigctl Server` as in the Shared contracts.
- Upstream's config keys `host` and `recorder` are dropped on load. `port` is kept when valid (≥ 1024), otherwise 4532.
- Each connection's handler loop:
  1. `recvSome` with a 1 s timeout, until the idle limit or stop;
  2. `LineSplitter`, then `parseLine`;
  3. per request: post an engine task that computes the reply, then wait on a cv with `stop || done`, 2 s deadline (`RPRT 1` on timeout);
  4. `sendAll` the reply.
- `q`/`\quit` closes the connection.
- The destructor follows the hard rule: `listener.stop()` joins every connection thread, then `methods().unregisterOwner`, then `cancelEngineTasks` once more.

- [ ] **Step 1: Write the failing tests** (TCP client in the test; File source; `port` from `freePort()`; each test restores `enabled`, `port` and `allowLan`):
  - `RigctlServer.SchemaAdvancedWithHelp`, `Lint.NetworkOwnersHaveAllowLan`, `ModuleSchemas.*` includes it.
  - `RigctlServer.OffByDefaultBindsNothing`: fresh config → `enabled` false; connecting to 4532 and to the test port is refused.
  - `RigctlServer.ListensOnLoopback`: `enabled` true → `address` == `127.0.0.1:<port>`; `status` == "Listening on this computer only (127.0.0.1:<port>)."
  - `RigctlServer.SetAndGetFreq`:
    - `F 101100000\n` → `RPRT 0\n`; `zse_list_vfos` shows Radio at 101.1 MHz;
    - `f\n` → `101100000\n`.
  - `RigctlServer.SetAndGetMode`: `M USB 2400\n` → `RPRT 0`; the radio's `mode` == `USB`; `m\n` → `USB\n2400\n`.
  - `RigctlServer.ControlOffIgnoresSets`: `control` false → `F …` answers `RPRT 0` and the frequency is unchanged (upstream semantics); `\start` does nothing.
  - `RigctlServer.RecorderControlOffByDefault`: `AOS` → recorder not recording. With `recorderControl` on → recording; `LOS` → stopped. The test restores the recorder.
  - `RigctlServer.DumpStateMatchesUpstream`.
  - `RigctlServer.TwoClientsSerialised`: two clients alternate 50 `F` commands each → both get 50 `RPRT 0`; the final frequency is the last command sent.
  - `RigctlServer.FifthConnectionClosed`: 4 open, the 5th is closed by the server; `notice` is the full sentence; `clients` telemetry 4.
  - `RigctlServer.GarbageThenValidCommand`: 64 KiB of random bytes, then `\nf\n` on the same connection → the last reply is a frequency line; the process is alive; `clients` ≤ 4.
  - `RigctlServer.PortInUseSetsStatusAndTurnsOff`: a test socket holds the port → `enabled` true is followed by telemetry `status` == `portInUseText` and `enabled` false.
  - `RigctlServer.AllowLanOffRebindsAndDropsConnections`: on with `allowLan` (address `0.0.0.0:<p>`), one client connected → `allowLan` false → the client sees EOF within 1 s; `address` is `127.0.0.1:<p>`.
  - `RigctlServer.ConnectionsMethodListsPeers` (`zse_call` → one entry with a `127.0.0.1:` peer).
  - `RigctlServer.DeleteWhileClientsPostingNoCrash` (`--repeat until-fail:20`): 3 clients flood `F`; `zse_delete_instance` → returns within 2 s, no crash; recreated by the test.
  - `RigctlServer.SettingsPersist`: `port` and `control` survive a config reload; `enabled` persists as the user left it.
- [ ] **Step 2: Run** `ctest -j 2 -R "RigctlServer|Lint|ModuleSchemas|EngineInit"` → FAIL.
- [ ] **Step 3: Implement** per `docs/module-porting.md`.
- [ ] **Step 4: Run** the filter with `--repeat until-fail:5`, then the whole suite, then `check-no-imgui.ps1` → PASS. Batch point (Lane N).
- [ ] **Step 5: Commit:** `feat(rigctl): rigctl server on descriptors — localhost by default, bounded, upstream-compatible replies`

### Task 13: [engine] rigctl client module

**Files:**
- Modify:
  - `engine/sdrpp/misc_modules/rigctl_client/{CMakeLists.txt,src/main.cpp}` (upstream's `net::rigctl::Client` is replaced by `BoundedTcp` + `rigctl_proto.h`; include dir from `rigctl_server/src`);
  - `engine/CMakeLists.txt` (`OPT_BUILD_RIGCTL_CLIENT`);
  - `engine/zeesdr/engine.cpp` (`kDefaultModules`, `kBundledModules` `{"rigctl_client.dll","rigctl_client","Rigctl Client"}`);
  - `engine/tests/{CMakeLists.txt,test_engine_init.cpp}`, `scripts/package.ps1`, `docs/upstream-sync.md`.
- Create: `engine/tests/test_rigctl_client.cpp`.

**Interfaces:**
- Consumes:
  - Tasks 10–11;
  - `sigpath::sourceManager.onRetune` and the VFO registry change signal (toRig);
  - `sigpath::sourceManager.setPanadapterIF` (only when `panadapterIfHz` > 0);
  - engine tasks for tuning (fromRig).
- Produces: owner `Rigctl Client` as in the Shared contracts.
- Threading:
  - one worker thread while enabled: it connects, then loops on a cv with a stop flag;
  - toRig: retune events set an atomic target; the worker sends `F` for the latest target, coalescing bursts, and waits for `RPRT`;
  - fromRig: the worker polls `f`; when the rig's Hz differs from the VFO by > 1 Hz, it posts a tune task and marks it "ours", so the change event it causes is not sent back.
- A non-loopback `host` without `allowLan` is refused at enable with the policy sentence.

- [ ] **Step 1: Write the failing tests** (a fake rigctld in the test on `freePort()`, built on `TcpListener` and `rigctl_proto.h`, which records the commands it receives):
  - `RigctlClient.OffByDefaultConnectsNothing`.
  - `RigctlClient.ToRigSendsEachUserTuneOnce`: `zse_tune_vfo` to 3 frequencies 200 ms apart → the fake sees exactly 3 `F` commands with those Hz.
  - `RigctlClient.ToRigCoalescesBursts`: 50 tunes in 100 ms → ≤ 5 `F` commands; the last is the final Hz.
  - `RigctlClient.FollowModeTunesVfo`: the fake reports 145.8 MHz → the VFO reaches it within 2 s; `rigHz` telemetry 145 800 000.
  - `RigctlClient.FollowModeNoEchoLoop`: in `fromRig`, the fake changes its Hz twice → no `F` command is ever received.
  - `RigctlClient.UnreachableSentence`: no server on the port → `enabled` false; `status` == the exact sentence within 6 s.
  - `RigctlClient.NotRigctlSentence`: the fake answers `f` with `HTTP/1.1 400` → that sentence.
  - `RigctlClient.LostConnectionSentence`: the fake closes → that sentence; `enabled` false.
  - `RigctlClient.NonLoopbackRefusedWithoutAllowLan` (`host` `192.0.2.1`).
  - `RigctlClient.PanadapterIfOnlyWhenSet`: 0 → `setPanadapterIF` is never called (checked through a `ZEESDR_TESTING` hook).
  - `RigctlClient.TalksToOurServer` (interop): our `Rigctl Server` on one port; the client in `toRig` against it → a tune is visible in the server's `connections` byte counters, and both report OK.
  - `RigctlClient.DeleteWhileConnectedNoCrash` (`--repeat until-fail:20`).
- [ ] **Step 2: Run** `ctest -j 2 -R "RigctlClient|EngineInit"` → FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the filter with `--repeat until-fail:5`, then the whole suite and `check-no-imgui.ps1` → PASS.
- [ ] **Step 5: Commit:** `feat(rigctl): rigctl client — tune the radio from ZeeSDR or follow it, with bounded waits`

### Task 14: [engine] IQ exporter module

**Files:**
- Modify: `engine/sdrpp/misc_modules/iq_exporter/{CMakeLists.txt,src/main.cpp}`, `engine/CMakeLists.txt` (`OPT_BUILD_IQ_EXPORTER`), `engine/zeesdr/engine.cpp` (`{"iq_exporter.dll","iq_exporter","IQ Exporter"}`), `engine/tests/{CMakeLists.txt,test_engine_init.cpp}`, `scripts/package.ps1`, `docs/upstream-sync.md`
- Create: `engine/tests/test_iq_exporter.cpp`

**Interfaces:**
- Consumes: Task 10, plus upstream's DSP path:
  - baseband: `sigpath::iqFrontEnd.bindIQStream`;
  - VFO mode: `iqFrontEnd.addVFO`;
  - its reshaper and sample-type conversion.
- Produces: owner `IQ Exporter` as in the Shared contracts.
- The DSP handler converts each packet once and pushes it to every client's `SendQueue`, or `UdpSender::send`s it. It never blocks.
- In TCP-server mode, each connection thread drains its queue with `sendAll`. No progress for 5 s → disconnect with the stalled notice. Bytes the client sends are read and discarded.
- `bytesPerSecond` = effective rate × 2 × sample size, refreshed on rate changes. The `estimate` method returns it with `bandwidthText`.

- [ ] **Step 1: Write the failing tests** (File source fixture at 1.024 MS/s):
  - `IqExporter.OffByDefaultBindsNothing`.
  - `IqExporter.BasebandInt16Stream`: TCP client reads 1 s → byte count ≈ rate × 4 (±15 %); the samples decode to the fixture's carrier, checked by a Goertzel at +100 kHz.
  - `IqExporter.SampleTypesAndPacketSize`: float32, int8 and packet 512 → the reads come in multiples of 512 and the decoded values are in range.
  - `IqExporter.VfoModeAddsAndRemovesVfo`: `mode` vfo → a VFO "IQ Exporter" in `zse_list_vfos` at `vfoSampleRate`; off → gone.
  - `IqExporter.UdpToLoopback`: a UDP socket in the test receives datagrams of `packetSize`.
  - `IqExporter.NonLoopbackDestinationRefusedWithoutAllowLan` (tcpClient and udp).
  - `IqExporter.TcpClientModeConnectsOut`: a test listener receives the stream.
  - `IqExporter.SlowClientDoesNotStallDsp`: one client never reads → the FFT ring keeps advancing at the configured rate (frame count over 3 s within 10 %); `droppedBytes` > 0; a second, reading client still gets ≥ 85 % of the expected bytes.
  - `IqExporter.StalledClientDisconnected`: the non-reading client sees EOF within 7 s; `notice` == the stalled sentence.
  - `IqExporter.EstimateMatchesRate`: `estimate` → `bytesPerSecond` == 1 024 000 × 2 × 2.
  - `IqExporter.DeleteWhileStreamingNoCrash` (`--repeat until-fail:20`).
- [ ] **Step 2: Run** `ctest -j 2 -R "IqExporter|EngineInit"` → FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the filter with `--repeat until-fail:5`, then the whole suite → PASS.
- [ ] **Step 5: Commit:** `feat(iq-exporter): send the raw radio signal over TCP or UDP, localhost by default, never stalling the DSP`

### Task 15: [engine] Network audio sink

**Files:**
- Modify: `engine/sdrpp/sink_modules/network_sink/{CMakeLists.txt,src/main.cpp}`, `engine/CMakeLists.txt` (`OPT_BUILD_NETWORK_SINK`), `engine/zeesdr/engine.cpp` (`{"network_sink.dll","network_sink","Network Sink"}`), `engine/tests/{CMakeLists.txt,test_engine_init.cpp}`, `scripts/package.ps1`, `docs/upstream-sync.md`
- Create: `engine/tests/test_network_sink.cpp`

**Interfaces:**
- Consumes: Task 10, upstream's packer and stereo-to-mono path, and `SinkManager` provider registration as `"Network"`.
- Produces: owner `sink.<stream>.Network` as in the Shared contracts.
- The provider shows up in every stream's `stream.<name>.sink` options through `core_settings::setSinkProviders`; there is no core change.
- The sink is created when a stream selects "Network". Its handler pushes PCM to each client's queue or to UDP, and never blocks.

- [ ] **Step 1: Write the failing tests:**
  - `NetworkSink.ProviderListedInStreamSinkOptions` (`stream.Radio.sink` options include `Network`).
  - `NetworkSink.OffByDefaultSendsNothing`: select "Network", don't enable → a UDP socket on 7355's test substitute receives nothing in 1 s.
  - `NetworkSink.UdpMonoPcm`: enable, UDP to loopback → datagrams of int16 at 48 kHz; Goertzel finds the 1 kHz tone demodulated from the fixture.
  - `NetworkSink.TcpStereo`: tcpServer + stereo → interleaved frames; both channels carry the tone.
  - `NetworkSink.NonLoopbackDestinationRefusedWithoutAllowLan`.
  - `NetworkSink.StalledClientDoesNotStallAudio`: a non-reading TCP client → the Capture provider on a second radio keeps receiving at rate (±10 %) for 3 s; the client is dropped within 7 s.
  - `NetworkSink.SwitchBackToAudioStopsSending`: reselecting "Audio" → the UDP receiver stops getting data within 1 s.
  - `NetworkSink.SchemaAdvancedWithHelp`; `Lint.NetworkOwnersHaveAllowLan` covers it.
- [ ] **Step 2: Run** `ctest -j 2 -R "NetworkSink|Lint|EngineInit"` → FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the filter, then the whole suite and `check-no-imgui.ps1` → PASS.
- [ ] **Step 5: Commit:** `feat(network-sink): send a receiver's sound over UDP or TCP to another program`

### Task 16: [engine] SDR++ protocol library — framing, SmGui codec, remote panel

**Files:**
- Create:
  - `engine/zeesdr/sdrpp_proto/{packet.h,packet.cpp,smgui_codec.h,smgui_codec.cpp,remote_ui.h,remote_ui.cpp,CMakeLists.txt}` (STATIC `zeesdr_sdrpp_proto`, pure, depends on `json.hpp` only);
  - `engine/tests/{test_sdrpp_packet.cpp,test_smgui_codec.cpp,test_remote_ui.cpp}` (in `zeesdr_tests`);
  - `engine/tests/fixtures/sdrpp/*.bin`: draw lists recorded from upstream's encoder, generated once by a test helper that links upstream `smgui.cpp`'s pure `storeItem` logic copied into the test (no ImGui); documented in the test file.
- Modify: `engine/zeesdr/CMakeLists.txt`, `engine/tests/CMakeLists.txt`, `scripts/check-no-imgui.ps1` (only if it must exclude the fixture helper)

**Interfaces:**
- Produces: the "SDR++ protocol library" contract and P9's mapping.
- Rules:
  - `PacketReader` keeps a ≤ 64 KiB buffer and never allocates from the claimed size before checking it.
  - `decodeElem` checks the byte count of every field before reading it.
  - A combo's current index must be within its items for `mapAction`, a slider value within min/max, and an int within the descriptor's min/max (clamped values are refused, not clamped).

- [ ] **Step 1: Write the failing tests:**
  - `SdrppPacket.RoundTripsEveryCommand`.
  - `SdrppPacket.ReassemblesSplitChunks`: one packet fed 1 byte at a time, and three packets in one chunk.
  - `SdrppPacket.OversizeHeaderIsFatal`: size 0, 7, 65 537 and 0xFFFFFFFF → `Fatal`.
  - `SdrppPacket.ShortCommandRejected`.
  - `SmGuiCodec.MatchesUpstreamBytes`: our `DrawListBuilder` output for combo, checkbox, sliders, button, left label, text and colored text equals the upstream fixtures byte for byte.
  - `SmGuiCodec.DecodesUpstreamFixtures`.
  - `SmGuiCodec.TruncatedStringRejected`: a length of 300 with 10 bytes left → nullopt.
  - `SmGuiCodec.ElementCap` (4097 elements → nullopt).
  - `SmGuiCodec.BuiltListsValidateLikeUpstream`.
  - `RemoteUi.RtlSdrSchemaBecomesWidgets`: the real RTL-SDR schema fixture (`app/tests/ZeeSDR.Shell.Tests/Fixtures/schema-v3.json`'s RTL-SDR owner, copied into `engine/tests/fixtures`) → the source combo first; an enum → Combo with its labels; a bool → Checkbox; readOnly → Text; disabled while running.
  - `RemoteUi.NeverOffersPathsOrHosts`: a schema with string, file, folder, color and frequency settings → none of them in `list` or `ids`.
  - `RemoteUi.HiddenSettingsOmitted` (`visible` false).
  - `RemoteUi.ActionOnUnlistedIdRefused`.
  - `RemoteUi.WrongElemTypeRefused`: a Float for a Checkbox.
  - `RemoteUi.OutOfRangeRefused`: a combo index of 99; a slider above max.
  - `RemoteUi.MapsSourceSelectSetAndInvoke`.
  - `SdrppPacket.FuzzNeverCrashes`: 200 000 random and mutated byte streams fed in random chunk sizes. No crash; every emitted packet's payload ≤ 65 528; `Fatal` is sticky.
  - `SmGuiCodec.FuzzDecodeNeverCrashes`: 200 000 inputs.
  - `RemoteUi.FuzzActionsNeverCrash`: 100 000 random (id, Elem) pairs against a built UI → each is mapped or refused, with no exception.
- [ ] **Step 2: Run** `ctest -j 2 -R "SdrppPacket|SmGuiCodec|RemoteUi"` → FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** → PASS; `check-no-imgui.ps1` → exit 0.
- [ ] **Step 5: Commit:** `feat(server): SDR++ server protocol — strict packet reader, SmGui codec and a remote panel from descriptors`

### Task 17: [tools] `zeesdr-server.exe`

**Files:**
- Create:
  - `tools/zeesdr-server/{CMakeLists.txt,main.cpp,cli.h,server_session.h,server_session.cpp}`;
  - `engine/tests/test_zeesdr_server.cpp` (new executable `zeesdr_server_tests`, which runs the server as a child process, like `zeesdr_cli_tests`; `cli.h` is pure and also tested in `zeesdr_tests`);
  - `docs/zeesdr-server.md`.
- Modify: `engine/CMakeLists.txt` (`add_subdirectory(../tools/zeesdr-server …)`), `engine/tests/CMakeLists.txt`, `scripts/package.ps1` and `installer/zeesdr.iss` (copy `zeesdr-server.exe` and add it to the required-file list)

**Interfaces:**
- Consumes:
  - Tasks 10 and 16;
  - the C ABI (`zse_init`, `zse_list_sources`, `zse_select_source`, `zse_start`, `zse_stop`, `zse_tune`, `zse_get_schema`, `zse_set_value`, `zse_invoke_action`, `zse_set_event_callback` for `ZSE_EVT_SAMPLE_RATE_CHANGED`, `ZSE_EVT_SCHEMA_CHANGED` and `ZSE_EVT_DEVICE_LOST`);
  - `sigpath::iqFrontEnd.bindIQStream` + `dsp::compression::SampleStreamCompressor` + zstd, as upstream.
- Produces: the CLI contract; `ParsedArgs parseArgs(int, wchar_t**)` in `cli.h`.
- Session (one at a time; `TcpListener` with max 1 and `firstByteTimeout` 10 s). A second connection is sent `COMMAND_DISCONNECT` and closed, as upstream.
  - **On connect:** stop the source, set I16 with compression off (as upstream), send `SET_SAMPLERATE` with the effective rate.
  - **Commands:**
    - `GET_UI` → ack with the draw list;
    - `UI_ACTION` → `mapAction`, then the C ABI, then (if requested) the new draw list;
    - `START`/`STOP`;
    - `SET_FREQUENCY` (8 bytes, a finite double in (0, 1e12]) → `zse_tune` + ack;
    - `SET_SAMPLE_TYPE` (0–2);
    - `SET_COMPRESSION` (0/1);
    - anything else → `ERROR_INVALID_COMMAND`.
  - **Error budget:** a malformed command → an ERROR packet; more than 16 errors in 10 s → disconnect.
  - **Deadlines:** a body not complete within 5 s of its header → disconnect.
  - **Baseband:** goes through a `SendQueue` (2 s and ≤ 32 MiB); no progress for 5 s → disconnect.
  - **Disconnect:** stop the source.
  - **Device lost:** stop and send a fresh draw list whose error line says "The radio was unplugged or stopped answering."
- Ctrl+C or console close: `SetConsoleCtrlHandler`, then stop the listener, stop the source, `zse_shutdown`; exit 0 within 5 s.

- [ ] **Step 1: Write the failing tests:**
  - Pure:
    - `ServerCli.Defaults` (port 5259, loopback, config root under `%LOCALAPPDATA%`, injected env);
    - `ServerCli.LanNeedsFlag`;
    - `ServerCli.BadPortExit2`;
    - `ServerCli.UnknownFlagExit2`.
  - Child process (File source config written by the test into a temp config root; `--port freePort()`; the test client uses `zeesdr_sdrpp_proto` and mimics `sdrpp_server_client.cpp`'s sequence):
    - `ZeeSdrServer.HandshakeLikeSdrppClient`: connect → `SET_SAMPLERATE` arrives first; `GET_UI` → an ack whose draw list decodes, validates and starts with the source combo.
    - `ZeeSdrServer.StartStreamsBaseband`: `START` → BASEBAND packets; decompressing with upstream's `SampleStreamCompressor` format (header: compression type, sample type, scaler) gives the fixture's carrier (Goertzel). With `SET_COMPRESSION 1` → BASEBAND_COMPRESSED packets that zstd-decompress to the same.
    - `ZeeSdrServer.SetFrequencyAcked` (ack within 2 s).
    - `ZeeSdrServer.UiActionChangesSetting` (a File source bool toggled through `UI_ACTION` → reflected in the next draw list).
    - `ZeeSdrServer.SecondClientGetsDisconnect`.
    - `ZeeSdrServer.SilentClientDroppedAfter10s` (connect and send nothing → EOF within 12 s).
    - `ZeeSdrServer.GarbageThenValidSession`: random bytes until the server closes; reconnect → a normal handshake. Then a valid session with 50 malformed commands spread over 10 s → ERROR packets, still connected; 17 in 10 s → disconnected.
    - `ZeeSdrServer.OversizePacketDisconnects`.
    - `ZeeSdrServer.SlowClientDropsNotStalls`: a client that stops reading after `START` is disconnected within 8 s; the server accepts a new client afterwards.
    - `ZeeSdrServer.SourceLostTellsClientAndKeepsListening`: through a `ZEESDR_TESTING` command-line hook `--test-lose-source-after-ms`.
    - `ZeeSdrServer.CtrlCWithClientExitsWithin5s`: `GenerateConsoleCtrlEvent` on a child in its own process group → exit code 0 within 5 s.
    - `ZeeSdrServer.LoopbackOnlyByDefault`: the server's log line says `127.0.0.1:<port>`; with `--allow-lan` the warning text is printed verbatim.
    - `ZeeSdrServer.OnlySourceInstancesEnabled`: after start, the config has `Radio` and `Recorder` disabled.
- [ ] **Step 2: Run** `ctest -j 2 -R "ServerCli|ZeeSdrServer"` → FAIL.
- [ ] **Step 3: Implement.** `docs/zeesdr-server.md` covers:
  - how to run it, and how to connect from SDR++ (Source → SDR++ Server, host and port);
  - the LAN warning, and the firewall "Private networks only" advice;
  - that the app and the server can't use one RTL-SDR at once;
  - the exit codes.
- [ ] **Step 4: Run** the filter with `--repeat until-fail:3`, then the whole suite (Debug and Release), then `scripts/package.ps1 -Version 0.3.0-dev -NoInstaller` → `zeesdr-server.exe` and the four new module DLLs are in the stage folder, and its self-test passes. Batch point (Lane N); record the totals.
- [ ] **Step 5: Commit:** `feat(server): zeesdr-server — a stock SDR++ client connects; localhost unless --allow-lan`. **M3** is available.

### Task 18: [shell] Connections — section, LAN guard, status view-models, help pack

**Files:**
- Create:
  - `app/src/ZeeSDR.Shell/Connections/{NetworkOwners.cs,LanGuard.cs,ConnectionRow.cs}`;
  - `app/src/ZeeSDR.Shell/ViewModels/{ConnectionsViewModel.cs,ConnectionToolViewModel.cs}`;
  - `app/tests/ZeeSDR.Shell.Tests/{LanGuardTests.cs,ConnectionsViewModelTests.cs}`.
- Modify:
  - `app/src/ZeeSDR.Shell/Settings/SectionMapper.cs` (`SectionIds.Connections`; the three owners map there; `sink.*.Network` stays in Audio);
  - `app/src/ZeeSDR.Shell/ViewModels/{MainViewModel.cs,SettingsPanelViewModel.cs}`: the set path asks `LanGuard`, through an injectable `IConfirmService.ConfirmLanAsync(string toolTitle, int port)`. False sends nothing and re-reads the value, so the toggle snaps back.
  - `app/src/ZeeSDR.Shell/Import/SdrppImporter.cs`, `Presets/PresetCatalog.cs`: never map `enabled`/`allowLan`/`host`/`port` of the network owners. SDR++'s `rigctl_server_config.json` and friends are not imported.
  - `app/src/ZeeSDR.Shell/Help/{help.en-US.json,HelpKeys.cs}`;
  - `app/tests/ZeeSDR.Shell.Tests/{SectionMapperTests.cs,SdrppImporterTests.cs,PresetCatalogTests.cs,Fakes/FakeEngine.cs,HelpPackTests.cs}`.

**Interfaces:**
- Consumes: Task 1 (`CallAsync`); the owner contracts above (`FakeEngine` until M2/M3).
- Produces:
  - the Shell contract;
  - help keys:
    - `connections.title`, `connections.intro`;
    - `connections.lanWarningTitle`, `connections.lanWarning` (exact text, from the Shared contracts), `connections.lanWarningConfirm` ("Allow other computers"), `connections.lanWarningCancel` ("Keep it on this computer");
    - `connections.copyAddress`, `connections.noPrograms` ("No programs connected."), `connections.disconnectAll`;
    - `connections.rigctlHowToWsjtxSteps`, `connections.rigctlHowToGpredictSteps`, `connections.rigctlHowToFldigiSteps` (lines entries, e.g. "In WSJT-X: File → Settings → Radio. Rig: Hamlib NET rigctl. Network Server: 127.0.0.1:4532. Click Test CAT.");
    - `connections.bandwidth` ("This needs {text}.").
- Status rows refresh on each `clients` doorbell (`connections` call) and each `status`/`notice` telemetry. The view-model polls nothing on a timer.

- [ ] **Step 1: Write the failing tests:**
  - `LanGuard.ConfirmsOnlyTurningOn`: `allowLan` true → needs confirmation; false → no; another key → no; any owner.
  - `SettingsPanel.LanCancelSendsNothing`: confirm returns false → `FakeEngine` saw no `SetValue`; the row shows false.
  - `SettingsPanel.LanConfirmSendsTrue`.
  - `SectionMapper.NetworkOwnersInConnections` and `SectionMapper.NetworkSinkStaysInAudio`.
  - `ConnectionsViewModel.HiddenInSimple`.
  - `ConnectionsViewModel.RowsFollowDoorbell`: `clients` 0 → 2 → `connections` called once; 2 rows with peer and duration.
  - `ConnectionsViewModel.StatusAndNoticeVerbatim`.
  - `ConnectionsViewModel.CopyAddressCopiesBoundAddress` (through an `IClipboard` fake).
  - `ConnectionsViewModel.RigctlHasHowToSteps`.
  - `ConnectionsViewModel.LoadingSendsNothing`.
  - `SdrppImporter.NeverImportsNetworkSettings` (fixture `rigctl_server_config.json`, `iq_exporter_config.json`, `network_sink` streams → no setting in the plan).
  - `PresetCatalog.NetworkFieldsRefused`.
  - `HelpPack.ConnectionsKeysPresent`.
  - `HelpCoverage.EveryRowSettingHasFullHelp` with `schema-v3.json` extended by the four owners (fixture regenerated after M3; until then a hand-written fragment checked against Task 12's descriptors at M2).
- [ ] **Step 2: Run** `-Filter "FullyQualifiedName~LanGuard|FullyQualifiedName~Connections|FullyQualifiedName~SectionMapper|FullyQualifiedName~SettingsPanel|FullyQualifiedName~SdrppImporter|FullyQualifiedName~PresetCatalog|FullyQualifiedName~HelpPack|FullyQualifiedName~HelpCoverage"` → FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the filter → PASS; all Shell tests. **Integration step (after M2):** `EngineHost.RigctlConnectionsCall` (Native, real engine: enable `Rigctl Server` on `freePort`, connect a `TcpClient`, `CallAsync("Rigctl Server","connections")` → one row) → PASS.
- [ ] **Step 5: Commit:** `feat(shell): Connections section, a confirmation before other computers can connect, live connection status`

### Task 19: [app] Connections section UI, LAN warning dialog, rigctl self-test

**Prerequisite:** M3.

**Files:**
- Create:
  - `app/src/ZeeSDR.App/Views/{ConnectionsSection.xaml(.cs),LanWarningDialog.xaml(.cs)}`;
  - `app/tests/ZeeSDR.App.Tests/UiConnectionsTests.cs`.
- Modify:
  - `app/src/ZeeSDR.App/Views/SidePanel.xaml(.cs)` (the Connections section after Bookmarks; Advanced only);
  - `app/src/ZeeSDR.App/AutomationIds.cs`;
  - `app/src/ZeeSDR.App/Composition/ShellComposition.cs` (registers `IConfirmService`; stays out of the constants block);
  - `app/src/ZeeSDR.App/SelfTest/SelfTestRunner.cs`;
  - `app/tests/ZeeSDR.App.Tests/{SelfTestTests.cs,UiSettingsTests.cs}`;
  - `app/tests/ZeeSDR.Shell.Tests/Fixtures/schema-v3.json` (regenerated from the M3 engine).

**Interfaces:**
- Consumes: Task 18; after M3, the real modules.
- Produces:
  - AutomationIds: `ConnectionsSection`, `ConnectionTool:<owner>`, `ConnectionStatus:<owner>`, `ConnectionList:<owner>`, `ConnectionCopy:<owner>`, `ConnectionHowTo:<owner>`, `LanWarningDialog`, `LanWarningConfirm`, `LanWarningCancel`.
  - The dialog goes through `DialogGate` and follows the `UiLifetime.IsClosed` rules. Its text is the help-pack `connections.lanWarning` with the tool's title and port. Its default button is Cancel.
  - Self-test step `rigctl-loopback` (late; restores everything):
    1. set `Rigctl Server` `port` to a free port and `enabled` true;
    2. open a `TcpClient` to `127.0.0.1:<port>`;
    3. send `F 100000000\n` → `RPRT 0` and the toolbar frequency shows 100.000 MHz;
    4. send `f\n` → `100000000`;
    5. the section's list shows 1 program;
    6. close the client, set `enabled` false, and restore the port and the frequency.

- [ ] **Step 1: Write the failing tests:**
  - `UiConnections.HiddenInSimpleShownInAdvanced`.
  - `UiConnections.LanToggleAsksFirst`: Advanced → Rigctl Server → toggle "Allow other computers" → the dialog shows the exact text. Cancel → the toggle is off and `zse_get_value` is false. Again + Confirm → on, and the status contains "Anyone on your network".
  - `UiConnections.StatusShowsConnectedProgram` (enable; a test `TcpClient` connects; the list shows `127.0.0.1:`).
  - `UiConnections.HowToStepsReadable` (the expander text contains "WSJT-X").
  - `UiConnections.KeyboardOnly` (Tab reaches the toggles, Copy and the expander; Space toggles; the dialog's Escape cancels).
  - `SelfTest.PassesWithFileSource` includes `rigctl-loopback`; `UiSettings.SimpleShowsAboutTenControls` exactly 10.
  - `UiShell.CloseWithRigctlClientConnectedExitsZero`: a client connected, then the window closes → exit 0, and the port is free afterwards.
- [ ] **Step 2: Run** `-Filter "FullyQualifiedName~UiConnections|FullyQualifiedName~SelfTest|FullyQualifiedName~UiSettings|FullyQualifiedName~UiShell"` → FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** the filter → PASS; full app suite (batch point); record the self-test duration (raise the deadline if headroom < 50 %).
- [ ] **Step 5: Commit:** `feat(app): the Connections section and a plain warning before other computers can connect`

### Task 20: [all] Docs, handoff, final verification

**Files:**
- Create: `docs/superpowers/phase3b-handoff.md`, `docs/superpowers/phase3b/*.png`
- Modify:
  - `README.md`: the status line; new paragraphs "Control ZeeSDR from WSJT-X, Gpredict or fldigi", "Send the sound or the raw signal to another program", "Use ZeeSDR as an SDR++ server" (linking `docs/zeesdr-server.md`), and "More than one receiver" if 3a didn't add it;
  - `docs/INSTALL.md`: the firewall prompt and "Private networks only";
  - `docs/superpowers/plans/ROADMAP.md`: 3b → Done with links; Phase 4 next;
  - `docs/module-porting.md`: confirm the Network modules section; add the rigctl server as the example of a listener module.

- [ ] **Step 1: Final merge:** merge `phase3b-native` into `phase3b-shell`, then build both configurations.
- [ ] **Step 2: Full verification, Debug and Release:**
  - `cmake --build build/all-x64-<cfg> -j 6`;
  - `ctest --test-dir build/all-x64-<cfg> -j 2 --output-on-failure`. Allowed skips: only the 1b/1d/3a expected ones;
  - `scripts/build-app.ps1`;
  - `scripts/test-app.ps1`. Allowed non-passes: only the 1c/1d/3a ones;
  - `scripts/package.ps1 -Version 0.3.0 -NoInstaller`: the packaged self-test passes, and `zeesdr-server.exe --help` runs from the stage folder.

  Record the totals.
- [ ] **Step 3: Screenshots** with `--screenshot`, dark and light: `connections.png` (rigctl on, one program connected, how-to expanded), `lan-warning.png`, `scanner-list.png` (list scan listening, hits table), `receivers.png`, `chip-card.png`. Inspect each with the Read tool.
- [ ] **Step 4: Write the handoff** in the 3a handoff's structure:
  - what shipped, and which carry-over tasks were skipped (P2);
  - expected skips and known flakes;
  - known limitations: no authentication in the SDR++ protocol; one SDR++ client at a time; remote panels are generic; no auto-reconnect in the rigctl client; WAV parts;
  - deferred minors;
  - P1–P14 with any changes;
  - the owner [HW] batch below;
  - notes for Phase 4 (decoders as `zse_call` users; the remote panel can grow with new descriptor types).
- [ ] **Step 5: Commit:** `docs: Phase 3b handoff, README connectivity sections, roadmap`. Do not push or merge; the owner decides.

## Phase 3b exit criteria

- **rigctl server:**
  - WSJT-X, Gpredict and fldigi can read and set the frequency and mode of the chosen receiver;
  - the recorder starts and stops from `AOS`/`LOS` only when allowed;
  - it is off by default and listens on this computer only until the user confirms the plain-language warning.
- **rigctl client:** ZeeSDR tunes a transceiver, or follows its frequency, with bounded waits and plain failures.
- **IQ exporter and network sink:**
  - the raw radio signal and the sound go to another program over TCP or UDP, localhost by default;
  - a stalled consumer never stutters ZeeSDR;
  - the needed bandwidth is shown.
- **`zeesdr-server`:** a stock SDR++ client connects, sees a generated panel for the RTL-SDR (or File source), starts, tunes and receives IQ. The server binds `127.0.0.1` unless `--allow-lan`, and survives garbage input.
- **3a carry-over:**
  - scanning a bookmark list with lockouts and a hits table;
  - up to 4 receivers, selected by clicking their VFO;
  - the chip hover card with "Tune here";
  - the recorder UI and Find FM stations, present (from 3a or here).
- **Security:**
  - every listener and sender meets the Security baseline table;
  - every parser has a passing fuzz-style test, and every listener a passing garbage-over-the-socket test.
- **Beginner rules:**
  - every new setting has full help;
  - Simple still shows exactly 10 setting rows, and the Connections section is Advanced only;
  - nothing is sent, opened or enabled without a user action.
- **Build and tests:**
  - ABIs zse 3 / zsr 3, with exact-match checks;
  - every CTest and `dotnet test` suite passes locally in Debug and Release, with totals recorded (no CI).

## Risks

- **Compatibility with real programs.** WSJT-X, Gpredict and fldigi each use a slightly different subset of rigctl. Upstream's replies are kept byte for byte, and [HW] items 1–3 check each program. If one misbehaves, the fix is a reply change in `rigctl_proto.h` with a pinned test.
- **SDR++ client version drift.** The protocol has no version field. Our encoder is pinned to the fork baseline's `smgui.cpp` bytes, and [HW] item 6 tries the owner's SDR++ build.
- **Firewall prompts.** Binding `0.0.0.0` makes Windows ask once per program. The warning dialog explains it first; localhost binding never prompts.
- **Port conflicts:**
  - 1234 (IQ exporter) can clash with a local rtl_tcp server;
  - 4532 can clash with `rigctld`;
  - 5259 can clash with a running SDR++ server.

  The status sentences name the port, and every port is editable.
- **CPU and bandwidth.** Float32 IQ at 2.4 MS/s is about 19 MB/s; Wi-Fi can't carry it. The status shows the bandwidth, and the queues drop rather than stall.
- **Teardown races** in four new task-posting modules. The hard rule plus "delete while posting" tests run 20 times each.
- **Merge conflicts** at M1–M3: the ownership rule; `FakeEngine` and `IEngineClient` are Lane S only.
- **Shared machine CPU:** the throttle notes. The fuzz tests are sized to stay under 10 s each in Debug.

## Owner [HW] batch (needs you, the RTL-SDR, an antenna and an unlocked desktop)

From the `phase3b-shell` worktree:
1. Run `. scripts/devshell.ps1`, `cmake --build build/all-x64-release -j 6` and `scripts/build-app.ps1 -Configuration Release`.
2. Run `app\src\ZeeSDR.App\bin\x64\Release\net10.0-windows10.0.26100.0\win-x64\ZeeSDR.exe`, or the packaged folder from Task 20.

Items 1–5 need only this PC; items 6–7 are better with a second PC on your home network.

1. **WSJT-X:**
   1. Advanced → Connections → Rigctl Server → Turn on.
   2. In WSJT-X: Settings → Radio → Rig "Hamlib NET rigctl", Network Server `127.0.0.1:4532`, then Test CAT. It turns green.
   3. Change bands in WSJT-X: ZeeSDR follows. Change the frequency in ZeeSDR: WSJT-X shows it.
   4. Note anything WSJT-X complains about.
2. **Gpredict:** add a radio of type RX, host `localhost`, port 4532. Track a satellite (e.g. a NOAA or ISS pass) and engage: ZeeSDR's frequency moves with Doppler during the pass.
3. **fldigi:** use Hamlib or rigctld with the same address. The frequency display follows ZeeSDR.
4. **The warning:**
   1. Turn on "Allow other computers". The warning reads clearly, and Windows' firewall prompt appears; choose Private only.
   2. Turn it off: the status says "this computer only".
5. **Sound to a decoder:**
   1. Radio's audio output → Network, UDP 127.0.0.1:7355, Turn on.
   2. Point a decoder that accepts UDP audio at it (for example a pager or APRS decoder) and check that it decodes.
   3. Switch back to Audio: the speakers play again.
6. **SDR++ client:**
   1. On another PC (or this one), run `zeesdr-server.exe --allow-lan` (or without the flag, from this PC only).
   2. In SDR++: Source → SDR++ Server, enter this PC's address and port 5259, Connect.
   3. The RTL-SDR's settings appear. Start; tune to an FM station; it plays in SDR++.
   4. Stop the client: the server stays up, and the dongle is free for ZeeSDR again after the server is closed.
7. **IQ to another program:** IQ Exporter → TCP, Turn on; connect a program that reads raw IQ (e.g. GNU Radio or another SDR++ with its network source). Note the bandwidth shown and whether it keeps up.
8. **Two receivers, scan a list, chip card:** as 3a [HW] items 10–12. Hovering a station chip shows the card, and "Tune here" tunes.
9. **Close while busy:** close ZeeSDR with WSJT-X connected and with an IQ client streaming. No "ZeeSDR stopped working"; reopening it works at once (the port is free).
10. **Still pending:** the 1d, 1e and 3a [HW] batches.
