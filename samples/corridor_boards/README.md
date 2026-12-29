# UWB reception on DWM3001CDKs

This sample uses one transmitter and up to two receivers to measure DS-TWR
distance, one-way packet reception, and per-packet RSSI. The USB collector
identifies the boards by J-Link serial, arms the receivers before each
burst, and closes their receive windows after TX completes. Both receivers
listen to the same numbered UWB frames.

The ranging exchange uses Poll, Response, and Final, followed by a Result
that returns the distance to TX. Ranging runs at 6.81 Mbps with gain
0xFEFEFEFE. The collector saves the median when three or more of up to
five successful samples are available within seven attempts. At each
position, range with the moving receiver facing TX before rotating it.
Antenna delay uses the sample's starting value. Absolute distance
accuracy requires calibration.

Each data burst uses channel 9, a 128-symbol preamble, 100 numbered
packets, and a 15 ms delay after each send. The collector selects
850 kbps or 6.81 Mbps and the TX gain register word per burst. It checks
the TX register readback and the receive PHY rate reported by RXBR.
RSSI is a DGC-corrected Ipatov estimate at the receiving board.

## Build and flash

From the repository root:

```sh
source tools/ncs_env.sh
export NRFUTIL_HOME="$PWD/build/.nrfutil"

west build -b decawave_dwm3001cdk -d build/corridor_tx samples/corridor_boards -- -DCORRIDOR_ROLE=0 -DCORRIDOR_RECEIVERS=2
west build -b decawave_dwm3001cdk -d build/corridor_rx1 samples/corridor_boards -- -DCORRIDOR_ROLE=1
west build -b decawave_dwm3001cdk -d build/corridor_rx2 samples/corridor_boards -- -DCORRIDOR_ROLE=2

west flash -d build/corridor_tx --skip-rebuild -r nrfutil --dev-id TX_PROBE
west flash -d build/corridor_rx1 --skip-rebuild -r nrfutil --dev-id RX1_PROBE
west flash -d build/corridor_rx2 --skip-rebuild -r nrfutil --dev-id RX2_PROBE
```

For a dedicated one-receiver build, set `CORRIDOR_RECEIVERS=1` on TX and
use RX1. The two-receiver TX can also be used with RX1 alone. Check the
connected probe serials with `nrfutil device list`.

## Collect and analyze

Use system Python with PySerial and Linux J-Link serial ports. Replace the
probe placeholders in these examples with the connected boards' serials.

```sh
python3 tools/collect_uwb_trends.py --test bench --as-placed \
  --tx TX_PROBE --rx1 RX1_PROBE --out experiments/data/bench_run

python3 tools/collect_uwb_trends.py --test distance --moving-receiver 2 \
  --tx TX_PROBE --rx1 RX1_PROBE --rx2 RX2_PROBE \
  --out experiments/data/distance_run

python3 tools/collect_uwb_trends.py --resume --out experiments/data/distance_run

python3 tools/analyze_uwb_trends.py experiments/data/distance_run \
  --axes distance --out build/distance_plots
```

In the three-board example, RX1 stays fixed and RX2 moves. Keep TX still,
mount the receivers upright at the same antenna height, and define RX2
yaw 0° as facing TX. Use the collector's prompts to confirm each physical
placement. The `angle` and `power` presets repeat the same burst procedure
with configurable angles and gain settings. Each power word uses four
equal bytes with coarse gain 2. Receiver yaw stays blank when unmeasured.
The analysis script uses Matplotlib for plots.

The collector saves resumable burst checkpoints, raw UART logs, a session
file, `bursts.csv`, and `packets.csv`. A missing RSSI sample stays blank
even when its packet contributed to PRR. The receiver activity counter
was inconsistent on the bench. Zero-count rows are preserved with
`unverified_zero` status and blank PRR. The
[hardware results](../../experiments/uwb_trend_measurements_20261214.md)
describe the verified capture scope.

## 64-setting gain sweep

Use one TX and one RX1. Keep both boards facing each other at fixed
positions and record the placement in the session notes. The standard
collector requires a verified DS-TWR distance before starting a new
capture. For the role-reversal comparison, flash each board with the
opposite role, keep the placement fixed, and use a new output directory.

