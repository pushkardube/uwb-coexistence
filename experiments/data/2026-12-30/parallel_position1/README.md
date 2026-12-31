# Spatial reuse geometry · Parallel position 1

Links were placed in parallel about 2.4 m apart by the operator, with about 1 m between each transmitter and its receiver. UWB used channel 9. The laptop controlled the boards and downloaded logs over BLE. Link A was board 3 → 5. Link B was board 8 → 10.

| Path | DS-TWR median | Valid samples |
|---|---:|---:|
| 3 → 5 | 0.936 m | 5 |
| 3 → 10 | 2.244 m | 5 |
| 8 → 5 | 2.208 m | 5 |
| 8 → 10 | 0.969 m | 5 |

Each rate and gain used three 100-packet bursts per condition. Both-active trials requested a zero TX offset. That gain was applied to both transmitters.

| Rate | Gain | A alone | A overlapping | B alone | B overlapping | A overlap RSSI | B overlap RSSI | Estimated overlaps |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| 6.81 Mbps | `0xFEFEFEFE` | 298/300 (99.3%) | 293/300 (97.7%) | 299/300 (99.7%) | 142/300 (47.3%) | -63.7 dB | -62.7 dB | 300/300 |
| 6.81 Mbps | `0x22222222` | 300/300 (100.0%) | 299/300 (99.7%) | 300/300 (100.0%) | 163/300 (54.3%) | -76.0 dB | -74.9 dB | 300/300 |
| 0.85 Mbps | `0xFEFEFEFE` | 299/300 (99.7%) | 299/300 (99.7%) | 299/300 (99.7%) | 131/300 (43.7%) | -63.6 dB | -59.8 dB | 300/300 |
| 0.85 Mbps | `0x22222222` | 300/300 (100.0%) | 299/300 (99.7%) | 300/300 (100.0%) | 160/300 (53.3%) | -76.1 dB | -75.0 dB | 300/300 |

RSSI is the firmware estimate from packets with valid diagnostics. The overlap counts use the TX timestamps and estimated packet airtime. They describe the TX end, with propagation delays uncorrected.

## Inference

Both links delivered at least 99.3% alone. During overlap, link A delivered 97.7–99.7% and link B delivered 43.7–54.3%. Both-active trials always used board 3 to send the timing marker, so this run cannot distinguish the effect of the setup geometry from the effect of which transmitter started the schedule.

Lowering both gains improved link B's delivery during overlap by 7.0 percentage points at 6.81 Mbps and 9.7 points at 850 kbps. Since both gains changed together, this result describes the combined setting for these two links.

## Capture files

[Burst counts](bursts.csv) · [Packet RSSI](packets.csv) · [TX timing](timing.csv) · [DS-TWR ranges](ranges.json) · [Session settings](session.json)

Raw BLE transcripts: [TX A](board_tx_a_ble.log), [RX A](board_rx_a_ble.log), [TX B](board_tx_b_ble.log), [RX B](board_rx_b_ble.log).
