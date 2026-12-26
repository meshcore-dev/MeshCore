# GAT562 30S transmit power

Set TX power in whole dBm at the antenna connector. The default is 30 dBm.
MeshCore saves and displays the requested value. The radio selects the nearest
[measured output at 869 MHz](https://shop.mtoolstec.com/gat562-30s-tx-power-settings-869mhz-output-reference.html)
and uses the lower drive on ties. For example, `set tx 27` selects 9 dBm drive
(26.8 dBm measured), and `get tx` returns 27.

The measurements span 13.6 to 30 dBm. Requests outside that range use the
nearest endpoint. Actual output can vary with frequency and hardware.

**After upgrading**, check your TX setting. Existing values are interpreted
as connector power. If you previously used 22 for maximum power, use 30.
