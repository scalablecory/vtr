# clocksim

Status: experimental (0.1.0). Decision 0032.

Names: target `vtr::clocksim`, include `<vtr/clocksim/...>`, namespace `vtr::clocksim`.

The simulated twin of the GPSDO's physics (`design/hardware/gpsdo.md`): every
disciplining, holdover and integrity algorithm is tested against it with fixed seeds
before any hardware exists.

- `quartz`: kinds of oscillator by name (`watch_crystal`, `plain_crystal`, `tcxo`, `ocxo`)
  in the words of a data sheet, each number with its source.
- `bench`: a board for a program that keeps a clock: a quartz, a timer, a receiver that
  sends sentences and pulses and can fail, and a DAC; and the truth.
- `normal_source`: seeded normal deviates (splitmix64, Marsaglia polar).
- `flicker<K>`: approximately 1/f noise from K first-order relaxation processes, two per
  decade from a lower corner.
- `oscillator`: phase and frequency of a crystal oscillator with white, random-walk and
  random-run FM discretized exactly (the Zucca-Tavella covariance), flicker FM, drift,
  exponential warm-up, quadratic temperature coefficient and a quadratic EFC curve
  driven by a DAC code.
- `gnss_receiver`: PPS edges with receiver noise, cable/receiver delay, diurnal
  ionospheric wander, quantization to the receiver's own clock (the sawtooth, including
  the hanging bridge when its clock advances by a whole number of periods per second),
  the qErr it reports (or none), an error that lasts, time jumps, and outages, which can
  come again and again.
- `capture_count`: a counter clocked by a simulated oscillator.

The GPSDO HAT's twin, `hat.hpp` (`design/hardware/gpsdo-hat.md`):
- `as6500_channel`: one AS6500 stop channel (delay, timing noise, gain error, a one-cycle
  and a 64-cycle INL; REFID and TSTOP as CHANNELn's six SPI bytes). The capture tests in
  `gpsdo` use it too.
- `efc_chain`: two DAC8830 codes on one REF7040 (initial error, tempco, aging, noise),
  summed through 1 k / 100 k with the resistors' tempcos, the 47 k / 440 nF low-pass
  (exact first-order average and end value), the output buffer's offset and noise, the
  OCXO's 4 V input limit.
- `board_thermal` and `tmp117_read`: an ambient (level, sinusoidal swing, steps) and three
  board nodes (OCXO flank, TCXO, reference and DACs), each a first-order lag toward the
  ambient plus its self-heating; TMP117 registers (offset, noise, 7.8125 m°C LSB).
- `gpsdo_hat`: the OCXO (EFC from the chain, tempco at its node), the 12 MHz TCXO, the
  receiver (sawtooth on the 65.472 MHz grid, qErr, outages, time jumps), its CLK_OUT,
  the Pi's clock if it has a frequency (`pi_clock_hz`),
  the converters with the PIO's coarse windows, and faults (stuck or empty converter, an
  OCXO frequency step). `write_dacs()` then `step()`: one second, whose record carries the
  converter bytes of each input, the PPS's qErr, the three sensor registers and the
  truth. The twin of `platforms/rp2350-gpsdo-hat` drives it the same way.

All parameters are illustrative; the target parts' datasheet values go into the
parameter structs when known. `hat_defaults()` holds the HAT's, with their sources:

| Part | Values | Source |
|---|---|---|
| OCXO (OSC5A2B02) | ADEV(1 s) 3e-11, flicker 5e-12, aging 5e-10/day, warm-up 2e-7 over 300 s, 2e-11/K, EFC 1 ppm/V | profile's spec (<= 5e-11 at 1 s), r5 (1 ppm/V); the rest illustrative (bench) |
| TCXO (SiT5356) | 120 ppb off, ADEV 3e-11 at 1 s and 1.5e-11 at 10 s, 0.9 ppb/K | r3 (SiTime datasheet) |
| Receiver (LC99T) | 65.472 MHz PPS grid advancing 0.16 tick/s, 13.6 ns rms after qErr, qErr to 0.5 ns, 50 ns delay | r1 (PPS_ClockFreq example), the profile's budget; qErr accuracy bench |
| AS6500 | 20 ps rms, INL 15 + 5 ps, gain -5e-4, delays 2 to 4 ns | DS000640 (noise, INL); gain and delays illustrative |
| EFC chain | REF7040 4.096 V, 2 ppm/K, 37 ppm/1000 h, 0.23 ppm p-p; 1 k / 100 k (0.1 %, 25 ppm/K); 47 k / 440 nF; 7 uV offset; 0.57 uV p-p | notes_ocxo.md, r5 |
| Board | OCXO flank +12 K (900 s), TCXO +6 K (300 s), reference +4 K (300 s); TMP117 offsets within 0.1 K, 4 mK noise | illustrative; TMP117 datasheet accuracy |

