# GAT562 30S transmit power

Set TX power in whole dBm at the antenna connector. The default is 30 dBm.
MeshCore saves and displays the requested value. The radio selects the highest
[measured output at 869 MHz](https://shop.mtoolstec.com/gat562-30s-tx-power-settings-869mhz-output-reference.html)
at or below the request and uses the lower drive on ties. For example, `set tx 27` selects 9 dBm drive
(26.8 dBm measured), and `get tx` returns 27.

The measurements span 13.6 to 30 dBm. Use `set tx 14` through `set tx 30`. A saved value below 14 blocks TX until corrected locally. Actual output can vary with frequency and hardware.

**On upgrade**, a saved 22 dBm drive becomes a 30 dBm connector limit
automatically. A saved 9 becomes 27. If you ran an experimental build
that already used connector power, see the [upgrade notes](../../docs/pa_calibration.md#upgrading).
