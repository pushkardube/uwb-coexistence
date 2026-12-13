# Basic DS-TWR bench captures

The [Zephyr sample](../../../../samples/basic_dstwr/README.md) was flashed on
DWM3001CDKs using nRF Connect SDK v3.2.4. Both runs used channel 9, 6.81 Mbps,
a 128-symbol preamble and an antenna delay of 16385 DW3000 time units.

| Setup | Responder | Range records | Median range |
|---|---|---:|---:|
| [One responder](one_responder_ranges.csv) | RX1 | 35 | 1.302 m |
| [Two responders](two_responder_ranges.csv) | RX1 | 15 | 0.383 m |
| Same two-responder capture | RX2 | 15 | 0.423 m |

The one-responder capture contains sequences 1–35. The initiator alternated
between RX1 and RX2 in the second capture, which contains sequences 1–30.
Distance estimates are in millimetres. The four intervals are in DW3000
time units. Antenna separation was unrecorded, so these runs establish
successful ranging and repeatability in the bench setups. Absolute
distance accuracy remains unmeasured.
