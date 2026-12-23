# External PA calibration

The RadioLib wrappers normally take TX power in radio drive dBm. A variant
can opt into estimated connector dBm with one of these definitions. Keep
`LORA_TX_POWER` and `MAX_LORA_TX_POWER` in the same connector units. Existing
saved numbers keep their values, so check the TX setting after upgrading.

| Definition | Use | Example |
| --- | --- | --- |
| `LORA_PA_GAIN_DB` | Constant gain in whole dB | With gain 12, requesting 22 dBm sets 10 dBm drive. |
| `LORA_PA_CALIBRATION` | One measured curve | `{{0, 136}, {1, 162}, {2, 184}}` |
| `LORA_PA_PROFILE` | A board with selectable gain | Use a jumper setting and a software gain switch to select a curve. |

Use constant gain only over a range where the PA is linear. Select a valid
startup drive and limit the maximum request to the board's safe drive plus
gain. RadioLib's chip limits do not protect an external PA.

A curve is an array of `{drive dBm, measured connector dBm × 10}` pairs.
Include only usable drive levels. The nearest output wins, with ties going
to the lower drive. Out-of-range requests select the nearest endpoint.

For selectable gain, define `LORA_PA_PROFILE` in the build flags and implement
`int8_t boardPaDrive(int8_t dbm)` in the variant. The macro value can identify a
hardware configuration. The function can use `paDriveForOutput` with the
selected table. It must work at radio initialization and must not write pins.
The wrapper checks the drive again before each TX, then the board applies
its selected mode in `onBeforeTransmit()`.
