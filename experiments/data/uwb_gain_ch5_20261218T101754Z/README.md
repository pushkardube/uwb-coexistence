# Channel 5 TX gain sweep near 1 m

The same board pair as the [channel 9 sweep](../uwb_gain_1m_20261218T083000Z/README.md) faced each other at a DS-TWR median of **0.918 m**. The sweep tested fine codes 0–63 at coarse codes 0–3 and sent three 100-packet bursts per setting and PHY rate. All 1,536 bursts passed validation and each TX power readback matched the requested word.

- Overall reception was **153,381/153,600 (99.86%)**.
- At the lowest setting, 850 kbps delivered **300/300** and 6.81 Mbps delivered **88/300**. Median RSSI among decoded packets was near −96 dB at both rates.
- At fine code 63, coarse 3 added **0.14 dB** at 850 kbps and **1.47 dB** at 6.81 Mbps over coarse 2. Both settings delivered 300/300 packets at both rates. At this placement, coarse 2 at fine code 63 was sufficient for full delivery.

[850 kbps RSSI graph](channel5_850_rssi.png) · [6.81 Mbps RSSI graph](channel5_6810_rssi.png) · [Per-setting summary](analysis/conditions.csv)

[Bursts](full/bursts.csv) · [Packet RSSI](full/packets.csv) · [Session and DS-TWR range](full/session.json)
