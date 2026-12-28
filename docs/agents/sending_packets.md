# Sending packets on a MeshCore mesh

Applies to any software that makes a MeshCore node transmit: firmware, companion apps, bots,
bridges, scripts. File paths are in the MeshCore repository.

All nodes share one slow channel, often with a legal duty-cycle limit. While one transmits,
nobody near it can receive anything else.

## What a packet costs
- Flood: every repeater that hears it retransmits it once, within its hop limits. One flood
  on a 40-repeater mesh is up to 40 more transmissions. Channel messages always flood,
  private channels included.
- Direct: follows a stored path; only the repeaters on it retransmit. The path is learned
  from the first flood and the reply to it (`docs/faq.md` 5.4).
- Zero-hop: heard only by nodes in range, never retransmitted. Cheapest.
- A packet is at most 255 bytes, its payload 184 including encryption overhead
  (`src/MeshCore.h`). Shorter is better. Do not fragment: move bulk data out of band.

| To reach                               | Send                                   |
|----------------------------------------|----------------------------------------|
| nodes in radio range                   | zero-hop                               |
| a contact with a known path            | direct                                 |
| a contact with no path or a broken one | flood to find a path, then direct      |
| a channel                              | flood, on a user action, never a timer |

The firmware itself floods path returns, and floods ACKs, replies, room posts and sensor
alerts when it has no path to the contact. Leave that as it is, and do not add to it.

## Messages to a contact: flood once, then direct
The companion firmware stores the path from the reply and sends direct from then on. App code
has to handle the ACK and must not undo the path. In Python use
`mc.commands.send_msg_with_retry` from `meshcore_py` with `max_attempts=5, flood_after=4`.
Otherwise:
- The reply to a send (`0x06`) gives the route (1 = flood, 0 = direct), the expected ACK and a
  timeout. Wait for `0x82` with that ACK until the timeout. Each try has its own ACK: keep
  them all, and stop as soon as any one arrives, even late.
- One message floods at most twice. Check the route in every reply and count the floods.
- No path, so the first try floods: with no ACK, flood once more, then drop this message and
  wait before the next one.
- Path known, so the first try is direct: with no ACK, make 4 direct tries in total, reset the
  path (`CMD_RESET_PATH`), flood once, then drop this message and wait before the next one.
- Every try uses the same timestamp and the next attempt number, from 0.
- Never reset a path automatically before a send without trying the saved path.
- Channels have no ACK and no path, so they never become direct. For regular data to known
  people, message them as contacts instead.

## Automatic sends use a region scope
Repeaters forward a scoped flood only where the admin has added and allowed that region.
Unscoped floods go everywhere that does not block them.
- Set a scope for anything automatic that can flood: timed messages, bot replies, bridges.
  Best is a scope of its own, such as `#weather-bot`, which admins can allow or block alone.
  Otherwise use the local region. Ask the human for the name.
- Python: `mc.commands.set_flood_scope("#name")`. JavaScript: `setFloodScope(key)`, where the
  key is the first 16 bytes of SHA-256 of `#name`. Set it after every connect: a node restart
  clears it.
- A bot should reply in the scope the request came in, if it is known.
- A new scope is not forwarded until repeater admins add it (`region put <name>`). Tell the
  human that. Never fall back to unscoped because a send did not arrive.

## Rules
- Send on a user action. Anything on a timer goes to a contact or zero-hop, never to a
  channel, has a minimum interval and random jitter, and keeps its last-sent time across
  restarts. Ask the human for the interval; do not invent one.
- Use what you already hear (adverts, paths, RX log) before asking. Cache contacts, paths and
  status. Query a node on demand, never every node in a loop (status, telemetry, trace).
- Cap every retry with a count and backoff. Stop on a failed admin login.
- Bots: rate-limit replies and drop those over the cap; never answer yourself, another bot,
  or your own echo.
- Drop a queued send that has gone stale instead of sending it late.
- Bridging MQTT, internet or another mesh onto RF should be avoided fully, or at least be
  opt-in, heavily filtered and rate-limited.
- Channel data types: use `FF00`-`FFFF` while developing, and register a range in
  `docs/number_allocations.md` before release. Do not invent packet payload types.
- Use path hashes of at least 2 bytes. 1 byte is discouraged: many repeaters share the same
  ID. Set mode 1 (2 bytes) or 2 (3 bytes) with `mc.commands.set_path_hash_mode(1)` in Python
  or `CMD_SET_PATH_HASH_MODE` (61). The node saves it, so ask the human first, and tell them
  that repeaters older than 1.14 drop these packets.
- Radio presets, regions and repeater limits (`flood.max`) are set by people, not code.
  Do not change or work around them.
- Test on a bench, on a frequency or a region scope the local mesh does not use. Without
  that, a test channel floods the whole mesh.

## Before writing it
Answer: what does it send, by which route, how often, does it grow with node count, can its
own packets trigger it, and what happens when 100 copies on one mesh restart at once? If you
cannot answer, stop and ask the human.
