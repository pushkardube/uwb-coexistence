# One-board data rate test code walkthrough

[src/main.c](src/main.c) repeats two groups of eight equal-length UWB frames.
The first group uses 850 kbps and the second uses 6.81 Mbps. A 700 ms pause
separates the groups. You can use the USB console to identify which group a
scope capture belongs to. [Build and wiring](README.md)

## What each function does

- `main()` configures the timing pin as a low output, initializes the DW3000
  and fills a fixed pattern into the 100-byte data buffer. It reports a setup
  failure and exits if the board cannot start the test.
- `run_rate()` selects the rate, applies the same PHY and TX power settings
  for both groups, and calls `time_frame()` for each frame. It reports the
  number of successful TX completions and the mean, minimum and maximum
  timings in microseconds. The 40 ms pause between frames is outside the
  measured interval.
- `time_frame()` clears the previous `TXFRS` flag, writes the payload and frame
  control, raises the timing GPIO, then starts TX. It watches for the radio's
  new `TXFRS` flag and lowers the GPIO. A TX start error or a 20 ms timeout
  causes the timing pin to return low and the group to fail.

## What a timing pulse means

The GPIO pulse brackets command submission, the frame on air, and polling
for completion. USB reports the same interval measured on the host MCU's
clock, with its clock resolution and scheduling jitter. RF burst timing
requires an RF instrument. With the selected payload the calculated RF
times are about 1.275 ms and 0.413 ms, so the slow group should produce
pulses roughly 0.86 ms longer.
