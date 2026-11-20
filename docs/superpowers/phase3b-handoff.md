<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# Phase 3b handoff (connectivity, lite)

Completed 2026-11-20. The scope is trimmed per the [3b pre-flight rulings](plans/2026-11-20-phase3b-preflight.md), which
override [the plan](plans/2026-11-20-phase3b-connectivity.md). Lane N worked on `phase3a-native`; it was merged into the
shell at M3 (e70f8c86) and again after the list-mode/RDS review (3d5f0422). Lane S worked on `phase3a-shell`.

## What shipped

### Engine (Lane N)
- **`zeesdr_net`** (4e2cd819): the bound-address policy, a bounded TCP listener (connection limit, idle and first-byte
  timeouts, abortive close so a port can be rebound at once) and a free-port helper.
  - Ruling B4: under `ZEESDR_TESTING` (Debug builds only), `ZEESDR_TEST_NETWORK_BIND` overrides the bind address of
    "Allow other computers", so no test ever listens on a non-loopback address.
- **rigctl protocol** (6b8433c2) and the **Rigctl Server** module (c1609f45), owner `Rigctl Server`:
  - port 4532, at most 4 connections, 300 s idle timeout;
  - on/off, port, "Allow other computers", receiver, control and recorder control;
  - telemetry `status`, `clients`, `address` and `notice`; methods `connections` and `disconnectAll`.
- **Scanner list mode** (the stretch Task 3) and the new `kStoppedByHand` sentence: "Scan stopped because the frequency
  was changed (by you or another program)."
- The engine folder rules now also refuse `NUL .txt` and `CONIN$`/`CONOUT$`.

### Shell and app (Lane S)
- **LAN guard** (ruling I2, 06a17a47):
  - `LanGuardBackend` wraps the panel's engine backend, the one path every setting change from the panel goes through.
    Turning on `allowLan` is sent only after "Allow other computers" is chosen in the warning. No, or no confirmation
    service, sends nothing, and the toggle snaps back.
  - `allowLan` (any owner's) can't be pinned and isn't offered by the palette.
  - Imports never set a network owner's keys or any `allowLan`. Presets can't name them.
  - Turning on a server whose "Allow other computers" was left on by an earlier session asks first, once a session.
- **Connections section** (Advanced; 06a17a47, 083f79f7):
  - a card per network tool: status and notice verbatim, address with Copy address, connected programs (read on every
    `clients` doorbell, no timer), Disconnect all;
  - WSJT-X, Gpredict and fldigi steps from the help pack (127.0.0.1, never localhost);
  - "Other computers can connect (turned on earlier)." appears once per owner at the first sync whenever `allowLan` is
    on.
- **LAN warning dialog.** It goes through DialogGate, with the exact help-pack text plus the tool and port. "Keep it on
  this computer" is the default button.
- **Self-test `rigctl-loopback`.** It runs only with `--config-root`. It picks a free port, turns the server on (this
  computer only; `allowLan` is turned off for the step and put back), connects a TcpClient to 127.0.0.1, sends
  `F 100000000` and checks `RPRT 0` and that the toolbar follows, sends `f`, checks the card shows one program, then puts
  `enabled`, the port and the frequency back.
- **UI tests:**
  - `UiConnections.LanToggleAsksFirst` uses the 127.0.0.2 override, is Inconclusive outside Debug, and asserts the address
    starts with `127.0.0.2:`;
  - a connected program shows in the list;
  - closing with a client connected exits 0 and frees the port;
  - Simple and Advanced visibility, and the how-to steps.

## Security reviews
- **Lane N:** B2 (reply waits and task lifetime), B4, I1 (rebinding after close), I4 (logging), I5 (partial lines).
- **Lane S** (ac5651b0):
  - I1: the self-test could open the real profile's server to the LAN; it is now gated and restores state.
  - I2: the LAN test would have bound 0.0.0.0 on a Release engine.
  - M1: the notice and confirmation for `allowLan` left on earlier.
  - M2: every `allowLan` is guarded.
  - M3: the notice is tracked per owner.
  - M4: LaunchRules refuses alternate data streams and files outside the recordings folder.
  - M5: every doorbell re-reads the connection list.
  - M6: new tests (palette, importer, presets).

## Moved to 3c
- Receivers and the chip card (renderer ABI 3).
- The rigctl client, the IQ exporter and the network audio sink (`UdpSender` and `SendQueue` in `zeesdr_net` with them).
- `zeesdr-server` (SDR++ protocol, remote UI).
- Rulings B3, I3, I6, I7 and I8 carry over with them.
- Also not done (stretch): "Scan this list" from the Bookmarks ⋯ menu, and the scanner hits table.

## Test totals (end of 3b, Lane S)
- Shell 634 passed and 3 skipped; Native 81/81.
- App 72/73: the one failure is the known `TipShownOnceAcrossRestarts` flake (see the 3a handoff).
- Native CTest (Lane N): 839/839 with 4 skips after the rigctl server.

## Owner [HW] items
Items 17–21 of [owner-trial-2026-11-20.md](owner-trial-2026-11-20.md):
- WSJT-X, Gpredict and fldigi against 127.0.0.1:4532.
- "Allow other computers" for real: the firewall prompt matches the warning; a second PC can connect; turning it off
  drops that connection.
