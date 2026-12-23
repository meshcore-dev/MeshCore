# Station G3 TX power

**Before upgrading**, leave PA PL1 open for GPIO control and match the build
to PA PL2 in [platformio.ini](platformio.ini). Firmware cannot read PL2.
The default build assumes PL2 is open. Level 4 requires at least 10 V DC.

| PA PL2 | Build flag | Lower rail | Higher rail | Supported limits |
| --- | --- | --- | --- | --- |
| Open | `LORA_PA_PROFILE=0` | Level 1 | Level 3 | 17–36 dBm |
| Short | `LORA_PA_PROFILE=1` | Level 2 | Level 4 | 18–37 dBm |

**Check the saved TX value locally.** Existing numbers now mean connector
dBm. A saved value below the supported range, including the old default
of 7, blocks transmission. Use `set tx 22` for the new default.

`set tx` limits estimated connector power. `get tx` returns the requested
limit. The board ignores the old `radio.fem.txgain` preference. RX gain
remains independent.

The board uses the lower rail throughout its range. Above that range,
it raises PL1 only if the higher rail gives more output within the limit.
For example, with PL2 open, `set tx 33` selects level 1 at 32.9 dBm.
`set tx 34` selects level 3 at 33.5 dBm. Changes take effect at the start
of the next transmission.

The curves use [BQ Voyage's typical 868 MHz measurements](https://wiki.bqvoy.com/en/devkits/station-g3)
for the BQ35LORA900V1M. Allow for variation with frequency and hardware.
