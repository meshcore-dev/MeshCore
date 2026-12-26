#!/usr/bin/env python3
"""Tests for ota_enable.py / ota_boards.txt (pytest-compatible, no PlatformIO needed)."""

from __future__ import annotations

import os
import tempfile

import motalib as ml
import ota_enable as oe

R = oe.load_rules()
ESP = "platformio/espressif32@6.11.0"
NRF = "nordicnrf52"


def _d(env, platform, flags="", srcf="", parts=""):
    return oe.decide(env, platform, flags, srcf, parts, R)


def test_esp32_default_on_with_dir_tag():
    d = _d("Foo_repeater", ESP, "-I variants/foo_board", "+<../variants/foo_board>")
    assert d.enabled and d.esp32 and d.hw_id == "foo_board"
    assert d.target_id == ml.target_id_for_env("Foo_repeater")


def test_fielded_tags_unchanged():
    assert _d("RAK_4631_repeater", NRF, "-I variants/rak4631").hw_id == "RAK4631"
    assert _d("Heltec_v3_repeater", ESP, "-I variants/heltec_v3").hw_id == "Heltec_v3"
    assert _d("Heltec_WSL3_repeater", ESP, "-I variants/heltec_v3").hw_id == "Heltec_WSL3"
    assert _d("Heltec_t096_repeater", NRF, "-I variants/heltec_t096").hw_id == "Heltec_t096"


def test_nrf52_is_per_variant_dir_not_board():
    assert _d("X_repeater", NRF, "-I variants/xiao_nrf52").enabled
    off = _d("Y_repeater", NRF, "-I variants/wio_wm1110")          # same family, not listed
    assert not off.enabled and "not enabled" in off.reason
    # a non-listed variant that reuses board=rak4631 must stay off
    assert not _d("Z_repeater", NRF, "-I variants/some_new_variant").enabled


def test_variant_dir_from_src_filter_only():
    assert _d("A_repeater", NRF, "", "+<../variants/xiao_nrf52> +<helpers/*.cpp>").enabled


def test_kiss_modem_never_enabled():
    assert not _d("Foo_kiss_modem", ESP, "-I variants/foo", "+<../examples/kiss_modem/*.cpp>").enabled
    assert not _d("RAK_4631_kiss_modem", NRF, "-I variants/rak4631", "+<../examples/kiss_modem/*.cpp>").enabled


def test_other_platforms_never_enabled():
    for p in ("raspberrypi", "ststm32", "native"):
        assert not _d("Q", p, "-I variants/rak4631").enabled


def test_esp32_exclusions_and_single_app_partitions():
    assert not _d("Meshimi_repeater_", ESP, "-I variants/xiao_c6").enabled
    assert not _d("Meshimi_companion_radio_ble_", ESP, "-I variants/xiao_c6").enabled
    assert not _d("Other_repeater", ESP, "-I variants/xiao_c6", "", "max_app_4MB.csv").enabled
    assert _d("Other_repeater", ESP, "-I variants/xiao_c6", "", "min_spiffs.csv").enabled


def test_split_tags():
    assert _d("WioTrackerL1Eink_repeater", NRF, "-I variants/wio-tracker-l1").hw_id == "wio-tracker-l1-eink"
    assert _d("WioTrackerL1_repeater", NRF, "-I variants/wio-tracker-l1").hw_id == "wio-tracker-l1"


def test_new_nrf52_variants_enabled():
    for v in ("sensecap_solar", "minewsemi_me25ls01"):
        assert _d("E_repeater", NRF, "-I variants/" + v).enabled


def test_all_tags_fit_and_ambiguous_dir_refused():
    assert all(len(t.encode()) <= 32 for _, _, t in R.tags)
    assert not _d("Amb", ESP, "-I variants/a -I variants/b").enabled


def test_rule_file_syntax_errors_are_loud():
    with tempfile.NamedTemporaryFile("w", suffix=".txt", delete=False) as f:
        f.write("bogus rule\n")
    try:
        try:
            oe.load_rules(f.name)
            assert False, "expected ValueError"
        except ValueError:
            pass
    finally:
        os.unlink(f.name)
