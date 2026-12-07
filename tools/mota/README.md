# `tools/mota/` — OTA Python reference library & build/test tooling

The Python side of MeshCore's `.mota` OTA system. It is the **reference implementation** of the wire
spec ([`docs/ota_protocol.md`](../../docs/ota_protocol.md)) and the **build + test infrastructure** — it is
no longer a user-facing CLI.

> **Want to build / verify / inspect / serve `.mota` from the command line?** Use the standalone
> [`motatool`](https://github.com/vk496/motatool) Rust CLI (its own repository). It supersedes the old
> `mota.py` / `mota_seeder.py` (now removed) and produces byte-identical containers. The files here are
> the spec oracle and the firmware build/test glue.

## Setup

Uses the repo's Python venv (`meshcore/`). Dependencies: `detools` (delta), `cryptography` (Ed25519),
`intelhex` (nRF52 `.hex` handling).

```bash
./meshcore/bin/pip install detools cryptography intelhex
```

## Files

| File | What |
|---|---|
| `motalib.py` | Core logic: multihash, EndF, merkle tree+proofs, manifest/container build/parse/verify. The **reference implementation** of the spec and the unit-test oracle. Imported by everything below. |
| `ota_boards.txt` | **The OTA allowlist** — the single place that says which PlatformIO envs get firmware OTA built in, and with which hardware tag. Read by `ota_enable.py`. |
| `ota_enable.py` | Pure-Python decision logic over `ota_boards.txt` (platform + variant directory + partition table -> enabled? hw tag? target id). Shared by `pio_ota.py` and `gen_targets.py`. |
| `pio_ota.py` | **PlatformIO pre-build script** (wired once per platform base in the root `platformio.ini`). For each enabled env it injects `-DENABLE_OTA=1 -DOTA_FLASH_STORE=1 -DOTA_FOLDER_SERIAL -DMOTA_HW_ID -DMOTA_TARGET_ID` and the `helpers/ota` sources; for any other env it changes nothing. |
| `pio_endf.py` | **PlatformIO post-build hook** (wired next to `pio_ota.py`) that injects the `EndF` self-identity trailer into the flashed firmware; a silent no-op when `ENABLE_OTA` is not defined. |
| `gen_vectors.py` | Generates `test/test_ota/mota_vectors.h` — the cross-check vectors the native C++ tests run against. |
| `gen_targets.py` | Generates `src/helpers/ota/OtaTargets.h` — the `target_id → env-name` table for every env `ota_enable.py` enables (envs and their options come from `pio project config`). Shared by the firmware and `motatool` so a node can name a target seen over the air without sending the string. Regenerate when the OTA env set changes. |
| `test_mota.py` | Unit tests for `motalib` (run directly or via pytest). |
| `test_ota_enable.py` | Unit tests for the enablement policy (`ota_enable.py` against `ota_boards.txt`); pytest-style, run with `python -m pytest`. |

## Tests

```bash
./meshcore/bin/python tools/mota/test_mota.py      # EndF, merkle+proofs, full/delta, signing,
                                                   # tamper detection, approval enforcement
./meshcore/bin/python -m pytest tools/mota/test_ota_enable.py   # the OTA enablement policy (ota_boards.txt)
./meshcore/bin/python tools/mota/gen_vectors.py    # regenerate the native-test cross-check vectors
./meshcore/bin/python tools/mota/gen_targets.py    # regenerate src/helpers/ota/OtaTargets.h (needs `pio`)
```

## Build enablement

OTA is **not** wired per variant `platformio.ini` and `build.sh` injects nothing. The root `platformio.ini`
lists, once each in `[esp32_base]` and `[nrf52_base]`:

```ini
extra_scripts = ...
  pre:tools/mota/pio_ota.py       ; firmware OTA enablement (allowlist: tools/mota/ota_boards.txt)
  post:tools/mota/pio_endf.py     ; EndF identity trailer (no-op unless OTA was enabled)
```

`pio_ota.py` decides per env from `ota_boards.txt` (syntax in that file's header):

- **ESP32** (`espressif32`): on for every env, minus `exclude <env-glob>` entries and any env whose
  `board_build.partitions` is a `single-app` table (a single app slot: an update could never be applied).
- **nRF52** (`nordicnrf52`): off unless the env's **variant directory** (taken from its
  `+<../variants/<dir>>` source filter or `-I variants/<dir>`, not from `board`) is listed with `nrf52 <dir>`.
- `examples/kiss_modem` builds, RP2040, STM32 and native: never.

The hardware tag (`MOTA_HW_ID`) defaults to the variant directory name; a `tag <dir> <env-glob> <HwTag>` line
overrides it (tags are baked into fielded devices — don't rename a released one). The build log prints
`OTA: enabled for <env> (...)` or `OTA: not enabled for <env> (<reason>)`.

### Enabling a new board

- **ESP32:** nothing to do (add an `exclude` / `single-app` entry only if it must stay off).
- **nRF52:** add one line to `ota_boards.txt`: `nrf52 <variant-dir>`. The node can then relay, seed and
  download; *installing* needs the OTAFIX bootloader for that board (see the comments in the file for what is
  known per board).
- Then regenerate the target table and commit it:

  ```bash
  ./meshcore/bin/python tools/mota/gen_targets.py              # resolves envs via `pio project config` (PIO=<exe> to pick pio)
  ./meshcore/bin/python tools/mota/gen_targets.py cfg.json     # or reuse a cached `pio project config --json-output` dump
  ```

## `EndF` build integration

`EndF` must live in the **flashed** firmware (not just inside the `.mota`), because a node serves its own
firmware and matches a delta's `base_hash` against its own `EndF`. `pio_endf.py` (a post-build action,
active only for envs `pio_ota.py` enabled) does it:

- **ESP32** (emit `firmware.bin`): appends the 56-byte `EndF` (with `target_id`/`fw_version`/`hw_id`) to the
  app `.bin` before merge.
- **nRF52** (emit `.hex` → `.uf2`): rewrites the `.hex` with the trailer at the image end.

The byte logic is `motalib.ensure_endf`, used everywhere. (The script also handles an RP2040-style raw
`.bin`, but no RP2040/STM32 env is enabled by `ota_boards.txt` today.)

`target_id` = `sha2-256:4(pio_env_name)`, `hw_id` = `-D MOTA_HW_ID`, `fw_version` = parsed from
`FIRMWARE_VERSION` — so a node (and `motatool`, reading the firmware's `EndF`) auto-discovers identity
without relying on filenames.
