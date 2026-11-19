# Phase 3b pre-flight review: rulings (accepted 2026-11-20 by the controller)

These rulings OVERRIDE the plan text where the two conflict.

## Ruling on B1 (sequencing)
3a's stretch work (FM finder, recorder UI) is still landing on the phase3a-shell branch. Lane N may start the 3b network tasks now, on branch phase3a-native after b7cd9d94, because they don't depend on the 3a shell work. Lane S starts 3b only after 3a is complete and its handoff is written. Before the 3b shell tasks start, Tasks 1, 2, 4 and 5 are re-checked: any 3a work that didn't land becomes a full task.

## Blocking
- **B2, reply waits and task lifetime (Tasks 12, 13):**
  - Each request is a `shared_ptr<Pending>` captured by its task, holding the result, a done flag, a mutex and a condition variable.
  - A guard marks it done (abandoned) if the closure is destroyed without running. The waiter then wakes at once and gets `RPRT 1`.
  - The handler waits for `done || conn.cancelled() || moduleStop`, in slices of at most 50 ms.
  - `Connection::cancelled()` is added.
  - At most one task is in flight per connection.
  - `disconnectAll`, the `allowLan` rebind and `enabled=false` only cancel; `stop()` does the join.
  - `stop()` sets `moduleStop`, notifies, then calls `listener.stop()`.
  - `disable()` follows the same hard-rule order as the destructor.
  - Tests: `RigctlServer.TimeoutThenLateTaskNoCrash`, `RigctlServer.AllowLanToggleWhileTaskQueuedReturnsFast` (under 500 ms).
- **B3, forceSync (Tasks 16, 17):**
  - Every widget the server draws has `forceSync=true`.
  - Element types per widget: Combo, SliderInt and InputInt take Int; SliderFloat takes Float; Checkbox takes Bool; Button takes Bool.
  - A combo has 4 items: id, current, `\0`-joined items, -1.
  - Deferred with Tasks 16 and 17.
- **B4, no firewall prompts:**
  - `bindAddress(Network)` returns "0.0.0.0" and is pure-tested.
  - Only under `ZEESDR_TESTING`, `ZEESDR_TEST_NETWORK_BIND=127.0.0.2` overrides the actual bind address.
  - Every live test that turns on the LAN option sets this override.
  - No test, self-test step or UI test binds a non-loopback address.

## Important
- **I1, rebinding after close:** accepted sockets the server cancels are closed abortively (`SO_LINGER {1,0}` after `shutdown`). Test: `NetListener.RebindRightAfterServerClosedClients` (rebind within 100 ms).
- **I2, LAN guard choke point:**
  - The LanGuard sits at the single shell choke point that every UI `SetValueAsync` passes through.
  - `allowLan` can't be pinned and isn't offered in the palette.
  - `ImportApplier` refuses every key of the network owners.
  - When the engine loads with `enabled && allowLan`, it shows the notice "Other computers can connect (turned on earlier)."
  - A remote UI hard-denies `enabled`, `allowLan`, `host` and `port`.
  - Tests: `SettingsPanel.PinnedAllowLanRefused`, `ImportApplier.NetworkKeysRefused`.
- **I3, remote UI input (Task 16, deferred):**
  - Floats must be finite.
  - An action against an older schema generation is refused.
  - Widgets drawn as disabled are refused.
  - Selecting a source is refused while the radio runs, and the source must exist.
- **I4, logging and telemetry:**
  - Commands are not logged at info.
  - Invalid commands log at most once per second per connection, escaped (`\xNN`) and clipped to 80 bytes.
  - `notice` and `clients` telemetry are coalesced to at most 4 updates per second.
- **I5, partial lines:**
  - For rigctl, the idle timer resets only on a complete line.
  - A partial line older than 30 s is dropped.
  - Test: `RigctlServer.PartialLineDoesNotHoldSlot`.
- **I6, UdpSender (deferred with Task 15):**
  - Binds explicitly to 127.0.0.1:0, or the wildcard with port 0 when LAN is allowed.
  - Uses unconnected `sendto`, with `SIO_UDP_CONNRESET` off.
  - The policy is checked on resolved addresses.
- **I7, DSP data path (deferred):**
  - The DSP thread does no syscalls and no per-packet allocation.
  - TCP uses a byte ring; UDP uses a sender thread.
- **I8, zeesdr-server threading (deferred):**
  - One writer thread.
  - The control queue is never dropped and is capped at 64.
  - The event callback only enqueues.
  - `CTRL_BREAK` is handled; the test uses `CREATE_NEW_PROCESS_GROUP`.
- **I9, corrections to the plan:**
  - (a) `clearLockouts` already exists; Task 3 only adds `setChannels`.
  - (b) `ChannelCursor` is new.
  - (c) The engine `target` has only `range`.
  - (d) The scanner sentence being replaced is `kStoppedByHand`.
  - (e) Non-source instances are disabled after init.
  - (f) Lane N may touch `package.ps1` in Tasks 12–17.
  - (g) A bind failure is a synchronous `rejectReason` (`ZSE_ERR_REJECTED`), and `enabled` never becomes true.
  - (h) New modules don't use `BoundedTcp`'s rtl_tcp texts.

## Minor (rigctl byte rules for Task 11)
- `\start`, `\stop` and `q` send no reply.
- Get commands ignore extra arguments.
- `F` with a part count other than 2 replies `RPRT 1`.
- `f` truncates to `uint64_t`.
- Any negative passband in `M` means "keep" (a documented deviation).
- `F` replies `RPRT 0` even when the tune is rejected for range, and posts a notice.
- `OffByDefaultBindsNothing` never connects to 4532; it probes only `freePort()`.
- Help text says `127.0.0.1`, never `localhost`.
- Every `host` field goes through `parseEndpoint`.
- An oversize `SendQueue` chunk is dropped and counted.

## Trimmed scope for this session
- **Lane N:**
  - Task 10-lite: `policy.h`, the listener, `free_port.h`, plus B2, B4, I1 and I5. No `SendQueue`, no `UdpSender`, no `BoundedTcp` move.
  - Task 11, with the byte rules above.
  - Task 12, with B2 and I4.
  - Stretch: Task 3 (scanner list mode).
- **Lane S, after 3a is finished:**
  - Task 18-lite: LanGuard with I2, the Connections section, status and notice, plus WSJT-X, Gpredict and fldigi steps.
  - Task 19-lite: the warning dialog, `UiConnections.LanToggleAsksFirst` with the B4 override, the `rigctl-loopback` self-test, and closing while a client is connected.
- **Deferred to 3c:** Tasks 6–9 (receivers, chip card; renderer ABI stays 2), 13 (rigctl client), 14 (IQ exporter), 15 (network sink), 16 and 17 (zeesdr-server). Rulings B3, I3, I6, I7 and I8 carry over to 3c.
