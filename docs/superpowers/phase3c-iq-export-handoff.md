# Phase 3c IQ exporter handoff (Task 14 engine, Task 18/19 shell card)

Branch `phase3c-iq-export`, built on `phase5a-shell` (586856c3). Not merged, not pushed.

## What it is
"Send raw signal to another program": the radio's raw IQ stream goes to another program over TCP or UDP, in upstream
SDR++'s wire format (interleaved I/Q, little-endian, `packetSize` bytes per packet).

- Engine module `iq_exporter` (owner and bundled instance `IQ Exporter`, one instance). Off by default; while off nothing
  is bound and no VFO exists.
- Modes: baseband (binds the IQ stream) or VFO (a non-selectable VFO at `vfoSampleRate`; never counts toward the 4 receivers).
- Protocols: TCP "programs connect" (up to 4, each with its own byte ring of at most 1 s / 8 MiB; a full ring drops its
  oldest data and counts `droppedBytes`; a program making no progress for the stall time is disconnected with a notice),
  TCP "ZeeSDR connects" (bounded lookup and connect off the DSP thread; turns itself off when the connection fails or
  ends), and UDP.
- Loopback only unless `allowLan`; turning `allowLan` on goes through the shared LAN warning dialog (default button
  "Keep it on this computer"). A tool left open to other computers by an earlier session is pointed out once at start-up.
- Sample types and packet sizes are upstream's lists. Readouts: `status`, `notice`, `address`, `clients`,
  `bytesPerSecond`, `droppedBytes`; methods `connections`, `disconnectAll`, `estimate`.
- The DSP thread never blocks, allocates or makes a system call on the send path.

## Shell (Connections section)
The Connections section already built a card per network owner (`NetworkOwners.Connections` lists `IQ Exporter`), so the
IQ card reuses the rigctl card: status, notice, address with Copy address, connected programs, Disconnect all, and the LAN
confirmation in front of every turn-on. New for the IQ card:

- Title "Send raw signal to another program" and a plain-language paragraph (what it sends, off until turned on, local
  programs only by default, why data can be thrown away).
- Bandwidth sentence from the engine's `estimate` ("This needs about 4.1 MB/s, 33 Mbit/s."), asked at load and on every
  `bytesPerSecond` change; never on a timer.
- Live "Data rate: ..." from the `bytesPerSecond` readout, and "Nothing thrown away." / "1.5 MB of signal thrown away
  because a program or the network was too slow." from `droppedBytes` (a polite live region).
- A how-to expander with two entries (a program on this computer; a program on another computer). Every string is in
  `help.en-US.json` (`connections.iq*`, `connections.dataRate`, `connections.dropped*`, `connections.copyAddressOf`,
  `connections.disconnectAllOf`); setting labels and help text come from the engine's schema, as for rigctl.
- Accessibility: each line has an AutomationId (`ConnectionExplain|Bandwidth|DataRate|Dropped:<owner>`) and name; Copy
  and Disconnect names include the card title so two cards are told apart; all text wraps (200% text size) and uses theme
  brushes (high contrast). No new access keys (the app's access keys are the toolbar's).
- `schema-v3.json` fixture now includes `IQ Exporter` (dumped with `zeesdr-cli --dump-schema`); the owner-count tests moved
  from 11 to 12.

## Bundling and packaging
`iq_exporter.dll` is the last bundled module (after `signal_finder`); `scripts/package.ps1` requires it and
`scripts/check-no-imgui.ps1` checks it. No installer was built.

## Tests
- Engine: `IqExporter.*` (13 tests: schema and help, off by default, int16 baseband stream checked by Goertzel, sample types
  and packet size, VFO mode, UDP to loopback, non-loopback refusal, TCP client out and unreachable, slow and stalled
  client, estimate, auto-start LAN notice, delete while streaming).
- Shell: `ConnectionsViewModelTests.IqExporter*` and `SizeFormatsBytes`; `HelpCoverage` covers the IQ settings.
- App UI: `UiConnectionsTests.IqExporterCardExplainsAndListsAProgram`.
- Test note: the App UI tests launch `app/src/ZeeSDR.App/bin/.../ZeeSDR.exe`; build the App project first
  (`dotnet build app/src/ZeeSDR.App -c Debug -p:Platform=x64`), because `dotnet test` of the test project does not rebuild it.
  `RestartWithSavedSectionOrderExitsCleanly` and the "More menu" waits are timing-sensitive on a loaded machine.

## Owner [HW] checklist
1. Connect a real program (GNU Radio TCP source, SDR# or similar IQ client) to the exporter on 127.0.0.1:1234 with a live
   RTL-SDR and check the spectrum matches ZeeSDR's own.
2. Check the "This needs ..." sentence and the "Data rate" line against the dongle's real sample rate and sample type.
3. 2.4 MS/s float32 (about 19 MB/s) over loopback for several minutes: "thrown away" should stay at "Nothing".
4. UDP to another computer on your LAN and "Allow other computers": read the warning, check the Windows firewall prompt
   (Private networks only), and that Cancel keeps it on this computer.
5. TCP "ZeeSDR connects" to a listening program, then stop that program: the exporter turns itself off with a notice.
6. With a local rtl_tcp server already on 1234, check what the exporter says when it cannot listen (status and notice).
7. Narrator on the card (title, explanation, Data rate, thrown-away line, how-to expander); text size 200%; a Windows
   high-contrast theme.
