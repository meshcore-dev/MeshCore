# Repeated Sending (branch `feature/repeated-sending-2`)

Reliable delivery of direct-routed packets via **cancellable retransmissions**. The feature augments DIRECT/TRACE routing with an automatic, self-limiting retransmission that switches itself off one hop downstream as soon as successful forwarding is detected.

## Problem

A direct-routed packet (DIRECT / TRACE) that travels to its destination via one or more relays is considered "sent" by the originator as soon as it is on air. If it is lost on the first hop (collision, interference, fading), there is no retry at the MeshCore layer — the packet is gone, and the application layer must re-schedule the entire message. Flood traffic does not have this problem because it is widely broadcast anyway; DIRECT packets, however, are the cost-conscious path for targeted messages.

## Solution

After every DIRECT packet is sent, the Dispatcher schedules a retransmission. The key trick: **the originator listens for a downstream relay forwarding the packet**. As soon as it receives that forward (the "forwarding echo"), it knows its packet survived at least the next hop and cancels the pending retransmission. The result is an error-correction mechanism that produces **no** extra packet in the success case, and in the failure case retransmits precisely where the packet actually got stuck.

Flow in detail:

1. **Schedule the resend** – `Dispatcher::resendPacket()` runs after TX for DIRECT packets with at least one relay hash in the path (`getPathHashCount() > 0`), up to `max.resend` times. It does not wait for a timeout; instead it re-queues the packet with a **cancel window** `W = C0 + K·airtime + margin + (attempt−1)·jitter`, capped at an airtime-proportional ceiling (`CAP_BASE + CAP_AIRTIME_X·airtime`). While the resend waits, it occupies one pool slot.
2. **Detect the forward and cancel** – In `Mesh::onRecvPacket()`, every received DIRECT packet is compared with the resends in our outbound queue (`Packet::isRetryMatch()`). A resend is cancelled only by a copy that is **strictly further down the path**, i.e. one with fewer remaining relay hashes than our own copy: every hop removes exactly one hash, so only such a copy proves that our next hop received the packet. A copy heard from upstream (the originator's or an earlier relay's resend) carries more hashes and is ignored — before, it cancelled the resend although the packet might not have got past our own next hop. The packet currently being transmitted is never touched. A deterministic per-hop busy-recheck bucket (`pathHashCount % 3`) keeps deferred resenders of the same chain from re-checking the channel on the same loop tick.
3. **Non-invasive LBT** – Resends use *no* hardware CAD, but `isResendChannelActive()`: a pure IRQ/register read. RX stays open so the forwarding echo is not missed. First sends still use normal CAD (collision avoidance is worth the momentary deafness). Details below.

### Cancel window

`W = C0 + K·airtime + margin + (attempt−1)·jitter` with `C0 = 1500 ms`, `K = 2`, capped at `1500 ms + 3·airtime`. The airtime comes from `getEstAirtimeFor()` (configured SF, BW and CR), so one formula covers all spreading factors; the cap only bounds pathological cases.

`C0` was first calibrated on a test branch that also carried the quiet-dwell TX gate, which is not part of this change. It was therefore checked on a hardware bench without quiet-dwell (2026-11-18: SF8, BW 62.5 kHz, 32 direct messages of 60 and 160 characters over two relays, every third send disturbed by a jammer, passive observer log):

- The next hop's forward began 0.65 s (median) to 1.67 s (p90) after the sender's transmission had ended, at most 2.63 s when the relay first had to wait for the jammer. ACK forwards: 0.21 s median, 0.40 s maximum.
- With `C0 = 1500 ms` all 63 message forwards were inside the window. With 600 ms the resend would have raced four of them — forwards that the relay had to delay because of the jammer, i.e. the situation the resend is for.
- The resend went on air 2.88 s (60 characters) and 3.86 s (160 characters) after the first transmission ended, as the formula predicts.

`C0` is therefore kept. A resend that fires early costs a colliding duplicate; one that waits costs recovery latency only. The price is paid on quiet channels: there every forward of that run was inside the window even with `C0 = 100 ms`, so a lost packet is recovered about 1.4 s later than necessary at SF8, and a pool slot is held that long.

