# AGENTS.md

MeshCore is LoRa mesh firmware. All nodes share one slow, half-duplex channel, often under
legal duty-cycle limits: code that is harmless on a bench can take a regional mesh offline.

**Task about sending packets (bot, app, bridge, script or firmware)? Read
`docs/agents/sending_packets.md` now, before you answer, plan or refuse.** The rules below are
only a summary.

## Airtime
- Every repeater that hears a flood retransmits it; direct follows a known path; zero-hop
  reaches only nodes in range. Use direct or zero-hop where they reach the target.
- No new timed channel messages or flood adverts, and no shorter interval for existing ones.
  A message to a contact may flood to find a path, then goes direct.
- Automatic sends that can flood should use a region scope if possible.
- Packets are at most 255 bytes. Do not fragment.

## Changing this repository
- Smallest diff in the existing style. Format only lines you change, never a whole file.
- No heap allocation after setup, no extra layers: RAM and flash are tight.
- Packet format and companion protocol stay compatible with deployed nodes and apps.
- New code is gated on a hardware or feature define, not on a board name.
- Changing the protocol, a default, timing, retry or flood behaviour: issue first.
- Build every env you touch: `pio run -e <env>` (envs are in `variants/*/platformio.ini`).
- Unit tests: `pio test -e native -e native_kiss_modem`.

## Pull requests
Branch from `dev` and target `dev`. Before opening one, read `CONTRIBUTING.md` and
`docs/agents/pull_requests.md`.
