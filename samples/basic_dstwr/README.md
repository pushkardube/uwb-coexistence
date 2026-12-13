# Basic DS-TWR on DWM3001CDKs

For two receivers, build the initiator with `-DDSTWR_RESPONDERS=2`. Build the
two responder images with `-DDSTWR_INITIATOR=0` and `-DDSTWR_RESPONDER_ID=1` or
`-DDSTWR_RESPONDER_ID=2`. The initiator addresses them in turn. Each responder
prints its own ranges on its serial console. Flash all roles from the same
source version so their packet headers match.

Flash one initiator and one responder. The initiator sends a Poll every 400 ms
after the previous exchange. The responder sends a delayed Response, and the
initiator sends a delayed Final with its Poll TX, Response RX and Final TX
timestamps. The responder uses those timestamps and its own three radio
timestamps to compute the distance.

The packet sequence follows the Decawave DW3000 examples
`ex_05a_ds_twr_init` and `ex_05b_ds_twr_resp`, consulted in the COSIC
interoperability tree. The channel 9, 6.81 Mbps, 128-symbol preamble and
five-byte timestamp handling follow the Krishna Defence Zephyr DWM3001CDK
DS-TWR example.
The delay is expressed in DW3000 ticks. The default `16385` antenna delay is
the Qorvo example's starting value and can be overridden per board.

## Build and flash

```sh
source tools/ncs_env.sh
export NRFUTIL_HOME="$PWD/build/.nrfutil"
west build -b decawave_dwm3001cdk -d build/basic_dstwr_init samples/basic_dstwr -- -DDSTWR_INITIATOR=1
west build -b decawave_dwm3001cdk -d build/basic_dstwr_resp samples/basic_dstwr -- -DDSTWR_INITIATOR=0
west flash -d build/basic_dstwr_resp --skip-rebuild -r nrfutil --dev-id RESPONDER_PROBE
west flash -d build/basic_dstwr_init --skip-rebuild -r nrfutil --dev-id INITIATOR_PROBE
```

Open the responder's J-Link serial console at 115200 baud. A completed exchange
emits `DSTWR_RANGE,sequence,distance_mm,ra_dtu,rb_dtu,da_dtu,db_dtu`. `Ra` and
`Rb` are round trip intervals and `Da` and `Db` are reply intervals, each
computed within its own radio clock. The measured time of flight in radio
ticks is `(Ra × Rb − Da × Db) / (Ra + Rb + Da + Db)`. Signed estimates remain
visible for diagnosis. Compare them with a measured antenna separation to
check antenna delay calibration. The initiator reports sent Final packets and
prints a stage and status on errors.

The [bench captures](../../experiments/data/2026-12-13/basic_dstwr_validation/README.md)
recorded 35 consecutive ranges with one responder and 15 ranges per responder
in a separate two-responder run.