### Resend gate

`isResendChannelActive()` (in `examples/simple_repeater`, `simple_room_server` and `companion_radio`) reports the channel busy when a LoRa preamble/header is being received or the live RSSI is at least `RESEND_INTERFERENCE_MARGIN` (12 dB) above the noise floor.

- A resend is **never forced**. If the gate reports busy for longer than `getCADFailMaxDuration()` (4 s), the resend gets the check of a first send instead: it is sent when the channel is clear and dropped otherwise. Nothing is lost by dropping it — the first send went out, and the application layer can still retry the message. First sends keep the previous behaviour (forced after 4 s, `ERR_EVENT_CAD_TIMEOUT`).
- The channel check and the removal from the queue are based on a single clock reading, so the packet that was checked is the packet that is sent.
- The 4 s limit counts per packet. It starts when the packet at the head of the queue first finds the channel busy, and it ends when that packet is sent, dropped or cancelled, when another packet takes its place, or when nothing is due. A resend that is cancelled while it waits at the gate therefore leaves nothing behind: the next packet gets its own 4 s. (Before, the start time stayed, and the next packet that found the channel busy more than 4 s later was forced, or dropped as a resend, at its first check.)
- The margin depends on the noise-floor estimator of `RadioLibWrapper` (mean of 64 samples below floor + 14 dB, resampled every 2 s, reset only by `resetAGC()`). A floor that sits too low makes the gate report busy more often and longer; one that sits too high makes it blind to interference. This change does not touch the estimator.
- While a due resend waits at the gate it is at the head of the queue: first sends (priority 0) still go ahead of it, flood forwards and lower priorities wait behind it for up to 4 s per due resend.

### Links that never echo

