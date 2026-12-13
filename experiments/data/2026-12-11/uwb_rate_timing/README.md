# One-board UWB rate timing

The [Zephyr timing sample](../../../../samples/uwb_rate_test/README.md) was
flashed on a DWM3001CDK and sent three groups of eight frames per rate.
Both rates used channel 9, a 256-symbol preamble and the same 100-byte
payload with a two-byte FCS.

| Payload rate | Completed transmissions | Median of group means | Calculated airtime |
|---|---:|---:|---:|
| 850 kbps | 24/24 | 1,380 µs | 1,275 µs |
| 6.81 Mbps | 24/24 | 495 µs | 413 µs |

The 102-byte PSDU contains 816 data bits. Three Reed–Solomon blocks add
48 parity bits apiece, for 960 coded bits. The preamble and SFD take
268.657 µs, and the standard PHY header takes 21.538 µs. The coded
payload takes 984.614 µs at 850 kbps and 123.082 µs at 6.81 Mbps.
Adding the fixed portions gives an expected airtime difference of about
862 µs. The measured difference was 885 µs. The MCU measured from
`START_TX` to `TXFRS`, including SPI and status polling overhead.

- [Timing groups](timing.csv)
- [Receiver-side PHY rate capture](../../2026-12-12/uwb_rxbr_validation/README.md)

The flashed `merged.hex` SHA-256 was
`5c307f5eddb04fb530046ef22be18db1787c32a2163abe24463a800167f401f3`.
