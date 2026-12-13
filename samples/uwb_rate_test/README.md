# One-board UWB rate test

The [code walkthrough](CODE_EXPLAINED.md) explains what each function does and
where the timing interval starts and ends.

This transmitter sends eight frames at 850 kbps, then eight at 6.81 Mbps. It
repeats the two groups with a pause between them. Both groups use channel 9, a
256-symbol preamble, the standard PHY header, and identical 100-byte data plus
the two-byte FCS. USB serial prints the mean, shortest and longest time from
the transmit command to the radio’s frame-sent flag for each group.

## Build and flash one board

From the `uwb-coexistence` root, build with the repo's NCS environment.

```sh
source tools/ncs_env.sh
export XDG_CACHE_HOME="$PWD/build/.host_cache"
export CCACHE_DIR="$PWD/build/.ccache"
west build -b decawave_dwm3001cdk -d build/uwb_rate_test samples/uwb_rate_test -- -DUSER_CACHE_DIR="$XDG_CACHE_HOME/zephyr"
```

Connect the J-Link USB port, then flash the board using its probe serial.

```sh
export NRFUTIL_HOME="$PWD/build/.nrfutil"
west flash -d build/uwb_rate_test --skip-rebuild -r nrfutil --dev-id PROBE_SERIAL
```

Open the board's J-Link serial port at **115200 baud**. Each group should show
`8/8 TX done`. The **850 kbps** group should have the larger mean duration.

The [bench capture and timing calculation](../../experiments/data/2026-12-11/uwb_rate_timing/README.md)
recorded 24 transmissions at each rate. A separate
[receiver readback capture](../../experiments/data/2026-12-12/uwb_rxbr_validation/README.md)
checked the rate in the DW3000 receive frame information register.

## See the timing on a scope

Connect the probe to **J10 pin 15 (P0.28)** and ground to **J10 pin 14**.
The pin goes high before `START_TX` and low when the code detects `TXFRS`.
Trigger on the rising edge and measure a single high pulse at a time. The
slower group is sent first. [DWM3001CDK connector pinout](https://www.mouser.com/catalog/specsheets/Qovro_7-7-2022_DWM3001CDK%20Quick%20Start%20Guide.pdf#page=5)

| Rate | Calculated on-air time per frame |
|---|---:|
| 850 kbps | 1.275 ms |
| 6.81 Mbps | 0.413 ms |

Expect the slower pulse to be about **0.86 ms longer**. The GPIO and USB
measurements also include SPI command and polling time. An RF instrument
during transmission measures the on-air interval directly. The calculated
times include the PHY header and Reed–Solomon parity for this frame length.
[DW3000 symbol timings](https://www.mouser.com/catalog/specsheets/Qorvo_DW3000.pdf#page=22) ·
[DW3000 coding overhead](https://tracks.caramelfur.dev/docs/DW3000-User-Manual.pdf#page=21)
