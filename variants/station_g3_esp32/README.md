# Station G3 TX power

The default build keeps the existing SX1262 drive settings. To request
estimated connector dBm, leave PA PL1 open for GPIO control and select the
matching calibrated line in [platformio.ini](platformio.ini) in place of
the raw drive line. Firmware cannot read the PA PL2 jumper.

| PA PL2 jumper | Build flag | `radio.fem.txgain off` | `radio.fem.txgain on` |
| --- | --- | --- | --- |
| Open | `-D LORA_PA_PROFILE=0` | Level 1 | Level 3 |
| Short | `-D LORA_PA_PROFILE=1` | Level 2 | Level 4 |

Use `set radio.fem.txgain on` or `set radio.fem.txgain off` to select the
mode. A TX power request never switches modes automatically. For example,
with PL2 open, `set tx 27` selects 13 dBm drive in level 1 and 11 dBm in
level 3. Check any saved TX setting when changing between builds.

The curves use [BQ Voyage's typical 868 MHz measurements](https://wiki.bqvoy.com/en/devkits/station-g3)
for the BQ35LORA900V1M. Output varies by frequency and device. Requests
outside the selected curve use its nearest endpoint. Follow the vendor's
supply requirements, including at least 10 V DC for level 4.
