# External PA calibration

The RadioLib wrappers normally take TX power in radio drive dBm. A variant
can opt into estimated connector dBm with one of these definitions. Keep
`LORA_TX_POWER` and `MAX_LORA_TX_POWER` in the same connector units.

| Definition | Use | Example |
| --- | --- | --- |
| `LORA_PA_GAIN_DB` | Constant gain in whole dB | [RAK3401 with RAK13302](../variants/rak3401/platformio.ini) uses 8 dB gain. Requesting 30 dBm sets 22 dBm drive. |
| `LORA_PA_CALIBRATION` | One measured curve | `{{0, 136}, {1, 162}, {2, 184}}` |
| `LORA_PA_PROFILE` | A board with selectable gain | Use a jumper setting and a software gain switch to select a curve. |

Use constant gain only over a range where the PA is linear. Select a valid
startup drive and limit the maximum request to the board's safe drive plus
gain. RadioLib's chip limits do not protect an external PA.

The [RAK13302 measurements at 5 V](https://docs.rakwireless.com/product-categories/wisblock/rak13302/datasheet/#transmit-power-vs-peak-current)
cover 9–30 dBm output. Below 9 dBm the fixed gain is an extrapolation.
The old RAK3401 default of 22 dBm drive migrates to 30 dBm at the connector.

A curve is an array of `{drive dBm, measured connector dBm × 10}` pairs.
Include only usable drive levels. Choose the highest measured output at or
below the requested ceiling, breaking ties in favor of lower drive. The CLI
and companion reject requests outside the supported range. If no drive can
meet a saved ceiling, transmission is blocked until a valid value is set.
Check the setting locally before deploying an upgraded node. Leave a margin
for frequency, supply and device variation when setting an RF limit.

For selectable gain, define `LORA_PA_PROFILE` in the build flags and implement
`int8_t boardPaDrive(int8_t dbm, bool forTx)` in the variant. Use
`paPointForOutput` to search each applicable curve. Return `PA_NO_DRIVE`
when no point qualifies. Only stage gain changes when `forTx` is true.
Apply them in `onBeforeTransmit()` after the radio accepts the drive.
Also implement `int8_t boardLegacyTxPower(int8_t drive, bool highGain)`
to convert a saved drive using the old gain setting without changing pins.
See [Station G3](../variants/station_g3_esp32/target.cpp) for an example.

## Upgrading

On first load, calibrated builds convert the saved `radio.tx` drive to a
whole-dBm ceiling and save it as `radio.tx_out`. The old `fem_txgain`
field is read for migration and omitted on save. Older binary preferences
use the same conversion with default gain. Terminal chat marks the converted
value in a previously unused byte of its binary settings file.
Missing settings keep the build default.

For measured curves, migration preserves the previous estimated output
when possible and steps down when rounding up would increase it. Drives
above the table use its last drive step. Drives below the first measurement
block TX until a supported limit is set locally.

Set `LORA_PA_LEGACY_MAX_DRIVE` to the old radio maximum if earlier builds
also stored connector limits in `radio.tx`. Values above it are preserved.
On GAT562 and Station G3, experimental builds that saved connector limits
of 22 dBm or less are indistinguishable from raw drive settings. Reapply
those limits locally before using the radio.
