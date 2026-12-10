"""
PlatformIO `pre:` extra script: build firmware OTA ("mOTA") into the envs the allowlist enables.

Wired ONCE per platform base in the root platformio.ini (esp32_base / nrf52_base `extra_scripts`):

    pre:tools/mota/pio_ota.py        <- this file: defines + sources
    post:tools/mota/pio_endf.py      <- EndF identity trailer (no-op unless ENABLE_OTA ended up defined)

so variant platformio.ini files need no OTA lines at all. Which envs are enabled, and their hardware tag, is
decided by tools/mota/ota_enable.py from tools/mota/ota_boards.txt (the single allowlist). For an enabled env
this script adds

    -D ENABLE_OTA=1 -D OTA_FLASH_STORE=1 -D OTA_FOLDER_SERIAL
    -D MOTA_HW_ID="<tag>"  -D MOTA_TARGET_ID=0x........     (sha2-256:4(env name), same as motalib/build.sh)
    +<helpers/ota/*.cpp>   (+ +<helpers/ota/detools/detools.c> on ESP32; on nRF52 only the bootloader decodes)

Ordering: a `pre:` script runs before PlatformIO turns build_flags into CPPDEFINES and before the source
filter is applied, so we append to env["BUILD_FLAGS"] / env["SRC_FILTER"] (both consumed later by the builder),
not to CPPDEFINES.  For a non-enabled env this script changes nothing.
"""

Import("env")  # noqa: F821  (injected by PlatformIO/SCons)

import os
import sys

sys.path.insert(0, os.path.join(env["PROJECT_DIR"], "tools", "mota"))  # noqa: F821
import ota_enable


def _opt(name):
    v = env.GetProjectOption(name, "")  # noqa: F821
    return v


dec = ota_enable.decide(
    env["PIOENV"],  # noqa: F821
    _opt("platform"),
    _opt("build_flags"),
    _opt("build_src_filter"),
    _opt("board_build.partitions"),
)

if dec.enabled:
    env.Append(BUILD_FLAGS=[  # noqa: F821
        "-DENABLE_OTA=1",
        "-DOTA_FLASH_STORE=1",
        "-DOTA_FOLDER_SERIAL",
        "-DMOTA_HW_ID='\"%s\"'" % dec.hw_id,
        "-DMOTA_TARGET_ID=0x%08x" % dec.target_id,
        "-DMOTA_ENV_NAME='\"%s\"'" % env["PIOENV"],  # noqa: F821  (own name, shown by `ota status`)
    ])
    srcs = ["+<helpers/ota/*.cpp>"]
    if dec.esp32:
        srcs.append("+<helpers/ota/detools/detools.c>")
    flt = env.get("SRC_FILTER")  # noqa: F821
    if isinstance(flt, str):
        env.Replace(SRC_FILTER=flt + " " + " ".join(srcs))  # noqa: F821
    else:
        env.Append(SRC_FILTER=srcs)  # noqa: F821
    print(f"OTA: enabled for {env['PIOENV']} (variant={dec.variant} hw='{dec.hw_id}' "  # noqa: F821
          f"target={dec.target_id:#010x})")
else:
    print(f"OTA: not enabled for {env['PIOENV']} ({dec.reason})")  # noqa: F821
