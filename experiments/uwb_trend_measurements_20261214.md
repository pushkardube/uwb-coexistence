# UWB distance, yaw, and TX gain measurements

The [Zephyr firmware and USB collector](../samples/corridor_boards/README.md)
ran on DWM3001CDKs at 850 kbps and 6.81 Mbps. The transmitter ranged to each
receiver and sent 100 numbered packets per burst. When two receivers were
connected, both listened to the same bursts. The fixed reference was RX1
and the moving receiver was RX2.

| Capture | Hardware result | Files |
|---|---|---|
| As-placed bench | RX1 measured 0.709 m and received 400/400 packets at two settings and both rates. | [Burst counts](data/2026-12-14/bench_as_placed/bursts.csv) · [RSSI](data/2026-12-14/bench_as_placed/packets.csv) · [Session](data/2026-12-14/bench_as_placed/session.json) |
| Five-position distance sweep | RX2 received 1,498/1,500 at each rate from 0.372 to 2.292 m. Its median RSSI fell by about 5.8 dB between the endpoints. RX1 received 1,500/1,500 at 850 kbps and 1,498/1,500 at 6.81 Mbps. | [Burst counts](data/2026-12-14/distance_sweep/bursts.csv) · [RSSI](data/2026-12-14/distance_sweep/packets.csv) · [Conditions](data/2026-12-14/distance_sweep/conditions.csv) · [Plot](data/2026-12-14/distance_sweep/distance.png) · [Session](data/2026-12-14/distance_sweep/session.json) |
| RX yaw at one measured position | At 2.011 m, RX2 median RSSI was 4.71 dB lower at 850 kbps and 5.58 dB lower at 6.81 Mbps at 90° than at 0°. The 180° values were within 0.51 dB of 0°. These are the three captured poses. The return-to-0° check and second distance were pending. | [Burst counts](data/2026-12-14/rx_angle_sweep/bursts.csv) · [RSSI](data/2026-12-14/rx_angle_sweep/packets.csv) · [Session](data/2026-12-14/rx_angle_sweep/session.json) |
| TX gain at fixed geometry | Both receivers received all 1,800 packets across three gain settings and both rates. From highest to lowest gain, median RSSI fell about 13.3 dB on RX1 and 15.1 dB on RX2. | [Burst counts](data/2026-12-14/tx_gain_sweep/bursts.csv) · [RSSI](data/2026-12-14/tx_gain_sweep/packets.csv) · [Conditions](data/2026-12-14/tx_gain_sweep/conditions.csv) · [Plot](data/2026-12-14/tx_gain_sweep/power.png) · [Session](data/2026-12-14/tx_gain_sweep/session.json) |

## Additional orientations

These short captures used full TX gain and three bursts at each rate. Each
pose used the fixed RX1 reference and the same hardware pair of receivers.

| TX yaw | RX2 yaw | RX1 distance | RX2 distance | Capture |
|---:|---:|---:|---:|---|
| 90° | 180° | 1.917 m | 1.895 m | [Burst counts](data/2026-12-14/tx090_rx180/bursts.csv) · [RSSI](data/2026-12-14/tx090_rx180/packets.csv) · [Session and fresh ranges](data/2026-12-14/tx090_rx180/session.json) |
| 180° | 180° | 1.936 m | 1.992 m | [Burst counts](data/2026-12-14/tx180_rx180/bursts.csv) · [RSSI](data/2026-12-14/tx180_rx180/packets.csv) · [Session](data/2026-12-14/tx180_rx180/session.json) |
| 90° | 90°, opposite headings | 1.884 m | 1.850 m | [Burst counts](data/2026-12-14/tx090_rx090_opposite/bursts.csv) · [RSSI](data/2026-12-14/tx090_rx090_opposite/packets.csv) · [Session](data/2026-12-14/tx090_rx090_opposite/session.json) |
| 90° | 90°, opposite headings, repeat | 1.886 m | 1.853 m | [Burst counts](data/2026-12-14/tx090_rx090_opposite_repeat/bursts.csv) · [RSSI](data/2026-12-14/tx090_rx090_opposite_repeat/packets.csv) · [Session](data/2026-12-14/tx090_rx090_opposite_repeat/session.json) |

The TX 90° / RX2 180° burst records carry the earlier 0° pose ranges.
The distances shown above were measured after the burst at the rotated
pose and are included separately in its session file.

DS-TWR measurements are radio estimates. Yaw is the reported physical
setting, and a blank yaw indicates no measured value. RSSI comes from
decoded packets with usable diagnostics and is uncalibrated. The receive
activity counter was inconsistent even when packet sequence and RSSI
records were complete. These measurements establish positive reception
and RSSI capture. A true zero-packet window still needs hardware validation.
