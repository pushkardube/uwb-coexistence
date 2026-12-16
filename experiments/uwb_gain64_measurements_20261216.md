# UWB receiver RSSI across 64 TX gain settings

Two DWM3001CDKs faced each other at the operator's fixed placement. The
second run exchanged the TX and RX firmware roles with both boards in the
same positions. Both UWB packet sweeps used USB for host logging. DS-TWR
returned no valid range in either direction, so the dataset leaves distance
blank. The antenna gap was not measured.

Both runs held coarse gain at 2 and swept all 64 fine codes. For fine code
`f`, each byte of the TX gain word is `(f << 2) | 2`. The words range from
`0x02020202` to `0xFEFEFEFE` in increments of four per byte. Each run sent
three 100-packet bursts per gain and PHY rate in the same randomized order.
All 384 bursts in each direction reported valid packet counts and matching
TX gain readback.

| Direction | PHY rate | Received / sent | Median RSSI at lowest → highest gain | Spearman ρ |
|---|---:|---:|---:|---:|
| A → B | 850 kbps | 18,885 / 19,200 (98.36%) | −56.33 → −43.50 dB | 0.881 |
| A → B | 6.81 Mbps | 18,853 / 19,200 (98.19%) | −56.49 → −43.55 dB | 0.899 |
| B → A | 850 kbps | 18,894 / 19,200 (98.41%) | −56.52 → −43.76 dB | 0.865 |
| B → A | 6.81 Mbps | 18,848 / 19,200 (98.17%) | −56.49 → −43.90 dB | 0.814 |

For each gain and rate, pool RSSI from decoded packets across the three
bursts and take the median. Spearman ρ compares the 64 medians to the fine
gain codes. At both rates, the median of the 64 matched per-setting RSSI
differences (B → A minus A → B) was −0.26 dB. RSSI is an uncalibrated
estimate for this board pair and placement.

| Capture | Files |
|---|---|
| A → B | [Burst counts](data/2026-12-16/gain64_forward/bursts.csv) · [Per-packet RSSI](data/2026-12-16/gain64_forward/packets.csv) · [Session](data/2026-12-16/gain64_forward/session.json) |
| B → A | [Burst counts](data/2026-12-16/gain64_reversed/bursts.csv) · [Per-packet RSSI](data/2026-12-16/gain64_reversed/packets.csv) · [Session](data/2026-12-16/gain64_reversed/session.json) |

See the [USB capture and analysis guide](../samples/corridor_boards/README.md#64-setting-gain-sweep)
for the gain list and commands.
