#!/usr/bin/env python3
"""Name OTA targets on the host: the target_id <-> env-name table for OTA-capable envs.

A target_id is sha2-256:4(pio_env_name); it travels in beacons / the .mota manifest as 4 bytes, and a node
shows a foreign one as `[hw 1A2B3C4D]` (the firmware carries no name table). This tool resolves it. The
set of envs is every PlatformIO env that tools/mota/ota_enable.py (policy: tools/mota/ota_boards.txt) enables
for OTA -- the same decision pio_ota.py applies at build time.

Run:  gen_targets.py               # print the whole table: "<target_id hex>  <env name>"
      gen_targets.py 1A2B3C4D      # name one target id (as printed by `ota ls`)
      gen_targets.py --list        # just the env names (used by the release workflow)
Needs `pio` (set PIO to choose the executable), or pass the path of a cached
`pio project config --json-output` dump as an argument to skip the resolve.
"""
from __future__ import annotations

import json
import os
import subprocess
import sys
from pathlib import Path

import motalib as ml
import ota_enable

ROOT = Path(__file__).resolve().parents[2]


def resolved_config():
    for a in sys.argv[1:]:
        if os.path.isfile(a):
            return json.load(open(a))
    pio = os.environ.get("PIO", "pio")
    out = subprocess.run([pio, "project", "config", "--json-output"],
                         cwd=ROOT, capture_output=True, text=True, check=True).stdout
    return json.loads(out)


def ota_envs(cfg):
    return sorted(n for n, d in ota_enable.decide_from_config(cfg).items() if d.enabled)


def main():
    envs = ota_envs(resolved_config())
    if "--list" in sys.argv[1:]:              # just name the OTA-enabled envs (used by the release workflow)
        print("\n".join(sorted(envs)))
        return
    rows = sorted(((ml.target_id_for_env(e), e) for e in envs), key=lambda r: r[1].lower())
    seen = {}
    for tid, e in rows:                       # sha2-256:4 over a few hundred names -- verify no collisions
        if tid in seen:
            print(f"WARNING: target_id collision 0x{tid:08x}: {seen[tid]!r} vs {e!r}", file=sys.stderr)
        seen[tid] = e
    wanted = [a for a in sys.argv[1:] if not a.startswith("--") and not os.path.isfile(a)]
    if wanted:                                # name the given ids
        for w in wanted:
            tid = int(w, 16)
            print(f"{tid:08X}  {seen.get(tid, '(unknown: not an OTA-enabled env of this tree)')}")
        return
    for tid, e in rows:
        print(f"{tid:08X}  {e}")


if __name__ == "__main__":
    main()
