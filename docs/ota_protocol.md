# MeshCore OTA — `.mota` container & LoRa protocol

This is the **single source of truth** for MeshCore's over-the-air firmware update system ("mOTA"). It is
written for developers who want to implement an interoperable peer (server, fetcher, relay, or host tool)
in another codebase or project. Everything below is implemented and hardware-verified in this repository;
where a section names a source file, that file is the authoritative reference for byte-level details.

> **Just want to update your node?** See the plain-language [OTA user guide](ota_user_guide.md) — this
> document is the technical/wire specification.

**Design goals**

- Distribute firmware over LoRa as a **self-verifying, resumable, BitTorrent-style block transfer** that
  survives reboots and never auto-applies without explicit consent.
- **Trustless transport / relay:** any node may carry or relay any block; integrity is content-addressed
  against a signed merkle root, so a relay need not be trusted and never needs the signing keys.
- **Lowest priority, always:** OTA traffic is enqueued behind all mesh traffic — "eventually upgradable".
  A busy node delays OTA indefinitely rather than competing with real traffic.
- **Portable:** the engine (`src/helpers/ota/OtaManager`) is Arduino/radio/crypto-free and host-testable,
  so the same logic drives a device, a simulation, or a third-party implementation.

**Source map** (all under `src/helpers/ota/` unless noted)

