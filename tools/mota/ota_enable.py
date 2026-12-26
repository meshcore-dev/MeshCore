"""
Decision logic: which PlatformIO envs get firmware OTA ("mOTA") built in, and with which hardware tag.

Plain Python (no SCons / PlatformIO imports) so it is shared by:
  * tools/mota/pio_ota.py     -- PlatformIO `pre:` script that injects the OTA defines + sources
  * tools/mota/gen_targets.py -- lists the enabled envs / names a target id on the host
  * tools/mota/test_ota_enable.py

The policy lives in tools/mota/ota_boards.txt (see the header of that file for the syntax). Fixed policy:

  * ESP32 (platform espressif32): enabled for every env, minus the `exclude` globs and any env whose
    `board_build.partitions` is listed in `single-app` (one app slot -> an update can never be applied).
  * nRF52 (platform nordicnrf52): disabled unless the env's VARIANT DIRECTORY is listed with `nrf52`.
    The variant directory is taken from the env's own flags (`+<../variants/<dir>>` in build_src_filter,
    else `-I variants/<dir>` in build_flags) -- NOT from `board`, which several variants share.
  * Any env that builds examples/kiss_modem is never enabled (OTA code is inert there).
  * Everything else (RP2040, STM32, native, ...) is never enabled.
"""
from __future__ import annotations

import fnmatch
import os
import re
from dataclasses import dataclass, field
from typing import Dict, List, Optional, Tuple

import motalib as ml

HERE = os.path.dirname(os.path.abspath(__file__))
DEFAULT_RULES = os.path.join(HERE, "ota_boards.txt")


@dataclass
class Rules:
    exclude: List[str] = field(default_factory=list)          # env-name globs (any platform)
    single_app: List[str] = field(default_factory=list)       # partition CSV names with a single app slot
    nrf52: Dict[str, str] = field(default_factory=dict)       # enabled nRF52 variant dir -> source line
    tags: List[Tuple[str, str, str]] = field(default_factory=list)  # (variant dir, env glob, hw tag), in order


@dataclass
class Decision:
    enabled: bool
    reason: str
    platform: str = ""          # "esp32" | "nrf52" | "other"
    variant: str = ""
    hw_id: str = ""
    target_id: int = 0
    esp32: bool = False         # convenience: also build helpers/ota/detools/detools.c


def load_rules(path: str = DEFAULT_RULES) -> Rules:
    r = Rules()
    with open(path, encoding="utf-8") as f:
        for n, raw in enumerate(f, 1):
            line = raw.split("#", 1)[0].strip()
            if not line:
                continue
            tok = line.split()
            key, args = tok[0].lower(), tok[1:]
            if key == "exclude" and args:
                r.exclude += args
            elif key == "single-app" and args:
                r.single_app += args
            elif key == "nrf52" and len(args) == 1:
                r.nrf52[args[0]] = raw.strip()
            elif key == "tag" and len(args) == 3:
                r.tags.append((args[0], args[1], args[2]))
            else:
                raise ValueError(f"{path}:{n}: cannot parse rule: {raw.strip()!r}")
    for d, g, t in r.tags:
        if len(t.encode("ascii")) > 32:
            raise ValueError(f"{path}: hw tag {t!r} exceeds 32 bytes")
    return r


def _join(v) -> str:
    return " ".join(map(str, v)) if isinstance(v, (list, tuple)) else str(v or "")


def platform_family(platform: str) -> str:
    p = _join(platform).lower()
    if "espressif32" in p:
        return "esp32"
    if "nordicnrf52" in p:
        return "nrf52"
    return "other"


def variant_dirs(build_flags, build_src_filter) -> List[str]:
    """Distinct variants/<dir> referenced by the env: src-filter entries first, then -I flags."""
    sf = _join(build_src_filter)
    bf = _join(build_flags)
    out: List[str] = []
    for d in re.findall(r"\+<\.\./variants/([\w.\-]+)", sf) + re.findall(r"-I\s*variants/([\w.\-]+)", bf):
        if d not in out:
            out.append(d)
    return out


def target_id_hex(env_name: str) -> str:
    return "0x%08x" % ml.target_id_for_env(env_name)


def hw_tag(rules: Rules, variant: str, env_name: str) -> str:
    for d, glob, tag in rules.tags:
        if d == variant and fnmatch.fnmatchcase(env_name, glob):
            return tag
    return variant


def decide(env_name: str, platform, build_flags="", build_src_filter="", partitions="",
           rules: Optional[Rules] = None) -> Decision:
    """Pure function of the env's resolved options. `partitions` is the project option board_build.partitions."""
    rules = rules or load_rules()
    fam = platform_family(platform)
    if fam == "other":
        return Decision(False, "platform has no OTA path", fam)
    if "examples/kiss_modem" in _join(build_src_filter):
        return Decision(False, "kiss_modem build (OTA inert)", fam)
    if any(fnmatch.fnmatchcase(env_name, g) for g in rules.exclude):
        return Decision(False, "excluded in ota_boards.txt", fam)
    dirs = variant_dirs(build_flags, build_src_filter)
    if len(dirs) != 1:
        return Decision(False, f"cannot determine a single variant dir ({dirs})", fam)
    variant = dirs[0]
    if fam == "nrf52" and variant not in rules.nrf52:
        return Decision(False, f"nRF52 variant '{variant}' not enabled in ota_boards.txt", fam, variant)
    part = os.path.basename(_join(partitions).strip())
    if fam == "esp32" and part and part in rules.single_app:
        return Decision(False, f"single-app partition table {part}", fam, variant)
    return Decision(True, "enabled", fam, variant, hw_tag(rules, variant, env_name),
                    ml.target_id_for_env(env_name), esp32=(fam == "esp32"))


def decide_from_config(cfg, rules: Optional[Rules] = None) -> Dict[str, Decision]:
    """cfg = `pio project config --json-output` ([[section, [[key, value], ...]], ...]). env name -> Decision."""
    rules = rules or load_rules()
    out: Dict[str, Decision] = {}
    for section, opts in cfg:
        if not section.startswith("env:"):
            continue
        o = {k: v for k, v in opts}
        name = section[4:]
        out[name] = decide(name, o.get("platform", ""), o.get("build_flags", ""), o.get("build_src_filter", ""),
                           o.get("board_build.partitions", ""), rules)
    return out
