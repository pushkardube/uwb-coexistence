# Parallel links, packet timing comparison

Parallel position 1 repeated with nominal 1 m links spaced 2.4 m apart. Links are boards 3 → 5 and 8 → 10. The measured cross paths were 0.172 m and 0.457 m longer than in the [previous capture](../../2026-12-30/parallel_position1/README.md). Compare the timing settings within this run, where placement stayed fixed.

Channel 9, 6.81 Mbps, and `0xFEFEFEFE` on both transmitters. Each condition has three bursts of 100 packets. Board 3 sends the timing markers in every condition. Negative offsets schedule board 8 before board 3. The three offsets were tested in a different order in each repeat.

| Path | DS-TWR median | Samples |
|---|---:|---:|
| 3 → 5 | 0.918 m | 5 |
| 8 → 10 | 0.916 m | 5 |
| 3 → 10 | 2.416 m | 5 |
| 8 → 5 | 2.665 m | 5 |

| B offset requested | B offset measured, min / median / max (µs) | Estimated overlap | 3 → 5 PRR | Board 5 foreign | 8 → 10 PRR | Board 10 foreign |
|---|---|---:|---:|---:|---:|---:|
| Alone | — | — | 299/300 (99.7%) | — | 297/300 (99.0%) | — |
| -8 µs | -7.993 / -7.147 / -6.271 | 300/300 | 13/300 (4.3%) | 287 | 299/300 (99.7%) | 0 |
| +0 µs | +0.006 / +0.859 / +1.784 | 300/300 | 290/300 (96.7%) | 10 | 217/300 (72.3%) | 82 |
| +8 µs | +8.009 / +8.855 / +9.722 | 300/300 | 299/300 (99.7%) | 0 | 25/300 (8.3%) | 274 |

Measured offsets come from the transmit timestamps and timing markers. Foreign frames are valid frames that the receiver decoded and rejected because the trial token belonged to the other link.

## Inference

Changing the packet order reversed which link received nearly all of its packets. When board 8 led, board 5 decoded 287 foreign frames and accepted 13 intended frames. When board 3 led by a similar amount, board 10 decoded 274 foreign frames and accepted 25 intended frames. This supports the explanation that a head start helps the earlier frame capture the receiver during overlap. Board 3 kept sending the timing markers in every overlap trial, so the reversal followed the order of the data packets.

The zero-offset setting delivered 507 of 600 intended packets across the two links, the highest total among the three overlap settings tested. Board 3 still led by an estimated 0.006–1.784 µs. At board 10, board 8 delivered 69 of the first 75 intended packets across the three bursts and 26 of the last 75 as board 3's lead grew. Board 10 decoded 82 foreign frames and recorded one receive error. Board 8's isolated median RSSI at board 10 was about 8.9 dB higher than board 3's. Together these observations support earlier preamble acquisition as an explanation for the loss, though the preamble lock itself was not logged. These results are for one layout, one PHY rate, and one gain pair.

## Capture files

[Burst counts](bursts.csv) · [Packet RSSI](packets.csv) · [TX timing](timing.csv) · [DS-TWR ranges](ranges.json) · [Session settings](session.json)

Raw BLE transcripts: [TX A](board_tx_a_ble.log), [RX A](board_rx_a_ble.log), [TX B](board_tx_b_ble.log), [RX B](board_rx_b_ble.log).
