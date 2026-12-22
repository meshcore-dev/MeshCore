# Packet format

## Version 1 packet format

Read the fields from left to right. The header tells you whether to read
the four transport bytes. The path length byte tells you where the payload
starts.

```text
[header] [transport codes, if present] [path length] [path] [payload]
```

| Field | Bytes | How to read it |
|---|---:|---|
| [Header](#header-format) | 1 | Extract the route, payload type and payload version. |
| [Transport codes](#multi-region-floods-and-sender-hop-limit) | 0 or 4 | For routes 0 and 3, read two little-endian 16-bit integers. |
| [Path length](#path-length-encoding) | 1 | Decode the entry count and the number of bytes per entry. |
| Path | 0–64 | Read exactly `count × entry_size` bytes. |
| [Payload](#payload-types) | 0–184 | All remaining bytes belong to the payload. Each type has its own length requirements. |

Hexadecimal values use `0x`. In packet examples each pair of hex digits is
one byte, in transmission order. Bit 0 is the least significant bit.

### Header format

The header is `VVPPPPRR`, with bit 7 on the left.

| Bits | Field | Decode |
|---|---|---|
| 0–1 | [Route type](#route-types) | `header & 0x03` |
| 2–5 | [Payload type](#payload-types) | `(header >> 2) & 0x0F` |
| 6–7 | [Payload version](#payload-versions) | `header >> 6` |

### Route types

| Value | Name | Routing | Transport codes |
|---|---|---|---|
| `0x00` | `ROUTE_TYPE_TRANSPORT_FLOOD` | Flood | Present |
| `0x01` | `ROUTE_TYPE_FLOOD` | Flood | Absent |
| `0x02` | `ROUTE_TYPE_DIRECT` | Direct | Absent |
| `0x03` | `ROUTE_TYPE_TRANSPORT_DIRECT` | Direct | Present |

A flood starts with an empty path. Each repeater appends its own hash before
transmitting. On a direct route the sender supplies the path and each
repeater removes its entry. Direct trace packets are a special case. They
carry the route in the payload and collect signal measurements in the path.

### Path length encoding

```text
count      = path_length & 0x3F
entry_size = (path_length >> 6) + 1
path_bytes = count * entry_size
```

The low six bits allow 0–63 entries. The high two bits select one, two or
three bytes per entry. Reject size code `0b11`, a path longer than 64 bytes,
or a path that runs past the end of the packet.

| Path length byte | Entries | Bytes per entry | Path bytes |
|---|---:|---:|---:|
| `0x00` | 0 | 1 | 0 |
| `0x05` | 5 | 1 | 5 |
| `0x45` | 5 | 2 | 10 |
| `0x8A` | 10 | 3 | 30 |

Firmware through v1.12.0 used one-byte path hashes and enforced the
[64-byte path and 184-byte payload limits](https://github.com/meshcore-dev/MeshCore/blob/e812632235274ffd2382adf5354168aec765d416/src/Dispatcher.cpp#L144).

### Payload types

The values below are the four bits extracted from the header. See
[Payload format](payloads.md) for the contents of each message.

| Value | Name | Contents |
|---|---|---|
| `0x00` | `PAYLOAD_TYPE_REQ` | Request |
| `0x01` | `PAYLOAD_TYPE_RESPONSE` | Response to a request or anonymous request |
| `0x02` | `PAYLOAD_TYPE_TXT_MSG` | Text message |
| `0x03` | `PAYLOAD_TYPE_ACK` | Acknowledgement |
| `0x04` | `PAYLOAD_TYPE_ADVERT` | Node advertisement |
| `0x05` | `PAYLOAD_TYPE_GRP_TXT` | Group text with an unverified sender name |
| `0x06` | `PAYLOAD_TYPE_GRP_DATA` | Group datagram |
| `0x07` | `PAYLOAD_TYPE_ANON_REQ` | Anonymous request |
| `0x08` | `PAYLOAD_TYPE_PATH` | Returned path |
| `0x09` | `PAYLOAD_TYPE_TRACE` | Route trace with signal measurements |
| `0x0A` | `PAYLOAD_TYPE_MULTIPART` | Part of a message sequence |
| `0x0B` | `PAYLOAD_TYPE_CONTROL` | Control or discovery data |
| `0x0C`–`0x0E` | Reserved | |
| `0x0F` | `PAYLOAD_TYPE_RAW_CUSTOM` | Application-defined bytes |

### Payload versions

Version bits `00` select payload version 1. Encrypted peer messages use
one-byte source and destination hashes and a two-byte MAC. The receiver
rejects reserved values `01`, `10` and `11`. The companion protocol version
is exchanged between the app and radio separately and does not appear in
the packet header.

## Multi-region floods and sender hop limit

Only `ROUTE_TYPE_TRANSPORT_FLOOD` uses the rules below. A sender can
select up to ten regions, including the primary. With a sender hop limit
(TTL) of 1–7, up to six regions fit. Limits of 8–63 apply to unscoped
floods and floods with a primary region only.

- **First word** (`transport_codes[0]`) holds the primary region code. Zero means unscoped and selects the repeater's wildcard policy.
- **Second word** (`transport_codes[1]`, called `W` below) tells the repeater whether a hop limit is present and how to check for additional regions.

A scoped flood already carries both words. Adding regions or a hop limit
costs no extra bytes. Adding a limit to an ordinary unscoped flood changes
the route from 1 to 0 and adds four bytes. Both direct routes ignore these
flood rules.

### Example packet

This acknowledgement targets `#north` and `#south` with a limit of three
repeater hops per path. The sender transmits ten bytes.

```text
0C       35 01      DA 2C       00          11 22 33 44
header   primary    second      path length payload
```

1. Header `0C` gives route 0, payload type 3 (ACK) and version bits 0.
2. The primary code for `#north` is `0x0135`. The second word is `0x2CDA`, or 11482.
3. Subtract 8193 to get 3289, which is `3 × 1024 + 217`. The hop limit is 3 and the compact filter code is 217.
4. Path length `00` means the payload begins immediately.

A repeater with path hash `A7` that matches only `#south` replaces the primary
with the code for `#south` and records its hop. The second word stays fixed.

```text
0C       1E E8      DA 2C       01          A7     11 22 33 44
header   primary    second      path length path   payload
```

### Decode the second word

| Decimal value of W | Sender limit | Region filter |
|---:|---|---|
| 0 | Absent | No extra regions |
| 1–8192 | Absent | Fingerprint |
| 8193–16384 | 0–7 hops | Extract the compact code `F` below |
| 16385–65225 | Absent | Equation |
| 65226–65287 | Reserved | Unused |
| 65288–65343 | 8–63 hops | No extra regions |
| 65344–65535 | Reserved | Unused |

For `8193 ≤ W ≤ 16384`, **subtract 8193 before splitting the bits**.

```text
v = W - 8193
H = v >> 10       # maximum repeater hops, 0–7
F = v & 0x03FF    # compact region filter, 0–1023
```

For limits through 7, encode `W = 8193 + H × 1024 + F`. Use `F = 0` when
there are no extra regions. On the wire, `W = 8193` allows zero repeats,
while `W = 0` imposes no limit. The [companion command](companion_protocol.md#10-set-flood-max-hops-0x43-protocol-v15)
uses zero to clear the override.

For limits of 8–63, encode `W = 0xFF00 + H`. Only words `0xFF08` through
`0xFF3F` use this format. Read `H` from the low byte and treat the filter
as empty. For example, a 12-hop limit is `0xFF0C`, transmitted as `0C FF`.
The first word still selects the primary region or zero for an unscoped flood.

### Forwarding at a repeater

**Check for a denial first.** For an unscoped flood, use the wildcard
policy. For a scoped flood, any denied region matching the current primary
or the public region filter stops forwarding. This takes precedence over
every allowed match, regardless of configuration order. Private regions
can match only the primary.

**Select the region.** For a scoped flood that passes the denial check,
the simple repeater prefers an exact primary match. If the primary is
unknown, it uses the first matching allowed public region. Without
either match it stops.

**Check the path.** A sender limit stops forwarding when the recorded
entry count reaches `H`. With `H = 3`, a repeater seeing 0, 1 or 2 entries
may forward. One seeing 3 stops. This limits each path independently and
still allows local delivery. Only repeater transmissions count.
Local hop, loop, path size and [region capacity](cli_commands.md#limit-multi-region-floods)
rules apply even on an exact match. The path can record at most 63 hops
with one-byte hashes, 32 with two-byte hashes or 21 with three-byte hashes.
A higher sender limit does not extend the path.

**Forward.** On a secondary match, the simple repeater replaces the first
word with that region's exact code. Downstream repeaters can no longer
identify the original primary from that word. The repeater keeps the
second word intact, appends its hash and transmits.

Legacy repeaters follow the current primary and ignore the sender limit.
An upgraded repeater must make the transition to a secondary region.
A route through legacy repeaters can exceed the requested limit. The
transport words do not affect duplicate detection. Drafts #4096 and #4110
used incompatible meanings for the second word.

### Derive the region code and filter input

For a public region, take the first 16 bytes of SHA-256 of its name,
including the leading `#` and excluding any terminating zero. For each
candidate key, compute one HMAC-SHA256 over the single decoded payload
type byte followed by the payload exactly as transmitted.

| Digest bytes, counting from 0 | Read as | Use |
|---|---|---|
| 0–1 | Little-endian unsigned 16-bit integer | Primary code. Map 0 to 1 and 65535 to 65534. |
| 2–5 | Little-endian unsigned 32-bit integer `h` | Input to the public region filter. |

The example uses HMAC input `03 11 22 33 44`. For `#south`, the digest
starts with `1E E8 48 C3 88 6C`. This gives primary code `0xE81E` and
`h = 0x6C88C348`. Its compact fingerprint is `1 + h % 500 = 217`.

Changing the type or payload changes the HMAC input. An accidental match
can repeat for identical messages, but a collision between two regions
on one message does not apply to all their traffic.

### Filter capacity and false matches

Read the **W** column for floods without a limit and the **F** column for
limits through 7. Limits of 8–63 always use the first row for capacity
checks. Capacity includes the primary. The sender tries the most
selective encoding first. A larger set can sometimes fit a smaller encoding,
so a repeater cannot infer the sender's exact key count.

| Capacity | W without TTL | False match without TTL | F with TTL 0–7 | False match with TTL 0–7 |
|---:|---:|---:|---:|---:|
| 1 | 0 | 0% | 0 | 0% |
| 2 | 1–8192 | 0.0122% (1 in 8,192) | 1–500 | 0.2% (1 in 500) |
| 3 | 16385–33676 | 0.763% (1 in 131) | 501–806 | 5.88% (1 in 17) |
| 4 | 33677–40915 | 5.26% (1 in 19) | 807–961 | 20% (1 in 5) |
| 5 | 40916–57019 | 9.09% (1 in 11) | 962–991 | 50% (1 in 2) |
| 6 | 57020–60924 | 20% (1 in 5) | 992–1023 | 50% (1 in 2) |
| 7 | 60925–62016 | 33.33% (1 in 3) | — | — |
| 8 | 62017–64203 | 33.33% (1 in 3) | — | — |
| 9 | 64204–64713 | 50% (1 in 2) | — | — |
| 10 | 64714–65225 | 50% (1 in 2) | — | — |

These are approximate probabilities for **one unrelated public key**.
A false match on an allowed region may cause an extra transmission.
A false match on a denied region blocks forwarding, even when the primary
is allowed. Checking more keys increases the chance of either outcome.
The primary code has a separate collision chance of about 1 in 65,536.

### Encode and check extra regions

A sender uses only the hashes of the extra regions. A repeater needs only
its own candidate hash and the received filter code.

**No extras.** Use code 0. No secondary key matches.

**Fingerprint.** Try `1 + h % N` for every extra. Use `N = 8192` without
a limit or `N = 500` with one.
If all results are identical, send that value. A repeater matches when its
own fingerprint equals the received code.

**Equation.** If the fingerprints differ, try the rows for the selected
profile in order. Each row defines a prime `q`, the maximum number of
coordinates `D` and a base to add to the encoded equation.

| Profile | Code range | q | D | Base |
|---|---:|---:|---:|---:|
| Without TTL | 16385–33676 | 131 | 2 | 16384 |
| Without TTL | 33677–40915 | 19 | 3 | 33676 |
| Without TTL | 40916–57019 | 11 | 4 | 40915 |
| Without TTL | 57020–60924 | 5 | 5 | 57019 |
| Without TTL | 60925–64203 | 3 | 7 | 60924 |
| Without TTL | 64204–65225 | 2 | 9 | 64203 |
| With TTL 0–7 | 501–806 | 17 | 2 | 500 |
| With TTL 0–7 | 807–961 | 5 | 3 | 806 |
| With TTL 0–7 | 962–1023 | 2 | 5 | 961 |

Read the first `D` base-`q` digits of each hash, least significant first.
For example, `x1 = h % q` and `x2 = floor(h / q) % q`. The goal is to
find one equation that holds for every selected hash. All arithmetic
in the equation is modulo `q`.

```text
a0 + a1*x1 + ... + a[d-1]*x[d-1] + x[d] = 0
```

**Sender.** Form one row `[1, x1, …, xD]` per extra. Use Gaussian elimination
to find the first column `x[d]` that is a linear combination of earlier
columns. Solve for the coefficients above, with the coefficient of `x[d]`
fixed at 1. If all columns are independent, try the next row of the table.

```text
rank = 0
for i from d-1 down to 0:
    rank = rank * q + a[i] + 1
code = base + rank
```

**Repeater.** Look up the code range, then recover the coefficients in
order. The number of recovered coefficients gives `d`.

```text
rank = code - base
while rank > 0:
    rank = rank - 1
    append (rank % q) to the coefficient list
    rank = floor(rank / q)
```

Evaluate the equation using the candidate hash. A zero result is a match.
For example, adding `#east` to the earlier packet gives `F = 668`.
Subtracting 500 and decoding rank 168 gives coefficients 14 and 8.
Both `#south` at `(1, 12)` and `#east` at `(10, 8)` satisfy
`14 + 8*x1 + x2 = 0 (mod 17)`.