[USAGE.md](USAGE.md) shows it in use. Examples: `examples/clocksim_first.cpp` (three
oscillators free-running for a week), `clocksim_board.cpp` (a program on a bench whose
receiver fails), `clocksim_outage.cpp` (a loop through three hours without GNSS, drawn)
and `clocksim_hundred.cpp` (the same loop over a hundred seeds).

Untrusted input: none (a simulator; its inputs are the test's parameters).
Footprint gate: `clocksim_footprint`.

## Files
- `include/vtr/clocksim/quartz.hpp`: `quartz` and its kinds, `oscillator_params`.
- `include/vtr/clocksim/clocksim.hpp`: the oscillator, the receiver's pulses, the noise
  sources and `capture_count`.
- `include/vtr/clocksim/bench.hpp`: `bench` and its receiver.
- `include/vtr/clocksim/hat.hpp`: the GPSDO HAT's twin.

## Ownership, cancellation, allocation
Values only; no allocation. Header-only; nothing is linked unless a test uses it.

## Limits and frames
- Flicker covers about K/2 decades from its lower corner (default K = 16 poles, two per
  decade, from 1 s; one per decade rippled enough to read as random walk).
- The receiver keeps at most 8 outage intervals and 8 time jumps, and refuses the ninth of
  each (`add_outage` and `add_jump` return false).
- Capture counts use double time: exact to well under one count for runs up to about
  10^7 s at 240 MHz.

## Known hazards
- **The flicker generator is an approximation** (within roughly a factor 1.5 of flat
  between its corners, tested); use it for qualitative effects, not for verifying an
  estimator's flicker response to better than that.
- **Two models with one seed have the same noise**, so a comparison between them looks far
  too good. Give each its own seed.

## Not supported
Flicker PM, phase noise above the 1 Hz sample rate, multipath models, PHY and network timestamp paths (NTP and PTP are out of scope).

In the HAT's twin: the ensemble outputs (Si5340, their read-backs) and the Pi's inputs;
the XIN mux (the PIO counts in the OCXO's domain from power-on, where the board runs on
the TCXO until the OCXO is warm); the OCXO's supply sensitivity (8e-12/mV); CLK_OUT's
behaviour in an outage (it keeps its model); which pulse the qErr belongs to and its sign
(the model takes the edge's own, the bench settles it); the converter's FIFO depth and SPI
timing.

## Verification
- `clocksim_test`: the oscillator's Allan variance against the model's formula, flicker
  FM, the deterministic terms, the kinds against their numbers, the receiver's sawtooth,
  qErr, lasting error, jumps and outages, the capture counters.
- `clocksim_bench_test`: the bench's sentences read by `nmea`, its faults, timer and DAC.
- `clocksim_hat_test`: the HAT twin's converter channels, EFC chain, temperatures and
  TMP117, the GNSS PPS and TCXO events through gpsdo's capture path, determinism, and
  each fault reaching the firmware's view.
- `clocksim_hat_loop_test`: gpsdo's capture path, `discipline` and servo's two-DAC
  actuator closed on the twin from power-on: lock time, phase, ADEV, a GNSS outage, a
  receiver jump, a temperature step, a stuck converter, an OCXO step and the ensemble,
  each against a threshold from the model or the budget.
- The results table, the findings the twin made, and per-test evidence:
  `tests/README.md`; mutation specs: `tests/mutations.json`.

## Benchmarks
`benchmarks/clocksim_bench.cpp` (`clocksim_bench`). 2026-12-16, Intel Core i7-4810MQ
(Haswell, 2.8 GHz, 8 hardware threads), Clang 20 optimized (linux-clang), not pinned,
under the measurement lock on a quiet machine (1-minute load 0.99 to 1.14, no other
work), `tools/bench/collect.py --runs 5 clocksim_bench`, fastest median of five:

| Step | ns |
|---|---|
| oscillator step (WFM, RWFM, RRFM and flicker noise) | 13,084 |
| receiver PPS | 560.0 |
| the HAT's second (`gpsdo_hat::step`, 100 TCXO and 10 CLK_OUT picks, both converters) | 78,580 |

About 76,000 simulated seconds per wall second for one oscillator with every noise
process: a simulated day takes about 1.1 s, so the twins' week-long runs stay in ctest.
The HAT's second runs about 12,700 times faster than real time.
