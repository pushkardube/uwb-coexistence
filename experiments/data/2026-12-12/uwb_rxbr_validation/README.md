# Receiver-side UWB rate readback

In this two-board checked-ranging capture, the initiator alternated
850 kbps and 6.81 Mbps for Poll and Final. The responder kept its
configuration and transmitted replies at 850 kbps. Both boards used
channel 9, a 256-symbol preamble and the standard PHY header.

After validating each Final's CRC, length and sequence, the responder
read `RX_FINFO.RXBR` and returned it in the UWB Result. The initiator
forwarded the requested and reported rates over BLE.

| Initiator rate | Attempts | Matching readbacks | Mismatches | No report |
|---|---:|---:|---:|---:|
| 850 kbps | 110 | 110 | 0 | 0 |
| 6.81 Mbps | 109 | 106 | 0 | 3 |

The [selected measurement fields](receiver_rate_readback.csv) preserve
all 219 attempts. Blank readbacks indicate an exchange without a
valid Result. This capture validates receiver rate readback for the
bench pair.