| Concern | File |
|---|---|
| Constants, enums, flags | `OtaFormat.h` |
| Container/manifest parse | `MotaContainer.{h,cpp}` |
| Merkle tree + proofs | `MerkleTree.{h,cpp}` |
| EndF self-identity | `FirmwareInfo.{h,cpp}` |
| Wire message codec | `OtaProtocol.{h,cpp}` |
| Session engine (serve+fetch+discovery, seeding policy) | `OtaManager.{h,cpp}` |
| Multi-mota / folder relay | `OtaSource.h`, `MotaSourceSerial.{h,cpp}`, `SeederLink.{h,cpp}`, `MotaSeederProto.h` |
| Staging stores | `OtaStore.h`, `OtaStoreFlashNrf52.*`, `OtaStoreFlashEsp32.*` |
| Apply | `OtaApply.*`, `OtaFlashLayout_nrf52.h`, `OtaBlInfo.h`, bootloader `Adafruit_nRF52_Bootloader_OTAFIX` |
| Mesh glue (the only place the engine meets the mesh) | `OtaMesh.cpp`, `OtaMeshHooks.inc` |
| Settings persistence | `OtaConfig.{h,cpp}` (§9.1) |
| Device glue (CLI/context/policy gates) | `OtaCli.cpp`, `OtaContext.{h,cpp}` |
| WiFi helpers (ESP32 WiFi companion) | `OtaWifi.{h,cpp}` |
| Build enablement | `tools/mota/pio_ota.py`, `tools/mota/ota_enable.py`, `tools/mota/ota_boards.txt` (§14) |
| Host tooling | [`motatool`](https://github.com/vk496/motatool) (standalone Rust CLI: build/verify/inspect/serve); `tools/mota/` (Python reference lib `motalib.py` + build/test glue) |

---

## 1. Conventions

- **Endianness:** all multi-byte integers are little-endian unless stated.
- **Hashes (multihash):** the hash family is declared once per manifest via `hash_algo` =
  `0x12` = **SHA-256** (the [multihash](https://github.com/multiformats/multihash) code for sha2-256).
  Truncations used:
  - `sha2-256:4` — first 4 bytes of the SHA-256 digest. Merkle leaves, internal nodes, root, proofs,
    `manifest_id`, and the discovery `set_digest`.
  - `sha2-256:8` — first 8 bytes. Base-firmware identity (`base_hash`, `EndF.body_hash`).
  - `sha2-256:32` — full digest. The image security anchor (`image_hash`).
  Digests are stored **bare** (just the truncated bytes); the family is implied by `hash_algo`.
- **Signatures:** Ed25519 (RFC 8032), 64-byte detached signature, 32-byte public key.

**Reference constants** (`OtaFormat.h`):

| Name | Value | ASCII / note |
|---|---|---|
| Container `MAGIC` | `6D 4F 54 41` | `mOTA` |
| Container `TRAILER` | `76 6B 34 39 36` | `vk496` |
| `EndF` marker | `45 6E 64 46` | `EndF` |
| `hash_algo` (sha2-256) | `0x12` | multihash code |
| `format_ver` | `0x02` | this spec |
| `approval` = not approved | `FF FF FF FF` | erased NOR word |
| `approval` = approved | `41 50 52 56` | `APRV` |
| `MFLAG_FULL` | `0x01` | flags bit0 |
| `MFLAG_SIGNED` | `0x02` | flags bit1 |
| `CODEC_FULL` / `_SEQUENTIAL` / `_INPLACE` | `0` / `1` / `2` | §5 |
| `PAYLOAD_TYPE_OTA` | `0x0C` | MeshCore packet type (`OtaMeshHooks.inc`, `#ifndef`-guarded so it can be overridden) |
| `MAX_PACKET_PAYLOAD` | `184` | usable bytes per packet (`src/MeshCore.h`) |
| Default block size | `1024` | `block_size_log2 = 0x0A` |
| OTA TX priority | `250` | lowest (`OTA_TX_PRIORITY`, `OtaMesh.cpp`) |

---

## 2. Firmware image & the `EndF` trailer

Every OTA-capable build appends a fixed **56-byte** `EndF` trailer to its flashed image so a running node
can discover its own size **and self-describing identity** on any MCU (no linker symbols needed). Every
field is always present at a constant offset. Implemented by `FirmwareInfo.cpp`; appended at build time by
`tools/mota/pio_endf.py` (post-build hook, wired once per platform base — §14).

```
flashed image = BODY (image bytes) || EndF trailer
EndF trailer (fixed 56 bytes):
  off 0   4   "EndF"        45 6E 64 46
  off 4   4   body_len      uint32 LE — length of BODY (excludes the whole trailer)
  off 8   8   body_hash     sha2-256:8 of BODY
  off 16  4   fw_version    uint32 LE, packed MAJOR<<24|MINOR<<16|PATCH<<8|pre  (0 = unknown)
  off 20  4   target_id     uint32 LE — sha2-256:4(pio_env): hardware + role + partition (fetch routing)
  off 24  32  hw_id         NUL-padded ASCII hardware tag (brick-safety), e.g. "RAK4631" ("" = unknown)
```

- **Self-describing identity.** `pio_endf.py` computes `target_id` from the PlatformIO env name itself,
  `hw_id` from `MOTA_HW_ID` (injected by the build pre-script, §14), and `fw_version` from
  `FIRMWARE_VERSION`. The device reads them back (`ota_self_firmware()`), so a node's advertised
  identity is correct regardless of how it was built — and the packaging tool reads them straight from a raw
  `.bin` (no `--target-env`/`--fw-version` flags, no reliance on filenames; §9, §13). A dev build with no
  dotted version simply carries `fw_version = 0` / empty `hw_id` (= unknown) — still a full 56-byte trailer.
- **Size discovery:** scan the app region from its start for an `EndF` marker whose stored `body_len` equals
  the marker's own offset (the trailer sits immediately after a body of that length; on nRF52 the body hash
  must verify too, which rules out a coincidental marker or a staged `.mota` further up). The BODY is
  `[0, body_len)`, the trailer is always 56 bytes. See `ota_self_firmware()` / `find_self_firmware()`.
- **nRF52 app base.** The app region starts right after the MBR page and the SoftDevice: `0x1000 +
  SD_FLASH_SIZE` taken from the SoftDevice headers of the build — `0x26000` for S140 v6, `0x27000` for v7.
  `ota_self_firmware()` cross-checks that value against where the linker placed the vector table
  (`__isr_vector`); on a mismatch it reports "no firmware", so every stage/apply path refuses.
- **Delta base matching:** a node's `body_hash` is read directly from its own `EndF`; a delta's `base_hash`
  (§5) must equal it. `body_hash` is over BODY only.
- **No circularity:** `EndF` hashes only the BODY, never itself.

The "reconstructed image" referenced by the manifest is the full `BODY || EndF` (what gets flashed).

> **Implementer note:** the bootloader (and any non-Arduino consumer) MUST locate the body extent by
> scanning for `EndF`, never by trusting a stored size — see the bootloader contract in §12.

---

## 3. The `.mota` container

The distributed form (host-built, wire-transferred). Parsed by `mota_parse()` in `MotaContainer.cpp`.

```
off            size   field
0              4      MAGIC = 6D 4F 54 41
4              4      MOTA_TOTAL_SIZE  uint32 LE — total container bytes (incl. manifest, leaves[],
                                       payload, trailer). Lets a node pre-reserve staging and compute
                                       write_start = staging_region_end − MOTA_TOTAL_SIZE.
8              M      MANIFEST         (§4; M = 197 fixed + leaves[], 4*BC; no length field — BC from payload_size)
8 + M          P      PAYLOAD          (payload_size bytes; delta or full image)
8 + M + P      5      TRAILER = 76 6B 34 39 36
```

`MOTA_TOTAL_SIZE = 4 + 4 + M + P + 5`. The manifest `M` **includes** `leaves[]`; the manifest-minus-leaves
prefix (`mfl`, sent over the wire as `OTA_MANIFEST`) is `[8, leaves_off)`.

**Staged (in-flash) form.** Written bottom-aligned so `TRAILER` ends at `staging_region_end`. Identical
bytes, except the device mutates two regions in place (both NOR-safe, no re-erase): the `leaves[]` slots
(filled as blocks arrive — §7) and the 4-byte `approval` field (on owner consent — §4.2). Everything else
is immutable.

---

## 4. The manifest

**Fixed layout.** Every field sits at a constant offset and is always present — `base_hash`,
`signer_pubkey` and `signature` are zero-filled when not applicable (a full image / an unsigned container).
Only `leaves[]` is variable (one 4-byte hash per block). So the manifest-minus-leaves (`mfl`) is **always
197 bytes** and the parser is plain offset reads — no conditionals. Parsed by `mota_parse_manifest()`.

```
off  size   field            notes
0    1      format_ver       = 0x02
1    1      flags            bit0 FULL (0=delta/partial, 1=full image); bit1 SIGNED; bits2-7 reserved 0
2    1      hash_algo        0x12 = sha2-256
3    4      target_id        device/arch/role discriminator (§9)
7    4      fw_version       MAJOR<<24 | MINOR<<16 | PATCH<<8 | pre   (comparable uint32)
11   4      image_size       size of the reconstructed image (BODY||EndF)
15   4      payload_size     PAYLOAD bytes in this container
19   1      block_size_log2  e.g. 0x0A = 1024
20   4      merkle_root      sha2-256:4 over PAYLOAD blocks (§6) — also the manifest_id
24   32     image_hash       sha2-256:32 of the reconstructed image — SECURITY anchor
56   1      codec_id         0=full/raw, 1=detools-sequential, 2=detools-in-place
57   32     hw_id            NUL-padded ASCII hardware tag (e.g. "RAK4631"); same tag => bootable-compatible.
                             SIGNED. Applier refuses a mismatch (brick-safety); empty on either side = skip.
89   8      base_hash        sha2-256:8 of the BASE image's BODY (== that build's EndF.body_hash). 0 if FULL.
97   32     signer_pubkey    Ed25519 public key. 0 if not SIGNED.
129  64     signature        Ed25519 over manifest[0, 129). 0 if not SIGNED.
193  4      approval         FF FF FF FF = not approved; 41 50 52 56 ("APRV") = approved
--- end of manifest-minus-leaves: mfl = 197 (constant); leaves_off = 8 + 197 = 205 in the container ---
197  4*BC   leaves[]         BC = ceil(payload_size / 2^block_size_log2). sha2-256:4 each (the only variable field)
```

The signature always covers `manifest[0, 129)` (the head + `base_hash` + `signer_pubkey`). `approval` is
outside the signed region so it can be flipped in place on consent without breaking the signature.

Manifest-minus-leaves size (`mfl`) is a constant **197 bytes** for every container (full or delta, signed
or unsigned). At 197 bytes the manifest exceeds one packet, so `OTA_MANIFEST` is always sent multi-fragment
(§8.4, 2 fragments) and reassembled by the fetcher.

### 4.1 Signed region

`signature` covers manifest bytes `[0, 129)` — the head + `base_hash` + `signer_pubkey`. It does **not**
cover `approval` or `leaves[]`:

- `leaves[]` are verified against the signed `merkle_root` (§6), so they need no separate signature.
- `approval` is device-local consent (§4.2), deliberately outside the signature.

### 4.2 The `approval` field

- Distributed and **forced on ingest** to `FF FF FF FF` (a peer can never pre-approve).
- On nRF52 the local owner's `ota install` (alias `applydelta`) writes `41 50 52 56` (`"APRV"`) once every
  apply gate has passed (§12) — a single NOR-safe write (only clears bits from the erased word). Any
  partial/other value reads as not-approved (fail-safe). (ESP32 applies in-firmware and does not use it.)
- Bound to this image (lives in this `.mota`'s manifest, re-erased when a new `.mota` is staged).
- A **consent** marker, not a security primitive. Authenticity = `signature` + `image_hash` + `hw_id`.

---

## 5. Payload, codecs & delta base

`PAYLOAD` is either the full reconstructed image (`FULL`) or a delta (`!FULL`).

| `codec_id` | Meaning | Used by |
|---|---|---|
| 0 | full / raw | PAYLOAD = reconstructed image (`BODY‖EndF`). ESP32 A/B (and any board for a full image). |
| 1 | detools **sequential** | random read of base + sequential write of result → ESP32 A→B inactive slot. |
| 2 | detools **in-place** | bounded scratch; rewrites the app region in place → nRF52 single-slot. |

For deltas, `base_hash` = the base build's `EndF.body_hash` (sha2-256:8 of its BODY). A node applies a
delta only if `base_hash` matches its own `EndF.body_hash`. After applying, the result MUST hash
(sha2-256:32) to `image_hash` before it is booted — the hard security gate.

**A fetcher only requests firmware it can apply.** Each node declares the codec(s) it can apply
(`set_apply_codec`/`set_apply_codec2`): ESP32 accepts `full` + `sequential` (+ `in-place`), nRF52 accepts
`full` + `in-place`. `CODEC_FULL` is always acceptable at the codec level, but an nRF52 node refuses a
*full* image at the manifest gate (§9.2): a single-slot device can only apply an in-place delta, and a full
image would not fit to stage. A `.mota` with an unsupported codec is rejected at discovery time, before any
blocks are requested.

Compression is internal to the detools patch and must be supported by the applier. Patches are produced by
**detools 0.53.0** (`tools/mota` → `detools.create_patch`) and decoded on-device by detools' embeddable C
decoder, vendored verbatim at `src/helpers/ota/detools/` (see its `README.meshcore.txt`). That build
enables only the self-contained `NONE` + `CRLE` compressions (no malloc/liblzma/heatshrink), so MeshCore
deltas use `--compression crle`. **Do not reimplement the codec** — use the vendored decoder.

---

## 6. Merkle tree (sha2-256:4)

Verifies each PAYLOAD block against the signed `merkle_root` **before** the whole payload exists, so
corruption/forgery is localized to a block. Implemented in `MerkleTree.cpp`.

- **Blocks:** PAYLOAD splits into `BC = ceil(payload_size / B)` blocks, `B = 2^block_size_log2` (default
  1024). The last block is its real length (**no zero padding**).
- **Leaf:** `leaves[i] = sha2-256:4( block_i_bytes )`.
- **Internal node:** `node = sha2-256:4( left ‖ right )` (4+4 input bytes).
- **Odd level:** an odd count promotes the **last node unchanged** to the next level (no duplication).
- **Root:** reduce until one node remains. `BC == 1` → root = `leaves[0]`. `BC == 0` is invalid.

> **Residual limitation (format unchanged).** Leaves, nodes and the root are only 4 bytes (`sha2-256:4`), so
> the merkle tree is an integrity and transport check, not a collision-resistant one: it cheaply localizes
> corruption and rejects casual forgery of a block, but it does not by itself bind the payload against a
> deliberate attacker. The strong check is the 32-byte `image_hash` (`sha2-256:32`) of the reconstructed
> image, which is verified after decode and before anything boots (§5, §12) — and, for signed images, the
> Ed25519 signature over the manifest that carries it. Implementers must not treat a passing merkle proof as
> proof of authenticity.

### 6.1 Proofs

A proof for block `i` is the ordered list of sibling digests from leaf to root. Promoted levels contribute
**no** element. Verification (needs `BC` to know the tree shape):

```
h = leaf_i ; idx = i ; n = BC ; p = 0
while n > 1:
    if (n is odd) and (idx == n-1):        # this node was promoted
        pass
    else:
        sib, side = proof[p] ; p += 1
        h = sha2-256:4( sib ‖ h ) if side==left else sha2-256:4( h ‖ sib )
    idx //= 2 ; n = (n + 1) // 2
accept iff h == merkle_root and p == len(proof)
```

Over LoRa, `leaves[]` are **omitted** from the manifest transfer; a serving node computes a block's proof
on demand from its stored `leaves[]` (`OTA_REQ_PROOF`/`OTA_PROOF`, §8.5), and the fetcher fills its own
`leaves[i]` as each verified block lands.

---

## 7. Block availability, staging & resume

There is no separate availability structure. **Block `i` is present ⟺ `leaves[i]` is non-erased**
(`!= FF FF FF FF`). Because `leaves[]` live in the staged flash region, availability **survives reboot**.

**Commit order per block (crash-safe):** (1) verify proof, (2) write block payload to its offset, (3) write
`leaves[i]` **last**. A power loss before step 3 leaves the slot erased → the block is simply re-fetched
(idempotent). On boot a node rebuilds an in-RAM present-bitmap by scanning `leaves[]`.

**Resume (`OtaManager::resumeStaged` + `OtaStore::checkpoint`/`reopen`):** an interrupted fetch resumes from
the staged container after a reboot — re-parse the stored manifest, recompute geometry, count present
blocks, continue fetching the holes (or jump straight to COMPLETE). The mesh glue does this once per boot and
only for a *partial* container; a container that is already complete is not re-adopted at boot (it is
offered/fetched again when the operator or auto-fetch asks for that update). A resumed manifest passes the
same fetch-time gates as a fresh one (§9.2). The checkpoint cadence (persist progress every N committed
blocks) is runtime-tunable (`ota config checkpoint <N>`, 0 = only finalized containers resume). Stores keep `leaves[]` in RAM until flush and never auto-GC, preserving resumable progress.

**Flash-store note (RX-safe writes):** a flash page-erase halts the CPU (~85 ms on nRF52) and starves LoRa
RX, so the flash stores (`OtaStoreFlashNrf52`/`OtaStoreFlashEsp32`) **coalesce writes to the erase unit**
(4 KB page / sector) and commit each once off the per-packet path — RAM stays O(one page), not O(image). A
small delta that fits page 0 does zero flash I/O until COMPLETE.

**Write failures.** A store reports persistent write failures through `OtaStore::ok()` (a flash driver error,
or a write refused by the store's own bounds). The manager checks it when it finalizes a completed container;
if the bytes did not reach the backing store the fetch ends **FAILED** instead of COMPLETE. (A folder
destination whose link drops is different: the fetch PAUSES and resumes on reconnect, §10.)

---

## 8. LoRa OTA protocol

Carried in MeshCore packets with **`PAYLOAD_TYPE_OTA = 0x0C`**. Every OTA packet payload is:

```
[0]    ota_msg_type      (OtaMsgType, OtaFormat.h)
[1..]  body              (fixed per type; encode/decode in OtaProtocol.cpp)
```

Message types:

| `ota_msg_type` | val | routing | purpose |
|---|---|---|---|
| `OTA_ADV`          | 0x01 | flood  | tiny per-node beacon (discovery tier 1) |
| `OTA_QUERY`        | 0x02 | flood  | ask a source for its catalog (discovery tier 2) |
| `OTA_HAVE`         | 0x03 | flood  | the catalog reply (fragmented, digest-tagged) |
| `OTA_GET_MANIFEST` | 0x04 | direct | request a manifest's fragments (`want_mask`) by `manifest_id` |
| `OTA_MANIFEST`     | 0x05 | direct | the manifest-minus-leaves, fragmented |
| `OTA_REQ`          | 0x06 | direct | request specific DATA fragments of one block (`want_mask`) |
| `OTA_DATA`         | 0x07 | direct | one self-describing fragment of a block's data |
| `OTA_REQ_PROOF`    | 0x08 | direct | request the merkle proof for one block |
| `OTA_PROOF`        | 0x09 | direct | the merkle proof for one block |
| `OTA_GET_LEAVES`   | 0x0A | direct | request the target's `leaves[]` fragments (`want_mask`) — warm-start only |
| `OTA_LEAVES`       | 0x0B | direct | a fragment of the `leaves[]` array (for host-side seed leaf-diff) |

- **`manifest_id`** = the manifest's `merkle_root` (4 bytes) — a compact content id present in every
  transfer message, so a multi-mota server dispatches each request to the right image.
- **Priority:** all OTA packets enqueue at `OTA_TX_PRIORITY = 250` (lowest). OTA never competes with mesh
  traffic; on a busy node it is delayed indefinitely.
- **Reliability is *eventual*:** the fetcher re-requests missing fragments/blocks after a timeout, possibly
  from a different peer. No hard ACKs, no global ordering.
- **Relay:** every OTA packet is a flood (`ROUTE_TYPE_FLOOD`), so transparent relay needs no per-requester
  routing, and the transfer is trustless (the fetcher verifies every block against the signed root). Any
  neighbor may serve any fragment it has. A request may *name* the holder it is meant for (optional trailing
  `seeder` field, §8.4, §8.7); the packet is still flooded, but only that holder answers.
- **Hop limit + duty cycle:** OTA floods accumulate one path-hash per relay (the mesh's flood routing). A
  node *accepts* a packet only if it arrived within `ota config hops` hops (default 3; `0` = direct only)
  and *relays* it only while still under that limit, appending its own hash. Relays are lowest-priority and
  are skipped when the packet pool runs low (fewer than `OTA_FWD_MIN_FREE` = 4 free slots; the source
  retries), and a node likewise does not originate an OTA packet while fewer than `OTA_TX_MIN_FREE` = 4 slots
  are free, so heavy OTA can never monopolise a repeater's RAM or starve real traffic.
- **Where this lives:** all mesh glue is in `OtaMesh.cpp`. The core `Mesh.cpp` carries three hook calls
  (`otaBegin()` from `Mesh::begin()`, `otaLoop()` from `Mesh::loop()`, `otaRecv()` for
  `PAYLOAD_TYPE_OTA` in `Mesh::onRecvPacket()`); `Mesh.h` includes `OtaMeshHooks.inc` (which declares the
  hooks and defines `PAYLOAD_TYPE_OTA`) inside `class Mesh`; `CommonCLI.cpp` has one line routing `ota ...`
  commands to `handle_ota_command()`. Every role (repeater, companion, room server, sensor) therefore gets
  OTA without per-example wiring, and there is no per-role virtual to override.

### 8.1 Two-tier discovery

Because a node may serve **many** mOTAs (its own firmware plus an external folder — §10), discovery is split
so the periodic beacon stays tiny regardless of catalog size:

**Tier 1 — `OTA_ADV` beacon** (11 bytes, constant). Flooded as a short burst at boot, then every
`advert_mins` minutes (default 24h; runtime-tunable via `ota config advert`, `0` disables the periodic
re-advertise). It is also emitted immediately whenever the served set changes (e.g. a `motatool` folder is
attached/detached, or a download completes and is re-seeded), so peers learn about newly-available firmware
without waiting for the next interval. A node whose seed mode is `off` (§8.7) sends no beacon at all:

```
seeder_id[4]    advertiser node id = pubkey[0:4]; the QUERY address + distinct-source id
n_motas         uint8 — count of servable mOTAs, i.e. the node's "slots in use" (saturates at 255)
set_digest[4]   sha2-256:4 over the SORTED set of served manifest_ids (see below)
seed_flags      uint8, OPTIONAL trailing byte — SEED_CLASS (bits 0-1) | SEED_BUSY (bit 2); see below
```

`seed_flags`: `SEED_CLASS_NORMAL = 0x00`, `SEED_CLASS_SUPER = 0x01` (a dedicated distributor, §8.7),
`SEED_BUSY = 0x04` (the node's serve budget is currently exhausted — try someone else). **Compatibility:**
the encoder always writes the byte (11 bytes); a decoder that finds only 10 bytes reads `seed_flags = 0`
(normal, not busy), so a beacon from a node that predates the field is still understood. A decoder that
predates the field reads the first 10 bytes and ignores the extra one.

**Slots.** `n_motas` is the number of updates the node currently offers: its own firmware, plus every image
of an attached external folder (§10), plus a completed download it is re-seeding (§8.6). The registry is
bounded by `OTA_MAX_SERVE` (12), so one node never offers more than 12 updates; additional folder images
beyond that are not advertised.

`set_digest` is a **content hash of the offering**, not a counter: canonical across nodes, and it changes
iff the set of served mids changes. A peer that has already catalogued this `{seeder, set_digest}` ignores
the beacon (steady state is query-free). For a single served mota, `set_digest = sha2-256:4(mid)`.

**Tier 2 — `OTA_QUERY` → `OTA_HAVE`** (on interest only):

```
OTA_QUERY  (flood):  seeder_id[4]  set_digest[4]  filter_target(uint32)   # filter_target 0 = everything
OTA_HAVE   (flood):  seeder_id[4]  set_digest[4]  frag_idx(1) frag_total(1) n_rows(1)  rows[]
  HaveRow (16 bytes, OTA_HAVE_ROW_BYTES): mid[4] target_id(4) fw_version(4) codec_id(1) flags(1) have_count(2)
```

`have_count` is how many blocks the advertiser currently holds (`== block_count` for a full copy, less for a
partial/in-progress source). It lets a fetcher see, per mid, **how many peers have it and at what progress**
— so it knows the firmware is on multiple peers and can trust the swarm (§8.6) rather than depend on one.

A node interested in a source's offering schedules a QUERY; the source replies with its full catalog as
`OTA_HAVE` rows (fragmented if they exceed one packet — up to 10 rows per fragment, `(MAX_PACKET_PAYLOAD − 12) / 16`). The heavy manifest is
fetched per-mid only on commit (§8.3).

### 8.2 Anti-storm (mandatory at mesh scale)

If 50 neighbours all queried a new beacon at once, the mesh would collapse. Mitigations (gossip/mDNS
pattern), all in `OtaManager`:

- **`OTA_HAVE` is flooded and digest-tagged.** EVERY node that overhears it caches the rows **passively**
  (keyed by `{seeder, set_digest}`) — no query of its own needed.
- **Jittered query:** a peer needing a catalog schedules its `OTA_QUERY` after a random delay
  `OTA_QUERY_MIN_MS (300) + rand(OTA_QUERY_SPREAD_MS (4000))`, derived from `id ⊕ digest ⊕ self`.
- **Overhear suppression:** during the jitter window, overhearing *another* QUERY **or** a HAVE for the same
  `{seeder, set_digest}` CANCELS the pending query.

Net effect: a digest change costs ~1 query + ~1 HAVE flood mesh-wide; a stable mesh is query-free.

### 8.3 Fetch handshake

```
fetcher                                   server (any node that has the mid)
  OTA_GET_MANIFEST(mid, want_mask)  ►     (want_mask=0xFFFF first; only missing fragments on retry)
                               ◄───────   OTA_MANIFEST(mid, frag_idx, frag_total, bytes)   × requested frags
  (reassemble manifest, verify, compute geometry: BC, block_size, payload_size)
  for each missing block:
    OTA_REQ(mid, block_idx, want_mask) ►  (want_mask=all fragments first; only the holes on retry)
                               ◄───────   OTA_DATA(mid, block_idx, frag_off, data) × requested frags
    (reassemble block from frag_off slices)
    OTA_REQ_PROOF(mid, block_idx) ────►
                               ◄───────   OTA_PROOF(mid, block_idx, n_proof, proof)
    (verify proof vs merkle_root → write block → write leaves[i])
  when all blocks present: verify full merkle_root + image_hash → COMPLETE
```

### 8.4 Message bodies (transfer)

All offsets after the 1-byte type. Encoders/decoders in `OtaProtocol.cpp`; constants in `OtaManager.h`.

```
OTA_GET_MANIFEST:  manifest_id[4]  want_mask(uint16)   # bit k = send manifest fragment k; 0xFFFF = all
OTA_MANIFEST:      manifest_id[4]  frag_idx(1)  frag_total(1)  bytes[]     # up to OTA_MF_FRAG=176 B/frag
OTA_REQ:           manifest_id[4]  block_idx(uint16)  want_mask(uint16)  [seeder[4]]   # bit k = send fragment k of block
OTA_DATA:          manifest_id[4]  block_idx(uint16)  frag_off(uint16)  data[]   # up to OTA_FRAG_DATA=160 B
OTA_REQ_PROOF:     manifest_id[4]  block_idx(uint16)  [seeder[4]]
OTA_PROOF:         manifest_id[4]  block_idx(uint16)  n_proof(1)  proof[]   # n_proof × 4 bytes
OTA_GET_LEAVES:    manifest_id[4]  want_mask(uint16)   # bit k = send leaves fragment k; 0xFFFF = all
OTA_LEAVES:        manifest_id[4]  frag_idx(1)  frag_total(1)  bytes[]      # up to OTA_LEAVES_FRAG=176 leaf bytes
```

- **Addressed requests (optional trailing `seeder[4]`).** `OTA_REQ` and `OTA_REQ_PROOF` may end with the
  4-byte node id (`pubkey[0:4]`, the same id as the beacon's `seeder_id`) of the holder the request is meant
  for. Because every packet is a flood, an unaddressed request is answered by *every* holder in range
  (duplicate DATA bursts); an addressed one is answered only by that node. Absent or all-zero means "anyone
  who has it". The encoder omits the field when the id is zero (so an unaddressed request is byte-identical to
  the original format). **Compatibility, both directions:** a holder that predates the field never reads
  the extra 4 bytes, so it answers every request exactly as before (addressed or not — it just does not
  honour the addressing); a holder that understands the field treats a request with fewer than 4 trailing
  bytes as unaddressed, so requests from older fetchers keep working. An addressed holder never answers a
  request meant for someone else, and a still-fetching node serves only unaddressed requests (§8.6).
- **Exact DATA fragments.** A fetcher accepts an `OTA_DATA` fragment only if `frag_off` is a multiple of
  `OTA_FRAG_DATA` (160) inside the block and `data` has exactly the canonical length: 160 bytes, or the
  block's tail for its last slice. A short or odd-sized fragment is dropped (it would otherwise mark its slice
  present and leave stale bytes behind it).
- **Warm-start / leaf-diff (`OTA_GET_LEAVES`/`OTA_LEAVES`) — motatool folder-capture only.** Capturing a
  device's firmware into a `motatool serve` folder is slow (a full image is hundreds of blocks). Because
  builds here are non-deterministic, you cannot reproduce the exact target on the host — but a *similar*
  build (e.g. a fresh recompile) is ~99% identical. So `motatool serve --seed <similar.mota>` stages that
  build's payload into the destination `.part`, and `ota pull <#> folder validate` makes the fetcher (1) bulk-
  fetch the target's `leaves[]` via `OTA_GET_LEAVES`/`OTA_LEAVES` (bitmap-fragmented with a `want_mask`, same
  anti-burst rule as `OTA_MANIFEST`), (2) recompute the merkle root from them and check it equals the
  manifest root (authenticate), then (3) keep every seeded block whose leaf matches and pull full `OTA_DATA`
  only for the blocks that differ. The `want_mask` is a fixed **uint16**, so `leaves[]` is capped at
  `OTA_LEAVES_MAXFRAG=16` fragments (`OTA_DIFF_MAX_BLOCKS=704` blocks); larger images just fall back to a full
  fetch. **Normal P2P nodes never use this** — they target only the blocks they want; the only always-on part
  is answering `OTA_GET_LEAVES` with leaves the node already holds, so any node's firmware can be captured.

- **Block ⇆ fragments:** a 1 KB block is split into self-describing `OTA_DATA` fragments. `frag_off` is the
  byte offset of `data` within the block, so the global position is `block_idx*block_size + frag_off` —
  a fragment is self-placing and may be requested from **any** peer (BitTorrent-style). The fetcher tracks a
  per-block slice bitmap and reassembles before requesting the proof.
- **Fragment-level requests (anti-deadlock + anti-congestion):** both `OTA_REQ` and `OTA_GET_MANIFEST` carry
  a `want_mask` — bit *k* asks for fragment *k*. A fetcher requests the **full** mask on the first ask
  (`(1<<nf)-1`, or `0xFFFF` before `frag_total` is known) and **only the still-missing bits** on any retry,
  so recovering one lost fragment re-sends *one* fragment, not the whole block/manifest. This is essential on
  half-duplex radios: re-requesting a whole multi-fragment burst let the periodic retry (a transmit) collide
  with the tail of the in-flight burst and drop the same fragment forever — a hang. Requesting only the hole
  removes the burst, so there is nothing to collide with. The mask is 16 bits, matching the reassembly bitmap
  (≤16 fragments/block; 1 KB blocks = 7). `OTA_HAVE` (broadcast catalog gossip that self-heals via re-query)
  and `OTA_PROOF` (a single packet) have no such burst and need no mask.
- **Data and proof are separate phases.** `OTA_DATA` carries no proof; the proof is fetched once per block
  via `OTA_REQ_PROOF`/`OTA_PROOF` after the block's data is complete.

### 8.5 Sizing against `MAX_PACKET_PAYLOAD = 184`

| message | fixed overhead | payload/packet |
|---|---|---|
| `OTA_DATA` | 9 B (type+mid4+idx2+off2) | `OTA_FRAG_DATA = 160` → 7 frags per 1 KB block |
| `OTA_MANIFEST` | 7 B | `OTA_MF_FRAG = 176` → signed manifest ≈ 2 frags |
| `OTA_HAVE` | 12 B | 10 rows × 16 B per fragment |
| `OTA_PROOF` | 8 B | up to ~44 sibling digests (≫ any real tree) |

A served mota supports up to `OTA_MAX_BLOCK/4` leaves in the default 4 KB proof scratch (≤1024 blocks ≈ 1 MB
payload); larger self-images pass a bigger scratch buffer.

### 8.6 Swarm load distribution (don't hammer one seeder)

The discovery anti-storm (§8.2) stops 50 neighbours all *querying* one node. The same hazard exists for the
*transfer*: if one node has new firmware and 50 want it, naïve fetchers would all REQ the same blocks from
the same seeder. Because OTA is always lowest-priority (§8) the mesh won't collapse, but the transfer would
be needlessly slow and centralized. Mitigations (all in `OtaManager`, reusing the §8.2 jitter/suppress idea):

- **Overhearing fills holes for free.** Every fetcher accepts any *broadcast* `OTA_DATA` for its mid, not
  just data it requested. So within a broadcast neighbourhood, one peer's request serves everyone who hears it.
- **De-correlated requests.** A fetcher picks a **random** missing block (not lowest-first), so N fetchers
  don't lockstep on the same block; collectively they pull different blocks and everyone overhears them all.
  Each fetch also holds its first REQ a random `OTA_REQ_SPREAD_MS` so simultaneous starters don't burst together.
- **Request suppression.** Overhearing a peer's `OTA_REQ` for a block makes a fetcher spend its next REQ on a
  *different* block (`OTA_REQ_SUPPRESS_MS`) — the broadcast DATA will fill the overheard one anyway.
- **Sources multiply (the key to "don't pull one node"):**
  - **Re-seed after COMPLETE (epidemic).** A node that finishes a download advertises + serves it (it now has
    all blocks *and* leaves, so it serves DATA and proofs). The origin seeds a few peers, they seed the next
    ring, etc. — load on the origin drops from O(N) to ~O(log N). (Default `autoinstall=off` means a completed
    node lingers as a seeder until the operator applies.)
  - **Partial re-serve during the transfer.** A still-fetching node serves the **DATA** of blocks it already
    holds (not proofs — it may lack sibling leaves), so peers can source bytes from it, not only the origin.
- **Serve de-dup.** A holder about to serve a block it just overheard *another* holder broadcast suppresses
  its own send (`OTA_SERVE_SUPPRESS_MS`), so multiple sources of one mota don't duplicate-broadcast it. The
  record is keyed by update id (`manifest_id`) **and** block index, so a burst for one update never
  suppresses the same block number of another. A request that names this node is always answered (the
  fetcher chose us); only "anyone" requests are de-duplicated.
- **Addressed requests.** A fetcher addresses each `OTA_REQ`/`OTA_REQ_PROOF` to one preferred holder (§8.7)
  instead of letting every holder in range answer.

All serving stays reactive and lowest-priority, so seeding never competes with real traffic — the system is
"eventually upgradable": a busy node simply delays OTA until it has spare airtime.

### 8.7 Seeding policy, serve budget & super seeders

How much a node gives back is a persisted setting, `seed` (`ota config seed <off|normal|super>`, §9.1):

| mode | behaviour |
|---|---|
| `off` | fetch-only: never beacons, never answers queries or requests (e.g. a battery/solar node at the edge) |
| `normal` (default) | serves within a small airtime budget |
| `super` | a dedicated distributor (mains powered, well placed): beacons `SEED_CLASS_SUPER`, large budget, preferred by fetchers |

**Serve budget (token bucket).** Serving is the expensive side of OTA (a 1 KB block is ~7 full-size packets,
each a flood), so the airtime a node spends on it is capped. The bucket refills at a percentage of wall-clock
time — `OTA_SERVE_PCT_NORMAL` = 10 % or `OTA_SERVE_PCT_SUPER` = 50 % by seed mode, or a fixed value set with
`ota config airtime <auto|1..100>` — and holds at most `OTA_SERVE_BURST_MS` = 30000 ms of airtime. Every serve
reply (catalog, manifest, leaves, DATA, proof) is charged its estimated on-air time (`Mesh::otaAirtime()`).
The bucket is checked once per request, so a multi-fragment answer is sent whole and may overdraw it. A
request that arrives with the bucket empty is simply **dropped** — the fetcher's retry or another holder
covers it — and the node's beacon carries `SEED_BUSY` so fetchers stop preferring it. Without an airtime
estimator (host simulation) the budget is unlimited.

**Choosing a holder (fetcher side).** From the catalog a fetcher knows which sources offer the update it is
pulling (up to `OTA_CAT_SEEDERS` = 4 are tracked per update) and each source's last `seed_flags`. It addresses requests to one *preferred* holder: super seeders
that are not busy first, then the rest. Per holder it makes **two** addressed tries, then **one** unaddressed
("anyone") try, then rotates to the next holder and repeats. A silent or departed seeder therefore costs two
retries, not the transfer; when the holders are unknown (e.g. a fetch resumed after a reboot) requests are
unaddressed. `ota ls` marks an update with `*` after its node count when at least one of its holders is a
super seeder.

### 8.8 Fetch robustness

- **Backoff and give-up.** A fetch retries only when a whole tick (`OTA_TICK_MS`, 3 s) passed with no
  progress (no committed block and no new fragment). The first seven stalled retries are one tick apart;
  after that the wait between retries grows exponentially (2, 4, 8, … ticks, capped at 100). After
  `OTA_FETCH_MAX_STALL` (60) stalled retries the fetch ends **FAILED**; the staged partial is checkpointed and
  stays resumable, so a later `ota get` / advert for the same update continues from the holes. A fetch stuck
  in `WANT_MANIFEST` or `WANT_LEAVES` gives up after `OTA_MANIFEST_MAX_RETRY` / `OTA_LEAVES_MAX_RETRY` (20)
  stalled retries.
- **Failed ids are not retried automatically.** The id of a fetch that was refused or failed is remembered
  (RAM) and auto-fetch skips it; only a manual `ota get` clears that.
- **One session at a time; a COMPLETE download is never replaced by an advert.** While a fetch is in
  progress, or a finished one is waiting to be installed or cancelled, new adverts/catalog rows are ignored.
- **Write failure.** A store write failure ends the fetch FAILED (§7).

---

## 9. Identity, trust & versioning

- **`target_id`** (4 B): `sha2-256:4(pio_env_name)` (little-endian uint32). The env name uniquely captures
  hardware **and** role/partition, so a node auto-fetches only matching firmware (a companion image is not
  fetched onto a repeater even though it shares `hw_id`). It is **self-described in the firmware's EndF**
  (§2, written by `pio_endf.py`) and read via `ota_self_firmware()`, so it is correct on any build;
  the `-D MOTA_TARGET_ID` build flag (injected by the build pre-script, §14) is the fallback when no EndF
  identity is present. `tools/mota` reads it from the firmware's EndF (or `--target-env`). A manual
  `ota pull`/`want` can override target (deliberate role switch); the `hw_id` brick-safety gate (§4) still
  applies, at fetch time and again at apply time.
- **`target_id` vs `hw_id`** — complementary, not redundant: `target_id` is the fetch-routing key
  (hw + role + partition); `hw_id` is the human-readable brick-safety key (hardware only). Same board, two
  roles ⇒ same `hw_id`, different `target_id`.
- **Naming a `target_id` locally:** only the 4-byte `target_id` ever travels on the wire. To show *which*
  board/role a target is, a node (and `motatool`) reverse-looks-it-up in `src/helpers/ota/OtaTargets.h` —
  a generated `target_id → env-name` table covering every env the build allowlist enables for OTA
  (`tools/mota/gen_targets.py`, §14). So `ota ls` can render `[Heltec_v3_repeater]` for a neighbour's
  beacon without the string being transmitted. An id the table does not know shows as `hw <target_id hex>`
  (and `?` for an unset id).
- **`fw_version`:** packed comparable uint32 (`MAJOR<<24 | MINOR<<16 | PATCH<<8 | pre`); also self-described
  in EndF. `ota ls` decodes it for display and marks each update `[yours]` when its `target_id` equals the
  node's own, otherwise with the target's env name (`[Heltec_v3_repeater]`), `[hw <id>]` for an unknown id, or
  `[?]` for an unset one.
- **`hw_id`:** 32-byte NUL-padded ASCII hardware tag inside the signed head. A `.mota` whose `hw_id` differs
  from the device's own tag is refused (fetch gate and apply gate). If either side declares no tag the
  question cannot be answered: an operator's explicit pull/install may proceed (they vouch for it), anything
  automatic (auto-fetch, auto-install) is refused. Brick-safety independent of signature. The tag defaults
  to the variant directory name and is set per build in `ota_boards.txt` (§14).
- **Signing & allowlist:** a node keeps a runtime allowlist of trusted Ed25519 signer pubkeys (none embedded
  in firmware; `ota key add/list/rm`). **Auto-install** additionally requires, at the moment it would run:
  the manifest is signed by an allowlisted key and verifies, the declared `hw_id` matches the device's own
  tag, the `target_id` is the node's own, and `fw_version` is strictly newer than the running firmware (and
  the update has not failed to install before, §9.2); otherwise the update is manual-install only.
  **Transfer needs no trust** — blocks are content-addressed against the signed root.
- **Policies (persisted):** `autofetch` ∈ {off, any, signed} (default off) gates automatic block fetching of
  own-target adverts; `autoinstall` ∈ {off, trusted} (default off) gates auto-apply of a COMPLETE signed +
  allowlisted fetch. Conservative defaults: a fresh node discovers + announces but never fetches/installs
  without operator intent.
- **Supersession:** a newer version announced mid-download does not abort the in-progress transfer
  (finish-current); a COMPLETE download is likewise never replaced by an advert (§8.8).

### 9.1 Settings persistence (`OtaConfig.cpp`)

All OTA settings live in the OTA module's own file, `/ota_cfg` on the node's primary filesystem (InternalFS
on nRF52, SPIFFS on ESP32) — not in the firmware's node preferences and not in any shared struct, so every
role (repeater, room server, sensor, companion) persists them identically. It is read once in `otaBegin()`
and rewritten from `otaLoop()` after any change. A missing or corrupt file leaves the conservative defaults,
and every field is range-checked on load so a damaged file can never switch a policy on. Layout
(little-endian):

```
"OC"  ver(1)=1  autofetch(1)  autoinstall(1)  seed_mode(1)  serve_pct(1)  max_hops(1)
checkpoint(2)  advert_mins(2)  console_pw[16]  install_flags(1)  pending_mid[4]  pending_from[8]
blocked_mid[4]  n_keys(1)  keys[n_keys * 32]
```

`autofetch` 0/1/2 = off/any/signed; `autoinstall` 0/1 = off/trusted; `seed_mode` 0/1/2 = off/normal/super;
`serve_pct` 0 = automatic by seed mode, else 1..100; `max_hops` 0..8; `checkpoint` blocks 0..4096;
`advert_mins` 0..10080; `console_pw` is the NUL-padded WiFi console password (§10.3, empty = open);
`n_keys` trusted signer pubkeys (up to `MAX_OTA_SIGNERS`). `install_flags` bit0 = a pending install is
recorded, bit1 = `blocked_mid` is valid; `pending_mid`/`pending_from` and `blocked_mid` implement the
install bookkeeping of §9.3.

### 9.2 Fetch-time gates

A catalog row (`OTA_HAVE`) is an unauthenticated hint; it only decides whether asking for the manifest is
worth it. The real gates run on the **parsed manifest, before a single byte is staged** (and again when a
staged container is re-adopted after a reboot):

1. The manifest parses with the one container parser, and its `merkle_root` equals the id that was requested
   (every later block is proven against that root).
2. Codec is one this node can apply, and `block_size` fits the reassembly buffer (≤ `OTA_MAX_BLOCK`).
3. Target: a manual pull may name a different target than the node's own (deliberate role switch) but must
   match what the operator picked; **auto-fetch** requires the node's own `target_id`, a **strictly newer**
   `fw_version` than the running firmware, and — with `autofetch signed` — a signed manifest.
4. Device policy hook (`OtaContext::manifestCheck`):
   - a signature that is present must verify (a signed manifest that fails is corrupt or forged);
   - with `autofetch signed` and an automatic fetch, the signer must be in the allowlist;
   - an automatic fetch skips an update that previously failed to install (§9.3);
   - the hardware tag must match (an undeclared tag on either side is allowed only for a manual pull);
   - on nRF52 a **full** image is refused (single slot: only an in-place delta can apply);
   - a **delta**'s `base_hash` must equal the running firmware's `EndF.body_hash`.
5. The store must be able to hold it (`plan_layout`; on nRF52 this includes the in-place workspace check of
   §12, so an update that could never be applied is refused before any block is fetched).

A fetch capturing to a **host folder** (`ota get <#> folder`) is for any device's firmware, so it only checks
that a present signature verifies. A refused or failed id is remembered and not auto-retried; `ota status`
shows the refusal reason (`bad signature`, `signer not in allowlist`, `built for different hardware`, `full
image: this device needs a delta`, `delta is not for the running firmware`, `this update failed to install
before`).

### 9.3 Install bookkeeping

Before rebooting into an update the node records, in `/ota_cfg`, the update's id and the firmware it is
leaving. If a later boot is still that old firmware, the install did not take (the ESP32 bootloader rolled it
back, or the nRF52 bootloader refused or failed it): the update's id moves to `blocked_mid`, and auto-fetch
and auto-install skip it from then on. An operator can still install it by hand. The record is cleared once
the new image has run for `OTA_CONFIRM_MS` (60 s; on ESP32 this is also what confirms it to the bootloader,
§12).

---

## 10. Multi-mota serve & the external "folder" relay

A node serves a **set** of mOTAs: its own firmware plus, optionally, an external folder of `.mota` files it
relays without holding them in flash. To peers it simply "has N mOTAs"; the relay is trustless (fetchers
verify everything). The serve side (`OtaManager`) keeps a lightweight registry of what it advertises and two
resident "views": `view0` (its own firmware) and one on-demand view loaded from a source when a request
targets an external mota. Every fetch message carries `manifest_id`, so dispatch is a registry lookup.

The same host-folder link is also a **pull destination** (the reverse direction): `ota pull <#> folder`
fetches a `.mota` off the mesh and streams it onto the host as `<mid>.mota` via the seeder STORAGE ops
(`OP_STAT/BEGIN/WRITE/SREAD/FIN`, see `MotaSeederProto.h`), using a `FolderMotaStore` as the fetch's
`OtaStore` instead of RAM/flash. This captures an exact copy of a device's firmware — e.g. to build a delta
against firmware you don't have. Resume is bookkeeping-free: `BEGIN` 0xFF-fills the file and, on reconnect
after a link drop (the fetch PAUSES, holding progress on the host — no RAM/flash fallback), `STAT`+`SREAD`
let the fetcher recompute and refill only the missing blocks.

### 10.1 The `MotaSource` abstraction (`OtaSource.h`)

Transport-agnostic provider of one or more complete `.mota` as random-access bytes. The same serve code
drives USB-serial, BLE, a WiFi URL list, an NFS/samba mount, etc. — only `read()` differs.

```cpp
struct MotaDesc {                      // catalog metadata + region offsets (no whole image in RAM)
  uint8_t mid[4]; uint32_t target_id, fw_version; uint8_t codec_id, flags;
  uint32_t total_size, leaves_off, block_count, payload_off, payload_size;
};
class MotaSource {
  virtual uint8_t count();                                  // # mOTAs offered
  virtual bool    describe(uint8_t idx, MotaDesc& out);     // metadata + offsets
  virtual bool    read(uint8_t idx, uint32_t off, uint8_t* buf, uint32_t len);   // random-access bytes
};
```

To serve an external mota the node reads its manifest-minus-leaves + `leaves[]` into RAM (≤4 KB for ≤1024
blocks) and streams payload blocks from the source on demand; proofs are generated from the read leaves.

A source whose transport takes real time (the host folder over serial / TCP) also implements the optional
non-blocking read — `read_async()`, `read_start()`, `read_poll()`, `read_abort()`. The engine then never
reads a payload block inline: an `OTA_REQ` only *starts* the read, and the DATA goes out from
`OtaManager::service()` (called on every pass of the mesh loop) once the bytes are in. One read is in
flight at a time; a request arriving meanwhile is dropped and retried by its fetcher. Only the small, rare
catalog reads (`count`, `describe`, manifest + leaves on first use of a mota) are synchronous.

Both ends of the host link share one `SeederLink` (`SeederLink.{h,cpp}`): a one-transaction-at-a-time state
machine with a single deadline per transaction and a cool-off (`OTA_SEEDER_COOLOFF_MS`, 3 s) after a
timeout during which requests fail immediately — so a dead host costs one timeout, not one per
transaction. On the fetch side the engine keeps block presence in a RAM bitmap (rebuilt from the staged
`leaves[]` in bulk on resume), so choosing the next block does not read the store; with a folder
destination each of those reads would be a round trip. A folder pull that PAUSED on a failed write is
retried about once a minute, and immediately when the host reconnects.

### 10.2 The `mota-seeder` transport (`MotaSeederProto.h`)

A `MotaSource` is fed by a host that serves a folder over the device's **USB serial** (the same console the
CLI uses — no extra hardware) or, on an ESP32 WiFi companion, over **WiFi (TCP)**. The host is the
standalone Rust tool [`motatool`](https://github.com/vk496/motatool) (`motatool serve --serial <port>` /
`--tcp <host[:port]>`, which also builds + verifies + inspects `.mota`). The device only emits request frames *while
actively serving a fetch*, and reads the reply synchronously, so over the shared USB console binary frames
coexist with the text CLI/logs (resync on magic + checksum). Little-endian, XOR-checksummed:

```
request  (device → host):  'M' 'S'  op(1)  args...                 xsum(1 = XOR of op+args)
response (host → device):  'm' 's'  op(1)  status(1)  payload...    xsum(1 = XOR of all prior)

OP_COUNT     0x01   args: -            → payload: count(1)
OP_DESCRIBE  0x02   args: idx(1)       → payload: MotaDesc wire (38 B)
OP_READ      0x03   args: idx(1) off(4) len(2)  → payload: len bytes
MotaDesc wire (38 B): mid[4] target_id(4) fw_version(4) codec(1) flags(1)
                      total_size(4) leaves_off(4) block_count(4) payload_off(4) payload_size(4)
status: 0 = OK, non-zero = error (out of range / past EOF).
```

Device CLI: `ota folder on` (attach + announce), `ota folder` (list), `ota folder off`. Build flag
`OTA_FOLDER_SERIAL` (injected by the build pre-script for every OTA-enabled env, §14; default stream =
console `Serial`; override `OTA_FOLDER_SERIAL_STREAM` + define `OTA_FOLDER_SERIAL_BEGIN` for a dedicated
UART). On an ESP32 WiFi companion the node also runs a second `WiFiServer` on a **dedicated seeder port**
(`OTA_SEEDER_TCP_PORT`, default `5001`, implemented in `OtaWifi.cpp`), separate from the companion app port
(`TCP_PORT`, default `5000`) — so `motatool serve --tcp` can feed updates while a phone app stays connected.
The node auto-attaches the source when a seeder client connects and detaches when it closes (no
`ota folder on` needed over TCP); one `motatool` connection is served at a time. Verified on hardware: a
RAK4631 relays a host folder to a Heltec V3 over one USB cable, and a host feeds a Heltec V3 over WiFi (`:5001`) while the companion serves a
phone on `:5000` — every block merkle-checked.

**Transport-agnostic by design.** The request/response *semantics* (`COUNT` / `DESCRIBE(idx)` /
`READ(idx, off, len)` over a folder catalog) are independent of the link. The 2-byte magic + XOR checksum +
resync framing above exists for the shared USB-UART (an unframed byte stream); it is harmless over a
reliable stream and the **WiFi (TCP)** transport reuses it as-is — both ends just treat the socket as a
byte stream (on-device, `SerialMotaSource` runs verbatim over an Arduino `Stream`-compatible `WiFiClient`;
`motatool`'s `TcpTransport` mirrors its `SerialTransport`). A future framed link such as **BLE GATT** (an
Android phone relaying a folder) could carry the same ops with no magic/checksum at all — a request
characteristic write delivers `op + args`, the reply notifies `status + payload`. `motatool` reflects this
split: a transport-free `SeederCore` (the catalog logic) under a swappable framing/transport layer.

### 10.3 WiFi helpers (`OtaWifi.cpp`, ESP32 WiFi companion)

On an ESP32 build that joins a WiFi network (`ENABLE_WIFI_INTERFACE` — the WiFi companion, with WiFi enabled in its settings), `examples/companion_radio`
calls `ota_wifi_begin()` / `ota_wifi_loop()`. Two listeners, each of which can be left out at build time:

| listener | port (default) | purpose | build switch |
|---|---|---|---|
| seeder | `OTA_SEEDER_TCP_PORT` = 5001 | `motatool serve --tcp` connects here (§10.2); also the `folder` pull destination | `-D OTA_WIFI_SEEDER=0` removes it |
| console | `OTA_CONSOLE_TCP_PORT` = 5002 | line-based text console for `ota ...` commands (`nc <ip> 5002`), since a WiFi companion has no serial text CLI | `-D OTA_WIFI_CONSOLE=0` removes it |

The console accepts `ota ...` commands only. It is **open by default, by design** (a bench/LAN tool). To lock
it, set a password with `ota config consolepw <pw>` (1..16 characters, no spaces; stored in `/ota_cfg`) or
build with `-D OTA_CONSOLE_PASSWORD='"..."'` (a build-time default, used only until the node has a saved
`/ota_cfg`): each new connection must then send `login <pw>` before anything else is accepted. `ota config
consolepw none` clears the stored password (reopens the console). Anyone who can reach the port while it is
open can run any `ota` command, including `install`, so lock it on a network you do not fully trust.

Because WiFi modem power-save periodically stalls SX126x SPI/DIO servicing (a node fetching or serving over
LoRa while associated then drops packets), `ota_wifi_begin()` turns modem sleep off with `WiFi.setSleep(false)`
unless the build defines `OTA_WIFI_KEEP_MODEM_SLEEP`. This costs idle current.

---

## 11. CLI surface (`OtaCli.cpp`)

User-facing OTA data should travel via `CMD_OTA_*` companion binary frames; the text CLI below is
debug/operator oriented and replies are `snprintf`-bounded into a 160-byte buffer. It is reached through
`CommonCLI` (the repeater / room server / sensor serial console and their admin remote CLI) and, on the WiFi
companion, through the text console of §10.3.

Commands take intuitive aliases (matched by the first word; see `is_cmd` in `OtaCli.cpp`) so they're easy
to type and read — `status`/`neighbors`/`pull`/`drop`/`applydelta` are the canonical names, the aliases are
the recommended user-facing forms. Output is plain-language (a user-facing guide lives at
[ota_user_guide.md](ota_user_guide.md)).

```
ota help | ? | h                   list the commands
ota status | st  (or bare `ota`)   plain-language: running fw, the one fetch session (state/%/id or the refusal
                                   reason), serving state (off/idle/busy/super/on), keys, target [, nRF52: bootloader]
ota stats                          dense admin line: fw ids/hashes, served set + digest, live fetch, autofetch, hops
ota ls | neighbors | nbrs | updates | n   discovered updates (queries sources; rows arrive async via OTA_HAVE)
ota get | pull | download <#|mid8> <flash|folder> [validate]
                                   fetch a chosen mOTA (manual; works regardless of autofetch). The destination is
                                   mandatory; `folder` needs an attached motatool link; `validate` (folder only)
                                   = leaf-diff warm-start against the motatool --seed build
ota install | apply | applydelta   verify + approve + (ESP32) apply / (nRF52) reboot-to-bootloader; only for a
                                   COMPLETE download that was staged in flash (never a folder capture)
ota cancel | drop | stop           drop the current fetch session (frees the slot; stops re-seeding)
ota announce | adv                 serve self + send a beacon now
ota self | id                      print this firmware's EndF (body/image size, base_hash) [nRF52: bootloader caps]
ota folder | fold [on|off]         attach/detach an external .mota folder (host daemon) ; bare = list
ota config | cfg | set [<name> <value>]   show / set persisted settings (§9.1):
    autofetch <off|any|signed>     auto-download policy
    autoinstall <off|trusted>      auto-install policy
    seed <off|normal|super>        how much this node gives back (§8.7)   (`on` is accepted as `normal`)
    airtime <auto|1..100>          serve budget, % of airtime (auto = by seed mode)
    checkpoint <0..4096>           resume checkpoint cadence, blocks (0 = never)
    advert <0..10080>              beacon re-advertise cadence, minutes (0 = boot burst only)
    hops <0..8>                    OTA flood reach in hops (0 = direct only)
    consolepw <pw|none>            WiFi console password (§10.3)
ota key | keys [add <hex>|rm <hex>]   trusted signer allowlist ; bare = list
ota dev <stage|recv|serve|serve self|resume|announce|verify|want|apply slot|clear>
                                   bring-up helpers; `ota dev apply slot` only prints the inactive A/B slot
```

## 12. Apply & bootloader contract

`ota install` (and auto-install) only ever applies a download that is COMPLETE **and was staged in this
node's flash**: a capture to a host folder is never installable, and the staged manifest must be the update
that was fetched. An approved install does not reboot inline: the node first lets the "verified; applying"
reply go out (the operator's only confirmation over LoRa), then reboots once the outbound queue has drained
(a ~1.5 s grace, hard cap 15 s). From approval on the OTA engine is frozen so nothing touches the store.
Before rebooting it records the install for §9.3.

- **ESP32 (A/B):** applied in-firmware into the inactive OTA slot (`OtaApply.cpp::ota_apply_detools_mota` +
  `OtaStoreFlashEsp32`). A FULL payload was streamed straight to slot offset 0 during the fetch, so it is only
  hashed; a delta is decoded (detools sequential, or in-place after copying the running image into the slot)
  with the output bounded to `image_size` so a malformed patch can never run past the erased extent into the
  staged container. In every case the slot image must hash (sha2-256:32) to the signed `image_hash` **before**
  it is armed as the boot partition, and a signed manifest must verify with an allowlisted signer. No
  bootloader changes. Erase ranges must be sector-aligned (4096).
  - **Rollback.** The new image boots in the bootloader's *pending-verify* state. Arduino-ESP32 would confirm
    it inside `initArduino()`, before any application code ran, so the build overrides `verifyRollbackLater()`
    and the mesh loop confirms it (`ota_confirm_running_image()`) only after it has run for `OTA_CONFIRM_MS`
    (60 s). A reset before that (crash loop, watchdog, brown-out) makes the bootloader fall back to the
    previous slot, and §9.3 then blocks that update from being auto-retried.
- **nRF52 (single-slot):** the running firmware **never** flashes the app. `ota install` runs these gates and
  reports the first one that fails:
  0. the bootloader carries the OTAFIX capability marker (`"MOTABLDR"`, `OtaBlInfo.h`: `apply_abi` ≥ the
     manifest `format_ver`, and the in-place codec bit set) — otherwise the install is refused with "update
     the bootloader first" rather than rebooting into a bootloader that would silently do nothing;
  1. the staged leaves reduce to the signed `merkle_root` **and every payload block in flash is re-hashed
     against its leaf** (catches a torn page, a failed write, or blocks lost across a power cut);
  2. the container sits above the bootloader's in-place workspace: it must start at or above
     `APP_BASE + MOTA_NRF52_INPLACE_MEMORY` and `image_size ≤ MOTA_NRF52_INPLACE_MEMORY`
     (`mota_nrf52_inplace_fits`; the same check runs before fetching, in `plan_layout`, so an update that
     cannot be applied is never downloaded). The bootloader's decode is destructive from its first erase, so
     a container below that line would leave the app half rewritten;
  3. the delta's `base_hash` equals the running firmware's `EndF.body_hash`;
  4. if signed: the signature verifies and the signer is allowlisted;
  then writes `approval = "APRV"`, sets the apply magic (`GPREGRET_OTA_APPLY`) and reboots into the modified
  bootloader (`Adafruit_nRF52_Bootloader_OTAFIX`). Staging itself refuses outright when the running image's
  extent is unknown (no valid `EndF`, or an app base that disagrees with the linker, §2), and a container is
  placed bottom-aligned just below the filesystem region (`0xD4000`), never over the running image. The
  bootloader:
  1. **scans flash for `MAGIC`** to find the staged `.mota` (it must NOT trust any stored size),
  2. re-checks `TRAILER`, `image_hash`, `approval == "APRV"`, and that the delta's `base_hash` equals the
     running firmware's `EndF.body_hash` (recomputed by scanning for `EndF` — never trust `bank_0_size`),
  3. applies the in-place codec over the app region and boots only if the result hashes to `image_hash`.
  `ota status` shows whether the bootloader can apply (`bl:apply` / `bl:NONE`) and its last result code.

**Auto-install** (`autoinstall trusted`) runs the same path with extra requirements — signed **and** signed
by an allowlisted key, a declared hardware tag that matches the device's, the node's own `target_id`, a
strictly newer `fw_version`, and an update that has not failed to install before — and happens once per
COMPLETE download.

The signature proves author authenticity; `approval` proves local owner consent — both required to apply.
Because merkle leaves are only 4 bytes (§6), the 32-byte `image_hash` checked after decode is the strong
integrity check on both platforms.

> **Bootloader testing note:** always test apply with a *real different* image (base ≠ target). A same-image
> (X→X) "delta" trivially reproduces the target and gives a false positive.

---

## 13. Versioning of this spec

`format_ver = 2`. A parser accepts exactly this value and rejects anything else — there is one container
format, fixed-layout, and no compatibility shims to carry. If the format ever needs to change, bump
`format_ver`; the multihash `hash_algo` separately allows swapping the digest family without a format
bump. Unknown `codec_id` / `ota_msg_type` values are ignored (a node simply won't fetch what it can't apply).
Message bodies grow only by *optional trailing fields* (`seed_flags` on `OTA_ADV`, `seeder` on `OTA_REQ` /
`OTA_REQ_PROOF`, §8.1, §8.4): an absent field decodes to its neutral value and an unaware decoder ignores
trailing bytes, so peers of different vintages interoperate.

---

## 14. Build enablement

OTA is wired **once per platform base**, not per variant: the root `platformio.ini` lists

```
[esp32_base]   extra_scripts = merge-bin.py
                 pre:tools/mota/pio_ota.py        ; firmware OTA enablement (allowlist: tools/mota/ota_boards.txt)
                 post:tools/mota/pio_endf.py      ; EndF identity trailer (no-op unless OTA was enabled)
[nrf52_base]   extra_scripts = create-uf2.py   (same two lines)
```

and variant `platformio.ini` files and `build.sh` carry no OTA lines. For each env, `pio_ota.py` asks
`tools/mota/ota_enable.py` whether OTA is enabled, using the single allowlist `tools/mota/ota_boards.txt`.
The policy is fixed in `ota_enable.py`:

- **ESP32** (`espressif32`): enabled for every env, except the `exclude <env-glob>` entries and any env whose
  `board_build.partitions` is listed in `single-app` (a single app slot: an update could be fetched but never
  applied).
- **nRF52** (`nordicnrf52`): disabled unless the env's **variant directory** is listed with `nrf52 <dir>`. The
  directory is read from the env's own `+<../variants/<dir>>` source filter (else `-I variants/<dir>`), not
  from `board`, because several variants share one board (e.g. `rak4631`). An env that does not reference
  exactly one variant directory is never enabled.
- Any env that builds `examples/kiss_modem`, and every RP2040 / STM32 / native env: never enabled.

For an enabled env the pre-script appends `-DENABLE_OTA=1 -DOTA_FLASH_STORE=1 -DOTA_FOLDER_SERIAL
-DMOTA_HW_ID="<tag>" -DMOTA_TARGET_ID=0x........` to the build flags (`MOTA_TARGET_ID` =
`sha2-256:4(env name)`, the same value `motalib` computes) and `+<helpers/ota/*.cpp>` to the source filter
(`+<helpers/ota/detools/detools.c>` too on ESP32 — on nRF52 only the bootloader decodes). It prints
`OTA: enabled for <env> (variant=… hw='…' target=…)` or `OTA: not enabled for <env> (<reason>)`, so a
build log shows which way an env went. `pio_endf.py` then appends the `EndF` trailer (§2); it is a silent
no-op for an env that was not enabled.

**Hardware tag** (`MOTA_HW_ID`, ≤ 32 bytes): the variant directory name by default; a `tag <variant-dir>
<env-glob> <HwTag>` line overrides it for matching envs (first match wins). Tags are baked into fielded
devices and compared on apply (§9) — do not rename one once released.

**Enabling a new board**
1. ESP32: nothing to do (unless its partition table has a single app slot, or it must be excluded).
   nRF52: add one line, `nrf52 <variant-dir>`, to `tools/mota/ota_boards.txt` (plus a `tag` line only if
   the default tag is wrong for it).
2. Regenerate the `target_id → env-name` table so peers can name the new target:
   `./meshcore/bin/python tools/mota/gen_targets.py` (needs `pio`; set `PIO` to choose the executable, or
   pass the path of a cached `pio project config --json-output` dump to skip the resolve). It rewrites
   `src/helpers/ota/OtaTargets.h` from the same decision function the build uses; commit the result.
3. nRF52 only: the device needs the OTAFIX bootloader to *install* an update (`ota status` shows
   `bl:apply` / `bl:NONE`). Without one the node can still relay and seed. The comments in
   `ota_boards.txt` record what is known per board.

`tools/mota/test_ota_enable.py` unit-tests the policy.

---

## 15. Maintaining the fork

Everything OTA lives in files this repository adds (`src/helpers/ota/`, `tools/mota/`, `test/test_ota/`,
`docs/ota_*.md`) plus a deliberately tiny footprint in upstream files. The complete footprint (39 added lines,
none removed), from `git diff <upstream-tag> --stat -- . ':!src/helpers/ota' ':!tools' ':!docs' ':!test'`:

| file | lines | what |
|---|---|---|
| `src/Mesh.cpp` | +9 | the three hook calls: `otaBegin()`, `otaLoop()`, `case PAYLOAD_TYPE_OTA: action = otaRecv(pkt)` |
| `src/Mesh.h` | +3 | `#include "helpers/ota/OtaMeshHooks.inc"` inside `class Mesh` |
| `src/helpers/CommonCLI.cpp` | +6 | the `OtaCli.h` include and the one `handle_ota_command()` line |
| `platformio.ini` | +10 | the `pre:`/`post:` extra scripts in `[esp32_base]` and `[nrf52_base]`; the OTA sources in `[env:native]` (host tests) |
| `examples/companion_radio/main.cpp` | +9 | the `OtaWifi.h` include and the `ota_wifi_begin()` / `ota_wifi_loop()` calls (WiFi companion) |
| `.gitignore` | +2 | `__pycache__/` |

Each file is a handful of guarded lines that rarely conflict.

The fork lives on the branch `mota` (the fork's default branch): one commit stack on top of an upstream
release tag. Following a new upstream release:

```
git config rerere.enabled true                  # remember each conflict resolution
git remote add upstream https://github.com/meshcore-dev/MeshCore.git          # once
git fetch upstream --tags
git rebase --onto repeater-vX.Y.Z <previous-upstream-tag> mota
# fix conflicts (rare, in the files above), regenerate OtaTargets.h (§14) if upstream added or renamed
# envs, build the OTA envs, run `pio test -e native`, then:
git push --force-with-lease origin mota
for t in repeater companion room-server; do git tag $t-vX.Y.Z.mota1; done
git push origin repeater-vX.Y.Z.mota1 companion-vX.Y.Z.mota1 room-server-vX.Y.Z.mota1
```

**Releases mirror upstream's.** Upstream publishes three releases per version (`repeater-vX.Y.Z`,
`companion-vX.Y.Z`, `room-server-vX.Y.Z`), built by its tag-triggered workflows. The fork uses the same
workflows unchanged: pushing `<upstream-tag>.motaN` builds the same boards and creates the matching release,
with the same asset names plus the suffix (`Heltec_v3_repeater-v1.19.0.mota1-<sha>.bin`). `N` counts fork
releases on that upstream version and is part of the firmware version: `v1.19.0.mota2` packs as `1.19.0.2`
in the manifest, so a fork re-release on the same upstream base still compares newer for auto-fetch. (The
suffix is joined with a dot because upstream's workflow takes the version as everything after the tag's last
`-`.) The workflow leaves the release as a draft; publish it with
`gh release edit <tag> --draft=false` once the builds have finished.
