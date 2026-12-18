# Channel 9 TX gain sweep near 1 m

760201930 (label 1) was programmed as TX and 760201915 (label 0) as RX1. The reported placement was face-to-face at approximately 1 m. USB carried commands and logs. Packets and DS-TWR used UWB.

The five-setting check measured 0.838 m with DS-TWR and received 3,000/3,000 packets. DS-TWR then measured 0.850 m for the full coarse-2 sweep and 0.943 m for coarse 0 and 1. Five valid ranging samples contributed to each median.

The coarse-2 and lower-coarse stages reported separations that differed by 93 mm. The most direct comparison is the change across fine settings within a stage. The first lower-coarse command was rejected by the transmitter firmware and that capture was preserved separately. The transmitter was rebuilt and reflashed before the fresh lower-coarse capture. [First attempt log](gain_coarse_0_1_first_attempt.log)

The full capture covered **192 TX gain words** and both PHY rates. All **1,152 complete bursts** used 100 packets, with three bursts per gain and rate. Each TX register readback matched the requested word. Fine codes 0–63 were tested at each of coarse codes 0, 1 and 2. The DW3000 manual caps coarse gain at 2 on channel 9. [DW3000 User Manual, Figure 27](https://tracks.caramelfur.dev/docs/DW3000-User-Manual.pdf#page=109)

| Coarse | PHY rate | Received / sent in verified bursts | Unverified zero bursts | RSSI at fine 0 | RSSI at fine 16 | RSSI at fine 63 | Change 16 → 63 |
|---:|---:|---:|---:|---:|---:|---:|---:|
| 0 | 850 kbps | 19,196/19,200 | 0 | -84.34 | -70.28 | -62.93 | 7.35 |
| 0 | 6810 kbps | 19,199/19,200 | 0 | -84.45 | -70.09 | -62.81 | 7.28 |
| 1 | 850 kbps | 19,193/19,200 | 0 | -82.15 | -67.11 | -59.15 | 7.96 |
| 1 | 6810 kbps | 19,187/19,200 | 0 | -82.16 | -67.15 | -59.19 | 7.97 |
| 2 | 850 kbps | 19,185/19,200 | 0 | -80.84 | -65.94 | -57.47 | 8.48 |
| 2 | 6810 kbps | 19,181/19,200 | 0 | -81.06 | -66.10 | -57.67 | 8.43 |

The combined reception rate was **115,141/115,200 (99.949%)**. The 59 misses occurred across a range of gain settings. Every burst with packet misses also logged the same number of receiver errors. The lowest setting (0x00000000) delivered 300/300 at each rate. DGC was enabled in every burst.

RSSI and changes are in dB and come from decoded packets. The table retains blank RSSI where there are no verified readings. Unverified zero windows stay out of the PRR denominator. These readings give relative changes at the fixed placement. An absolute transmit-power measurement would require an independent RF reference.

The original antenna-touching experiment used another board pair. Its original TX-to-RX direction at 850 kbps rose by 0.30 dB between fine codes 16 and 63. Changes in spacing and board pair both matter when comparing the runs. [Original close-gap experiment](../../uwb_gain64_measurements_20261216.md)

## Data

- [Condition summary CSV](gain_conditions.csv)
- [Five-setting bursts](gain_check/bursts.csv) and [packet RSSI](gain_check/packets.csv)
- [Coarse-2 bursts](gain64/bursts.csv) and [packet RSSI](gain64/packets.csv)
- [Coarse-0 and coarse-1 bursts](gain_coarse_0_1/bursts.csv) and [packet RSSI](gain_coarse_0_1/packets.csv)
