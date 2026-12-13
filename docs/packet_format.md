# Packet Format

This document describes the MeshCore packet format.

- `0xYY` indicates `YY` in hex notation.
- `0bYY` indicates `YY` in binary notation.
- Bit 0 indicates the bit furthest to the right: `0000000X`
- Bit 7 indicates the bit furthest to the left: `X0000000`

## Version 1 Packet Format

This is the protocol level packet structure used in MeshCore firmware v1.12.0

```
[header][transport_codes(optional)][path_length][path][payload]
```

- [header](#header-format) - 1 byte
    - 8-bit Format: `0bVVPPPPRR` - `V=Version` - `P=PayloadType` - `R=RouteType`
    - Bits 0-1 - 2-bits - [Route Type](#route-types)
        - `0x00`/`0b00` - `ROUTE_TYPE_TRANSPORT_FLOOD` - Flood Routing + Transport Codes
        - `0x01`/`0b01` - `ROUTE_TYPE_FLOOD` - Flood Routing
        - `0x02`/`0b10` - `ROUTE_TYPE_DIRECT` - Direct Routing
        - `0x03`/`0b11` - `ROUTE_TYPE_TRANSPORT_DIRECT` - Direct Routing + Transport Codes
    - Bits 2-5 - 4-bits - [Payload Type](#payload-types)
        - `0x00`/`0b0000` - `PAYLOAD_TYPE_REQ` - Request (destination/source hashes + MAC)
        - `0x01`/`0b0001` - `PAYLOAD_TYPE_RESPONSE` - Response to `REQ` or `ANON_REQ`
        - `0x02`/`0b0010` - `PAYLOAD_TYPE_TXT_MSG` - Plain text message
        - `0x03`/`0b0011` - `PAYLOAD_TYPE_ACK` - Acknowledgment
        - `0x04`/`0b0100` - `PAYLOAD_TYPE_ADVERT` - Node advertisement
        - `0x05`/`0b0101` - `PAYLOAD_TYPE_GRP_TXT` - Group text message (unverified)
        - `0x06`/`0b0110` - `PAYLOAD_TYPE_GRP_DATA` - Group datagram (unverified)
        - `0x07`/`0b0111` - `PAYLOAD_TYPE_ANON_REQ` - Anonymous request
        - `0x08`/`0b1000` - `PAYLOAD_TYPE_PATH` - Returned path
        - `0x09`/`0b1001` - `PAYLOAD_TYPE_TRACE` - Trace a path, collecting SNR for each hop
        - `0x0A`/`0b1010` - `PAYLOAD_TYPE_MULTIPART` - Packet is part of a sequence of packets
        - `0x0B`/`0b1011` - `PAYLOAD_TYPE_CONTROL` - Control packet data (unencrypted)
        - `0x0C`/`0b1100` - reserved
        - `0x0D`/`0b1101` - reserved
        - `0x0E`/`0b1110` - reserved
        - `0x0F`/`0b1111` - `PAYLOAD_TYPE_RAW_CUSTOM` - Custom packet (raw bytes, custom encryption)
    - Bits 6-7 - 2-bits - [Payload Version](#payload-versions)
        - `0x00`/`0b00` - v1 - 1-byte src/dest hashes, 2-byte MAC
        - `0x01`/`0b01` - v2 - Future version (e.g., 2-byte hashes, 4-byte MAC)
        - `0x02`/`0b10` - v3 - Future version
        - `0x03`/`0b11` - v4 - Future version
- `transport_codes` - 4 bytes (optional)
    - Only present for `ROUTE_TYPE_TRANSPORT_FLOOD` and `ROUTE_TYPE_TRANSPORT_DIRECT`
    - `transport_code_1` - 2 bytes - `uint16_t` - calculated from region scope
    - `transport_code_2` - 2 bytes - `uint16_t` - reserved
- `path_length` - 1 byte - Encoded path metadata
    - Bits 0-5 store path hash count / hop count (`0-63`)
    - Bits 6-7 store path hash size minus 1
        - `0b00`: 1-byte path hashes
        - `0b01`: 2-byte path hashes
        - `0b10`: 3-byte path hashes
        - `0b11`: reserved / unsupported
- `path` - `hop_count * hash_size` bytes - Path to use for Direct Routing or flood path tracking
    - Up to a maximum of 64 bytes, defined by `MAX_PATH_SIZE`
    - Effective byte length is calculated from the encoded hop count and hash size, not taken directly from `path_length`
    - v1.12.0 firmware and older only handled legacy 1-byte path hashes and dropped packets whose path bytes exceeded [64 bytes](https://github.com/meshcore-dev/MeshCore/blob/e812632235274ffd2382adf5354168aec765d416/src/Dispatcher.cpp#L144)
- `payload` - variable length - Payload Data
    - Up to a maximum 184 bytes, defined by `MAX_PACKET_PAYLOAD`
    - Generally this is the remainder of the raw packet data
    - The firmware parses this data based on the provided Payload Type
    - v1.12.0 firmware and older drops packets with `payload` sizes [larger than 184](https://github.com/meshcore-dev/MeshCore/blob/e812632235274ffd2382adf5354168aec765d416/src/Dispatcher.cpp#L152)

### Packet Format

| Field           | Size (bytes)                     | Description                                                     |
|-----------------|----------------------------------|-----------------------------------------------------------------|
| header          | 1                                | Contains routing type, payload type, and payload version        |
| transport_codes | 4 (optional)                     | 2x 16-bit transport codes (if ROUTE_TYPE_TRANSPORT_*)           |
| path_length     | 1                                | Encodes path hash size in bits 6-7 and hop count in bits 0-5    |
| path            | up to 64 (`MAX_PATH_SIZE`)       | Stores `hop_count * hash_size` bytes of path data if applicable |
| payload         | up to 184 (`MAX_PACKET_PAYLOAD`) | Data for the provided Payload Type                              |

> NOTE: see the [Payloads](./payloads.md) documentation for more information about the content of specific payload types.

### Header Format

Bit 0 means the lowest bit (1s place)

| Bits | Mask   | Field           | Description                      |
|------|--------|-----------------|----------------------------------|
| 0-1  | `0x03` | Route Type      | Flood, Direct, etc               |
| 2-5  | `0x3C` | Payload Type    | Request, Response, ACK, etc      |
| 6-7  | `0xC0` | Payload Version | Versioning of the payload format |

### Route Types

| Value  | Name                          | Description                      |
|--------|-------------------------------|----------------------------------|
| `0x00` | `ROUTE_TYPE_TRANSPORT_FLOOD`  | Flood Routing + Transport Codes  |
| `0x01` | `ROUTE_TYPE_FLOOD`            | Flood Routing                    |
| `0x02` | `ROUTE_TYPE_DIRECT`           | Direct Routing                   |
| `0x03` | `ROUTE_TYPE_TRANSPORT_DIRECT` | Direct Routing + Transport Codes |

### Path Length Encoding

`path_length` is not a raw byte count. It packs both hash size and hop count:

| Bits | Field          | Meaning                        |
|------|----------------|--------------------------------|
| 0-5  | Hop Count      | Number of path hashes (`0-63`) |
| 6-7  | Hash Size Code | Stored as `hash_size - 1`      |

Hash size codes:

| Bits 6-7 | Hash Size | Notes                         |
|----------|-----------|-------------------------------|
| `0b00`   | 1 byte    | Legacy / default mode         |
| `0b01`   | 2 bytes   | Supported in current firmware |
| `0b10`   | 3 bytes   | Supported in current firmware |
| `0b11`   | 4 bytes   | Reserved / invalid            |

Examples:

- `0x00`: zero-hop packet, no path bytes
- `0x05`: 5 hops using 1-byte hashes, so path is 5 bytes
- `0x45`: 5 hops using 2-byte hashes, so path is 10 bytes
- `0x8A`: 10 hops using 3-byte hashes, so path is 30 bytes

### Payload Types

| Value  | Name                      | Description                                  |
|--------|---------------------------|----------------------------------------------|
| `0x00` | `PAYLOAD_TYPE_REQ`        | Request (destination/source hashes + MAC)    |
| `0x01` | `PAYLOAD_TYPE_RESPONSE`   | Response to `REQ` or `ANON_REQ`              |
| `0x02` | `PAYLOAD_TYPE_TXT_MSG`    | Plain text message                           |
| `0x03` | `PAYLOAD_TYPE_ACK`        | Acknowledgment                               |
| `0x04` | `PAYLOAD_TYPE_ADVERT`     | Node advertisement                           |
| `0x05` | `PAYLOAD_TYPE_GRP_TXT`    | Group text message (unverified)              |
| `0x06` | `PAYLOAD_TYPE_GRP_DATA`   | Group datagram (unverified)                  |
| `0x07` | `PAYLOAD_TYPE_ANON_REQ`   | Anonymous request                            |
| `0x08` | `PAYLOAD_TYPE_PATH`       | Returned path                                |
| `0x09` | `PAYLOAD_TYPE_TRACE`      | Trace a path, collecting SNR for each hop    |
| `0x0A` | `PAYLOAD_TYPE_MULTIPART`  | Packet is part of a sequence of packets      |
| `0x0B` | `PAYLOAD_TYPE_CONTROL`    | Control packet data (unencrypted)            |
| `0x0C` | reserved                  | reserved                                     |
| `0x0D` | reserved                  | reserved                                     |
| `0x0E` | reserved                  | reserved                                     |
| `0x0F` | `PAYLOAD_TYPE_RAW_CUSTOM` | Custom packet (raw bytes, custom encryption) |

### Payload Versions

| Value  | Version | Description                                      |
|--------|---------|--------------------------------------------------|
| `0x00` | 1       | 1-byte src/dest hashes, 2-byte MAC               |
| `0x01` | 2       | Future version (e.g., 2-byte hashes, 4-byte MAC) |
| `0x02` | 3       | Future version                                   |
| `0x03` | 4       | Future version                                   |

## Multi-region floods

Word 0 keeps the 16-bit legacy transport code of the primary region. Word 1
selects additional public regions. Both are little-endian. A single scoped
flood still has word 1 zero. There is no extra packet, header byte or loss of
path capacity. More participating relays can still increase total airtime.

Old repeaters ignore word 1. An upgraded simple repeater prefers an allowed
exact match. Otherwise it takes the first allowed public match in map order
and replaces word 0 with that region's exact code. Word 1 stays fixed.
Thus old A relays can reach an upgraded B relay, which can reach old B relays.
A relay allowing both keeps A. An all-legacy boundary cannot switch codes.
Include A in the filter too if that branch must return to A after handoff.
Replies select their own scopes. Private regions require exact matches.
A zero primary still uses wildcard policy only.

### Encoding

Use HMAC-SHA256 with the region's 16-byte key over the payload type byte
followed by the transmitted payload. Bytes 0–1 give the existing code with
reserved values remapped. Read bytes 2–5 as an unsigned little-endian integer
h. Each relay already computes this digest. A changed message reshuffles the
points, while copies of the same message agree regardless of path.

Try the following rows in order. The first successful row determines the
format. No count, list of known regions or separate format bits are needed.

| Word 1 (decimal) | Encoding | Max dimensions d | Match rate per unrelated key |
| --- | --- | ---: | ---: |
| 0 | No extras | | 0 |
| 1–16384 | 1 + (h mod 16384) | | 1 in 16,384 |
| 16385–33676 | q = 131 | 2 | 1 in 131 |
| 33677–40915 | q = 19 | 3 | 1 in 19 |
| 40916–57019 | q = 11 | 4 | 1 in 11 |
| 57020–60924 | q = 5 | 5 | 1 in 5 |
| 60925–64203 | q = 3 | 7 | 1 in 3 |
| 64204–65225 | q = 2 | 9 | 1 in 2 |
| 65226–65535 | Reserved, no secondary match | | 0 |

Use the 14-bit fingerprint if all extra keys have the same low 14 bits.
Otherwise, for each prime q, take the first d base-q digits of h, least
significant first, as coordinates x1 through xd. Find the smallest k ≤ d
where every intended point satisfies the same equation

```
a0 + a1*x1 + ... + a(k-1)*x(k-1) + xk = 0  (mod q)
```

The sender uses Gaussian elimination on rows [1, x1, ..., xd]. The first
dependent column gives k. With n points, n+1 columns guarantee a solution,
even for coincident points. Relays only evaluate the decoded equation.
Exactly one value of xk works for each prefix, giving a match rate of 1/q
up to the tiny bias from converting a 32-bit integer to base q.

Start rank at 0. For j from k−1 down to 0, set rank = rank × q + aj + 1.
Add rank to the previous row's last word. To decode, subtract that offset,
then repeatedly decrement the positive rank and divide by q. The remainders
are a0, a1, ... in order. Stop when the quotient reaches 0.

For type `05` and payload `hello`, primary `#alpha` gives `0x071a`.
The additional regions `#bravo` and `#charlie` map to (126,117) and (37,4)
modulo 131. Both satisfy 68 + 37*x1 + x2 = 0. Rank 5047 gives word
`0x53b7` and the four bytes on air are `1a 07 b7 53`.

### Tradeoffs

A row costs q + q² + ... + qᵈ words. For example, 17,292 words cover every
pair at about 1 in 131. This is close to the best possible worst case for
that budget. If each word accepts at most a fraction p of keys, N words
cover at most N × p² of all pairs. Covering all pairs requires p ≥ 1/√N.
Two packed 8-bit fingerprints give about 1 in 128 and need 32,896 unordered
pairs including duplicates. A 15-bit singleton would leave too little room
for the 1-in-11 row for four extras.

Measured per unrelated key over one million messages per list size, excluding
legacy primary collisions (about 1 in 65,536). The filter can fit more points
than its dimension by chance. The comparison uses the expected rate for a
16-bit Bloom filter with four distinct bits per extra region.

| Total regions | Extras | Measured | Frequency | Bloom |
| ---: | ---: | ---: | ---: | ---: |
| 2 | 1 | 0.0058% | 1 in 17,241 | 1 in 1,820 |
| 3 | 2 | 0.7605% | 1 in 131 | 1 in 46 |
| 4 | 3 | 5.2063% | 1 in 19.2 | 1 in 11.3 |
| 5 | 4 | 8.8898% | 1 in 11.2 | 1 in 5.2 |
| 6 | 5 | 18.8397% | 1 in 5.3 | 1 in 3.2 |
| 7 | 6 | 29.8970% | 1 in 3.3 | 1 in 2.3 |
| 8 | 7 | 32.6254% | 1 in 3.1 | 1 in 1.8 |
| 9 | 8 | 42.4295% | 1 in 2.4 | 1 in 1.5 |
| 10 | 9 | 47.3107% | 1 in 2.1 | 1 in 1.4 |

The sample used type `05`, four-byte little-endian payloads 0 through 999999,
the first n public regions starting at `#b` through `#j`, and query `#a`.
Each extra allowed key gives a relay another chance to match. A false match
can propagate through legacy relays after handoff. Use the
[region limit](cli_commands.md#limit-multi-region-floods) to exclude broad
filters. This encoding and a Bloom interpretation of word 1 cannot coexist
on the same upgraded network without a version indicator.