If a next hop is never heard forwarding (asymmetric link, hidden node), no resend to it can be cancelled, and every packet through that hop would cost the full number of blind resends. Each node therefore keeps a small counter per next hop (`Dispatcher`, `RESEND_FEEDBACK_ENTRIES` = 8 hops, keyed by the prefix of the next hop's public key as carried in the path; for TRACE the next hop is read from the route in the payload):

- A packet counts when its **second** resend went out and no forward of that hop has been overheard since the previous counted packet — neither the first send nor the first resend produced an echo.
- After `RESEND_FEEDBACK_MAX_MISSES` (3) such packets in a row, that hop gets **one** resend per packet instead of `max.resend`.
- The next overheard forward that cancels a resend resets the counter and restores the configured value.

Properties:

- Nothing is switched off: a hop that never echoes still gets its single extra copy.
- Lossy but audible links keep the full number: a counter event needs two losses on the same packet (at 13 % loss per hop about 2 % of the packets), and every heard forward resets the counter.
- A busy repeater whose forward arrives only after the second resend is treated like a hop that does not echo, and is reduced to one resend.
- Final-hop and zero-hop resends have no next hop and are not counted. `max.resend ≤ 1` is unchanged.
- The key is a path prefix (1–3 bytes), so two hops with the same prefix share one counter. A full table reuses the entry with the lowest count, i.e. it fails towards more resends, never towards fewer.
- No timers.

### TRACE handling

TRACE packets append an SNR byte per hop, which changes their hash. `isRetryMatch()` therefore compares payload + SNR-path prefix instead of the hash for TRACE. Because the TRACE branch in `onRecvPacket()` always returns, the generic echo-cancel block is never reached for TRACE — the TRACE branch therefore performs its own cancel scan: when a later hop's forward of a TRACE we already sent is overheard, our queued TRACE resend is dropped (for well-formed, non-terminal legs only). Without this, every intermediate hop would re-send each TRACE up to `max_resend_attempts` times even though the next hop had already forwarded it.

At the final forwarding hop (destination does not forward) the packet is flagged `no_retry` and sent once through the normal TX gate — a retry here could never be cancelled by overhearing a forward, and pre-setting the attempt counter (the earlier approach) made the first send look like a resend: it went through the resend LBT gate instead of the normal channel check and was counted in the resend statistics.

### Final-hop handling

On the final relay hop there is no downstream forward to overhear — the destination does not forward. For **TXT_MSG with ACK** the destination acknowledges receipt with an ACK. This hop is allowed exactly one ACK-cancellable resend (flag `final_hop_ack_resend`, set for `TXT_MSG` only). `Mesh::cancelPendingFinalHopResend()` cancels the oldest queued final-hop resend when an ACK of the destination is heard. A resend already on air is deliberately not aborted (the destination dedups the duplicate via `wasSeen`).

The ACK reaches the relay in one of two ways, and both cancel:

- **Straight from a neighbour**, with no relay hashes yet. A destination that has no return path to the originator (`out_path_len == OUT_PATH_UNKNOWN`) sends its ACK as a flood. A repeater or room server that answers a legacy CLI message sends a zero-hop direct ACK. Both are handled in `Mesh::onRecvPacket()` where the flood ACKs are handled, before this node appends its own hash.
- **Back along the return path**, with this relay as the next hop.

Each ACK cancels at most one resend: only its first copy counts. A copy that another relay has already passed on (one or more relay hashes) does not count, and neither does a packet too short to be an ACK.

Known limits of this mechanism:

- A relay cannot compute the ACK CRC (it only sees the encrypted message), so the ACK is **not matched to the message**: the oldest queued final-hop resend is taken, and an ACK for another message cancels that one instead. An ACK heard straight from a neighbour counts whoever sent it, so on a busy repeater the resend for one destination can be cancelled by the ACK of another.
- The resend always fires when the ACK goes back through a different first hop (even if that copy is overheard here), when no ACK is sent, or when it arrives only after the resend. Repeaters only acknowledge `TXT_TYPE_PLAIN`: a CLI command sent to a repeater, and its reply, therefore always get one extra copy on their last hop.
- Of the two ACKs that a destination with `multi_ack` on sends, only the plain one cancels; the one wrapped in a multipart packet does not.

## Configuration

| Location | Value | Meaning |
|---|---|---|
| CLI `set max.resend <0–3>` / `get max.resend` | Default `2` | Maximum resend attempts for DIRECT packets. `0` disables the feature entirely. `get` also reports the resend ratio, e.g. `2, resends 64/173 (37%)`. Available on CommonCLI nodes (repeater/chat/room-server) **and on companion radios** via their USB/BLE CLI (`CMD_RUN_CLI_COMMAND` passthrough) — identical commands and reply format everywhere. |
| `NodePrefs` (persisted) | `max_resend_attempts` | Saved/loaded via the ConfigSerializer prefs file; sanitised to 0–3. (The legacy binary migration path reads it at byte offset 295.) |
| Companion-radio `CMD_SET_OTHER_PARAMS` (38) | optional fifth data byte (frame length ≥ 6) | Sets `max_resend_attempts` (0–3) from the companion app; frames with four data bytes leave it unchanged. **Not yet coordinated with the app side** — please coordinate before another field is assigned to this offset. |
| `RESEND_INTERFERENCE_MARGIN` (compile-time, `examples/*/MyMesh.cpp`) | Default `12` dB | Margin above the noise floor at which a resend is blocked (non-invasive LBT). |
| `RESEND_DEFERRAL_*` (compile-time) | `C0 1500`, `K 2`, `margin 40`, `cap 1500 + 3·airtime`, `jitter 100` | Cancel-window model, in milliseconds/airtime multiples (see `src/Dispatcher.h`). |
| `RESEND_FEEDBACK_ENTRIES`, `RESEND_FEEDBACK_MAX_MISSES` (compile-time) | `8`, `3` | Per-next-hop echo feedback: hops tracked, packets in a row without echo before a hop is reduced to one resend. |

## Implementation (core files)

- `src/Dispatcher.cpp` / `.h` – `resendPacket()`, `resendWindowFor()`, `isResendChannelActive()`, `getMaxResendAttempts()`, the send decision in `checkSend()`, pool-shedding skip, resend statistics, per-next-hop echo feedback.
- `src/Mesh.cpp` / `.h` – forwarding detection and resend cancellation in `onRecvPacket()` (generic DIRECT block + TRACE branch scan), `cancelPendingFinalHopResend()`, final-hop marking (`final_hop_ack_resend`, `no_retry`). A cancelled resend is released through `Dispatcher::releasePacket()`, which also ends its count at the busy channel.
- `src/Packet.cpp` / `.h` – cached packet hash (`hash`, `hash_hex`), `isRetryMatch()` (strictly downstream copies only; TRACE vs. hash-based), fields `sending_attempts` / `no_retry` / `final_hop_ack_resend`.
- `src/helpers/SimpleMeshTables.h` – dedicated ACK dedup table (`_acks[]`, 64 entries, keyed on CRC + attempt byte), so multi-ACK/resend duplicates do not evict the flood-dedup entries.
- `src/helpers/StaticPoolPacketManager.*` – `peek()` / `peekNextOutbound()` (non-consuming) and reset of `sending_attempts` / `no_retry` / `final_hop_ack_resend` / hash cache in `free()` (see below).
- `src/helpers/CommonCLI.*`, `docs/cli_commands.md`, `examples/*/MyMesh.*`, `src/helpers/CommonCLI.h` and `src/helpers/CompanionNodePrefs.h` (`NodePrefs`) – config knobs and persistence.

## Tests

`pio test -e native` — the test files pull the sources they exercise into their translation unit, no build-script changes needed:

- `test_packet_retry_match` – `isRetryMatch()`: downstream / upstream / same-level copies for normal packets and TRACE, final hop, hash cache follows the TRACE path length.
- `test_packet_queue` – `PacketQueue::peek()` vs. `get()`, priority, future entries, FIFO, `removeByIdx()`; pool reset in `free()`.
- `test_dispatcher_resend` – window formula, gate selection, one clock reading per send decision, the 4 s limit, the busy count of the packet at the head of the queue (empty queue, cancelled or preempted head, slot used again at once, clock wrap), `resendPacket()` rules, pool shedding, echo feedback (table behaviour and through the send path).
- `test_mesh_resend_cancel` – `Mesh::onRecvPacket()` with a real pool: upstream copy does not cancel, downstream copy cancels, final hop, TRACE, echo feedback. The final-hop resend cancelled by the destination's ACK: sent as flood or transport flood, zero-hop direct, relayed back through this relay; one resend per ACK; the forwarded ACK does not inherit the wait of the cancelled resend.
- `test_mesh_tables` – ACK dedup table: CRC + attempt byte, short ACKs, wrap-around, clear.

## Note: pool-reuse fix

`sending_attempts` and `final_hop_ack_resend` were originally zeroed only in the `Packet` constructor, **not** when the packet was returned to the pool (`free()`). A recycled pool slot thus kept a stale `sending_attempts >= getMaxResendAttempts()`, causing `resendPacket()` to skip the resend for every subsequent DIRECT packet routed through that slot. Symptom on hardware: resends work right after boot (fresh pool) but degrade to zero once the pool has turned over (~`pool_size` sends) — forwards kept working because they do not check `sending_attempts`. `StaticPoolPacketManager::free()` now resets the cached hash and all resend fields in that chokepoint.

## Status & scope

- Rebased on `upstream/dev`. Commits: simulator hooks, the resend feature, the TRACE resend fixes (found by @Kernel-Error, measured by @m0urs — see m0urs/MeshCore#25, m0urs/MeshCore#26), `set/get max.resend` in the companion CLI, the fixes from the review of 2026-12-02 (strictly downstream cancel, ACK table key, send decision without forced resend, hash cache, simulator-only `thread_local`, echo feedback for links that never echo), and the fixes from the review of 2026-12-04 (the busy count of a packet ends when it leaves the queue, an ACK sent as flood cancels the final-hop resend).
- Applies exclusively to **DIRECT/TRACE-routed** traffic. Flood traffic is unaffected.
- Only active when `max.resend > 0` (default `2`).
