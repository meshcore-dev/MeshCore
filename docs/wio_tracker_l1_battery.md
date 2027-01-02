# Wio Tracker L1 Pro battery gauge

The Wio Tracker L1 USB and BLE companion firmware includes a software battery gauge for the L1 Pro's nominal 2000 mAh battery. It estimates charge used from time spent with the radio, display and GPS active; it does not measure battery current. The battery icon and self telemetry use this estimate, so switching screens no longer changes the percentage through a fresh voltage reading.

## Reading the battery page

Use left/right on the home screen to find the battery page. It shows:

- Percentage, estimated remaining mAh and averaged battery voltage. The percentage falls while running on battery and rises while charging. After a reboot it starts from an approximate voltage estimate, so it can jump.
- Charger status: `charging`, `charged` while waiting for the full-charge hold, or `full` once the charger's DONE signal has stayed active for 1 minute. The icon changes from a bolt to a plug at `full`; only this qualified full charge sets the display to 100%.
- `cyc`: equivalent full discharge cycles. Partial discharges add up: two half discharges count as one cycle.
- `cap`: learned usable capacity in mAh and an estimated percentage of the nominal 2000 mAh, or `not calibrated`. This is capacity counted by the software model down to the shutdown threshold, not a measurement of chemical capacity or battery health. It can exceed the nominal value when the current model overestimates consumption.
- `measuring ...mAh` while a discharge from full is being counted (see below), or `save failed` if the latest save of the gauge state failed; failed saves are retried.

The percentage describes the charge usable before automatic shutdown. The default shutdown threshold is about 3.3 V under load, after three low averaged readings roughly 5 seconds apart. Shutdown uses voltage, so it can occur before the estimate reaches 0%; reaching an estimated 0% alone does not turn the device off.

## How capacity is learned

There is no calibration procedure to start. Every discharge that begins at `full` and ends in the automatic low-battery shutdown is a measurement:

1. Charge until the page shows `full` (the charger's DONE signal held for 1 minute; a high voltage alone is not enough).
2. Unplug USB. The page shows `measuring ...mAh` and the count grows as the device is used.
3. If the device runs down to the low-battery shutdown, the counted mAh becomes the new `cap`. The next boot uses it.

Any later full-to-shutdown discharge replaces `cap` with its own result, so the value follows the battery's current condition. A run is dropped without changing `cap` when USB is reconnected or the charger starts charging, when the device reboots or is turned off manually, when gauge accounting stops for more than 60 seconds, or when the result is outside half to twice the nominal capacity. Until the first complete run the gauge uses the nominal 2000 mAh.

A change to the firmware's gauge configuration discards the learned capacity, since it was counted by a different model; cycle counts are kept.

## Limits of the estimate

The gauge assumes no solar input: some solar charging conditions cannot be distinguished from battery discharge, and a discharge on solar can teach a `cap` that is too large. The TX current model assumes 22 dBm; changing transmit power biases the estimate and does not automatically invalidate a calibration. A change in the balance of GPS, screen and radio use can also change its accuracy.

Unplugging before the full-charge hold can cause a visible percentage drop: voltage falls after charging stops, and the gauge starts a new provisional estimate. Learned capacity and cycle counts survive reboots, but remaining charge does not. A factory reset erases the learned capacity.