Run this gain list in Bash from the repository root. Set `TX_PROBE` and
`RX1_PROBE` to the numeric J-Link serials before starting.

```bash
powers=()
for ((fine=0; fine<64; fine++)); do
  printf -v byte '%02X' "$(( (fine << 2) | 2 ))"
  powers+=("0x${byte}${byte}${byte}${byte}")
done

python3 tools/collect_uwb_trends.py --test power --positions 1 --angles 0 \
  --tx "$TX_PROBE" --rx1 "$RX1_PROBE" --powers "${powers[@]}" \
  --rates 850 6810 --repeats 3 --out build/gain64_run

python3 tools/analyze_uwb_trends.py build/gain64_run \
  --axes power --out build/gain64_analysis
```

This gives 384 bursts and 38,400 UWB packets per direction. The
[published role-reversal captures](../../experiments/uwb_gain64_measurements_20261216.md)
were collected with USB host logging and an unavailable range after DS-TWR
failed at the fixed placement. The saved captures can be analyzed directly
by passing either dataset directory to `analyze_uwb_trends.py`.

## Two independent links over BLE

Use the same BLE-enabled TX image on both transmitters and the same RX1
image on both receivers. The laptop loads each transmitter's gain and arms
all boards over BLE. TX A sends a UWB timing marker, then both transmitters
schedule 100 numbered frames on their DW3000 clocks. TX A sends another
marker at the end so the collector can account for relative clock drift.
The timing markers use the sample's fixed ranging gain. The data frames
use the individually requested gains.

```sh
source tools/ncs_env.sh
west build -b decawave_dwm3001cdk -d build/reuse_role0_ble1 samples/corridor_boards -- -DCORRIDOR_ROLE=0 -DCORRIDOR_RECEIVERS=1 -DCORRIDOR_TREND_BLE=1
west build -b decawave_dwm3001cdk -d build/reuse_role1_ble1 samples/corridor_boards -- -DCORRIDOR_ROLE=1 -DCORRIDOR_RECEIVERS=1 -DCORRIDOR_TREND_BLE=1
```

For the existing four-board setup, flash `build/reuse_role0_ble1` to
TX A `760201932` and TX B `760204734`. Flash `build/reuse_role1_ble1`
to RX A `760204645` and RX B `760204750`. Use the `west flash`
commands above with the matching build directory and J-Link serial.
Once flashed, external power and BLE are sufficient for the collector.
Identify each board's BLE address before starting. The two TXs advertise
the same name, as do the two RXs.

Run with system Python and Bleak. Replace the four address placeholders
with the addresses for the assigned boards.

```sh
python3 tools/collect_spatial_reuse_ble.py \
  --tx-a TX_A_MAC --rx-a RX_A_MAC --tx-b TX_B_MAC --rx-b RX_B_MAC \
  --gain 0xFEFEFEFE:0xFEFEFEFE --offset-us 0 --offset-us 2000 \
  --out experiments/data/reuse_ble_pilot
```

The collector first ranges all four TX-to-RX paths one at a time. It
then tests each transmitter alone while both receivers listen and runs
the dual-link trials for each requested offset. Add `--gain A_GAIN:B_GAIN`
for more gain combinations, `--rates 850 6810` to test both rates, and
`--repeats 3` for repeated bursts. The signed offset is TX B relative to
TX A, so a positive value starts B later. The example pairs a nominal
0 µs overlap case with a 2 ms separated case. The default RF channel is 9.
For channel 5, build both images with `-DCORRIDOR_CHANNEL=5` and pass
`--channel 5` to the collector.

Outputs include the four ranges, per-burst delivery and gain readback,
per-packet RSSI, raw BLE transcripts, and `timing.csv`. The timing CSV
contains both local TX hardware timestamps, a drift-corrected estimate
of the relative TX offset, and estimated airtime overlap. The offset
includes marker propagation and timestamp error. It describes when the
transmitters sent, while the precise overlap at a receiver also depends
on its path lengths. The collector rejects a scheduled trial with
missing markers, missing TX timestamps, or a missed TX slot. A window
with zero decoded packets retains the existing unverified-zero status.
