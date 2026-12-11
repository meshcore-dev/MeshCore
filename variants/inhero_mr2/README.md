# Inhero MR2

Purpose-built solar repeater board: RAK4630 (nRF52840 + SX1262), BQ25798
buck/boost charger with universal 3.6–24 V solar input and MPPT, INA228
coulomb counter, RV-3028 RTC, BME280 environment sensor, 45 × 40 mm,
CE-certified (RED 2014/53/EU).

Supports Li-ion, LiFePO4, LTO and Na-ion battery profiles, solar-input recovery
and RTC wakeup after low-voltage sleep. An optional installation altitude
(`set board.altitude <metres>`) enables QNH pressure telemetry from the BME280.

The manually selected `naion1slt` profile (`set board.bat naion1slt`) uses a
3.65 V charge limit instead of `naion1s`'s 3.90 V; all other profile parameters
are identical. It is intended for frost charging of Na-ion cells rated for
that use. It does not switch automatically with temperature.

The charger uses a 2.50 V minimum system voltage and reapplies the MPPT preference
after restoring the battery profile. `get board.mpptdiag` reports the requested
and actual MPPT state, voltage/current settings and minimum-system status.

Power-management optimizations combine averaged voltage monitoring, checked
RTC wake scheduling and a one-hour recovery interval. RTC configuration is
persisted for the MR2 supply arrangement without a separate backup battery.

Changing battery profiles, including between `naion1s` and `naion1slt`, resets
charging settings to 200 mA, MPPT off, frost charging off, no user-set capacity
and no user JEITA override. Reapplying the same profile preserves settings
and SOC. Enabling `board.jeitaignore` for a
JEITA-controlled chemistry requires an explicit `board.batcap` and charge
current strictly below 0.05C; rejected requests are not saved for later.

Build environments:

```bash
pio run -e Inhero_MR2_repeater
pio run -e Inhero_MR2_repeater_bridge_rs232
pio run -e Inhero_MR2_sensor
```

Full documentation — quick start, datasheet, battery chemistry guide, power
management, telemetry, CLI reference and FAQ — is maintained by the manufacturer:

- [English documentation](https://docs.inhero.de/en/mr2/)
- [Deutsche Dokumentation](https://docs.inhero.de/mr2/)
- [Documentation sources in the vendor fork](https://github.com/liekmarflow/MeshCore/tree/main/variants/inhero_mr2/docs)
