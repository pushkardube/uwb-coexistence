# UWB reception measurements collected over Bluetooth

The DWM3001CDK transmitter sent 100 numbered UWB packets per burst at
850 kbps and 6.81 Mbps. The host used Bluetooth for commands and logs.
On December 15, fixed RX1 and moving RX2 listened to the same bursts.
Distances are medians of five valid DS-TWR measurements. TX gain is
a register setting and receiver RSSI is uncalibrated.

| Capture | RX1 distance | RX2 distance and yaw | Gains × repeats per rate | Shared bursts | Files |
|---|---:|---|---:|---:|---|
| Dec 14 bench | 0.152 m | — | 7 × 1 | 14 | [Bursts](data/2026-12-14/ble_as_placed/bursts.csv) · [RSSI](data/2026-12-14/ble_as_placed/packets.csv) · [Session](data/2026-12-14/ble_as_placed/session.json) |
| Dec 15 position 1 | 7.922 m | 0.807 m, 0° | 7 × 3 | 42 | [Bursts](data/2026-12-15/ble_position1_rx0/bursts.csv) · [RSSI](data/2026-12-15/ble_position1_rx0/packets.csv) · [Session](data/2026-12-15/ble_position1_rx0/session.json) |
| Dec 15 position 2 | 7.958 m | 1.868 m, 90° | 5 × 2 | 20 | [Bursts](data/2026-12-15/ble_position2_rx90/bursts.csv) · [RSSI](data/2026-12-15/ble_position2_rx90/packets.csv) · [Session](data/2026-12-15/ble_position2_rx90/session.json) |
| Dec 15 position 3 (~4 m) | 8.169 m | 3.832 m, 90° | 5 × 2 | 20 | [Bursts](data/2026-12-15/ble_position3_rx90_4m/bursts.csv) · [RSSI](data/2026-12-15/ble_position3_rx90_4m/packets.csv) · [Session](data/2026-12-15/ble_position3_rx90_4m/session.json) |
| Dec 15 position 3 (~6 m) | 8.114 m | 5.856 m, 90° carried forward | 5 × 2 | 20 | [Bursts](data/2026-12-15/ble_position3_rx90_6m/bursts.csv) · [RSSI](data/2026-12-15/ble_position3_rx90_6m/packets.csv) · [Session](data/2026-12-15/ble_position3_rx90_6m/session.json) |

The bench receiver decoded 1,399 of 1,400 transmitted packets. At the
weakest setting, `0x02020202`, RX2 decoded 200/200, 159/200, and 8/200
packets at 6.81 Mbps over the three 90° positions in order of increasing
distance. RX2 decoded 200/200 at 850 kbps at each of those positions. At
5.856 m with the weakest gain, median RSSI was −95.90 dB at 850 kbps
(200 samples) and −95.86 dB at 6.81 Mbps (eight samples). RSSI describes
decoded packets with diagnostics.

The two position 3 rows represent separate captures. RX1 rotated 90°
relative to its preceding orientation for the ~4 m capture, with absolute
yaw unmeasured. RX1 was reported at 180° for the ~6 m capture. Three RX1
gain/rate conditions in the ~4 m capture include an `unverified_zero`
burst, so leave their aggregate PRR blank. The position 2 CSV retains a
failed BLE attempt alongside its successful retry. Use the successful
retry when calculating PRR.
