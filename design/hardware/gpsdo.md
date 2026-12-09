# Hardware profile: standalone GPSDO with NTP and PTP server

Status: profile for ad-hoc branch `ntp-math` (decision 0032, proposed). No hardware is
built or tested in this project before phase 15; this profile fixes what the algorithms
must model and what the hardware abstraction must offer, so they can be written and
tested against simulation now.

## Purpose

One box that is:
- a **GPS-disciplined oscillator**: a 10 MHz sine output and a 1 PPS output whose phase
  and frequency follow GNSS time, with a quantified holdover when GNSS is lost;
- a **stratum 1 NTP server** with hardware receive and transmit timestamps;
- a **PTP grandmaster** (IEEE 1588-2019) with hardware timestamping.

Quality targets (what the algorithms are judged against in simulation, and what phase
15 would verify):

| Quantity | Target |
|---|---|
| 1 PPS output vs UTC(GNSS), locked, 1 s to 1 day | < 10 ns rms with a timing receiver; with the first-target navigation receivers, limited by their PPS noise and single-band ionosphere, averaged by the loop (tens of ns before averaging) |
| 10 MHz ADEV, locked | OCXO-limited below the loop time constant (~1e-12 at 1 s to 100 s for a good OCXO), GNSS-limited above (~1e-13 at 1e4 s) |
| Holdover, 24 h after 2 weeks of lock, OCXO | < 1 us time error (95%) |
| Holdover, TCXO only | < 100 us over 1 h |
| PTP and NTP hardware timestamps vs the PPS | < 20 ns (timestamp-unit and PHY-limited) |
| Time to lock from cold | OCXO warm-up (~5 to 15 min) plus a few loop time constants |

## Block diagram and clock tree

```
             antenna (dual-band, cable delay calibrated)
                 |
            +----------+   UART (UBX: TIM-TP qErr, NAV-TIMEUTC, NAV-PVT, ...)
            |  GNSS    |----------------------------------------+
            |  timing  |   1PPS (receiver's own TCXO, quantized)|
            | receiver |---------------+                        |
            +----------+               |                        |
                                       v                        v
  +------+  EFC   +-----------+  10 MHz  +---------------------------------------+
  | DAC  |------->|   OCXO    |--+------>| MCU (Cortex-M7 class, DP FPU)         |
  | 20 b |        | (steered) |  |       |  - clocked from the OCXO (HSE)        |
  +------+        +-----------+  |       |  - 32-bit timer A (OCXO domain):      |
     ^                           |       |      captures GNSS PPS, TCXO PPS'     |
     | SPI                       |       |  - timer B (TCXO domain, ext. clock): |
     +---------------------------)-------|      captures GNSS PPS                |
                                 |       |  - Ethernet MAC with IEEE 1588 clock  |
  +-----------+  e.g. 26 MHz     |       |    (PHC, addend-trimmed NCO), PPS out |
  |   TCXO    |------------------)------>|  - temperature sensor (I2C)           |
  | (free run)|                  |       +---------------------------------------+
  +-----------+                  |          |  RMII            | PPS out, 10 MHz out
                                 |       +-----+               v
                                 +------>| PHY |--- Ethernet  outputs (buffered)
                                         +-----+
```

- **The OCXO is the system clock.** The MCU core, its timers and the Ethernet PTP
  hardware clock (PHC) all derive from the OCXO, so every timestamp the MCU takes is in
  OCXO time. Steering the OCXO's EFC steers all of them together; the 10 MHz output is
  the OCXO itself (buffered), so its phase noise is the OCXO's.
- **The TCXO free-runs** and clocks its own timer. It is the second oscillator: it gives
  a three-cornered hat (GNSS, OCXO, TCXO) so each one's stability is measured
  individually; a time source while the OCXO warms; and an independent check that
  detects an OCXO fault or a GNSS fault that the OCXO alone would follow.
- **The GNSS receiver's PPS** comes from its own TCXO, quantized to the receiver's clock
  period (8 ns for 125 MHz); the receiver reports the quantization error of the next
  edge (qErr, UBX TIM-TP), which the GPSDO subtracts (sawtooth correction).
- **The PHC** counts OCXO time; it is aligned to TAI by a phase offset and, optionally,
  trimmed through its addend (fine-correction NCO) when the box runs in digital
  disciplining mode (free-running OCXO, see below).

## First target parts (owner, 2026-12-08)

| Function | Part | Notes |
|---|---|---|
| GNSS | u-blox NEO-M9N (M9N) | Multi-constellation L1 navigation receiver, not a timing-series part. To confirm from its interface description: UBX-TIM-TP with qErr per time pulse (u-blox generation 9 protocol), time-pulse accuracy (navigation parts are specified around tens of ns rms), and whether a fixed-position (timing) mode exists. Single band: ionospheric error is not removed by the receiver. |
| GNSS | Quectel LC99T | Datasheet values to collect: PPS accuracy and jitter, whether a per-pulse quantization error is reported (and in which message), fixed-position mode, constellations and bands. |
| OCXO | CTI OSC5A2B02 | 10 MHz OCXO. Datasheet values to collect: supply and warm-up current, warm-up time, EFC voltage range and tuning slope (Hz/V), aging per day and year, frequency-temperature stability, phase noise and short-term stability, output waveform and level. The algorithms estimate the EFC gain, drift and noise online, so none of these needs to be exact. |
| Rest of the BOM | TBD | MCU, TCXO, DAC, temperature sensor, PHY: the reference parts below describe the class needed. |

Consequences for the algorithms:
- **qErr may be missing.** With TIM-TP qErr (u-blox) the sawtooth is removed per edge.
  Without it (or for a receiver that does not report it), the PPS quantization is
  treated as measurement noise (uniform, variance T^2/12 for the receiver's clock period
  T) and the loop time constant is made long enough to average it; the sawtooth's slow
  beat (the "hanging bridge", when the receiver's clock is near a multiple of 1 Hz) is
  detected as a low-frequency error and widens the stated uncertainty instead of
  biasing the phase. Both paths are implemented and tested.
- **Navigation-grade PPS is noisier** than a timing receiver's (tens rather than a few
  ns), which moves the optimal loop time constant longer (the crossover with the OCXO's
  stability); the loop chooses it from measured stabilities, not a constant.
- **Single-band ionospheric error** varies over the day by several ns to tens of ns; it
  shows as a diurnal wander that the long loop time constant passes partly. It is not
  modelled as a separate state; integrity monitoring treats it as part of the GNSS noise.

## Reference parts (illustrative, not a bill of materials)

| Function | Reference | What matters to the algorithms |
|---|---|---|
| GNSS timing receiver (upgrade path) | u-blox ZED-F9T class | PPS ~5 ns rms after qErr; qErr per edge; survey-in / fixed position; UTC parameters and leap-second announcement |
| OCXO | 10 MHz SC-cut, EFC 0 to 4 V, ~1e-7 pull range | ADEV ~1e-12 (1 to 100 s), aging ~1e-10/day, warm-up minutes; EFC gain Hz/V not exactly known and slightly nonlinear |
| TCXO | 0.5 ppm, ADEV ~1e-10 to 1e-9 at 1 s | Free-running; temperature-driven wander |
| DAC | 20-bit precision DAC (AD5791 class) or 16-bit with dither | Step size in fractional frequency: pull range / 2^bits (1e-7 / 2^20 ~ 1e-13); quantization handled by sigma-delta dither |
| MCU | STM32H7 class: Cortex-M7, double-precision FPU, Ethernet MAC with IEEE 1588 PHC (subsecond increment + 32-bit addend), 32-bit timers at up to 240 MHz, PPS output | Capture resolution 4.17 ns at 240 MHz; PHC addend resolution 2^-32 of the PHC rate |
| Time-to-digital converter (optional) | TDC7200 class (~55 ps) | Sub-tick interpolation of the PPS capture |
| Temperature sensor | TMP117 class (0.1 C, 16-bit) at the OCXO and TCXO | Temperature feed-forward and drift models |
| PHY | RMII PHY; optionally one with 1588 timestamping | Fixed ingress and egress latencies to calibrate |

## Measurements the firmware takes (per PPS, 1 Hz)

| Measurement | Domain | Resolution |
|---|---|---|
| GNSS PPS capture on timer A | OCXO counts (32-bit, wraps) | 1 count (4.17 ns), sub-tick with a TDC |
| GNSS PPS capture on timer B | TCXO counts | 1 TCXO-timer count |
| OCXO-derived PPS' capture on timer B | TCXO counts | relates OCXO and TCXO directly |
| qErr for the edge (UBX TIM-TP, arrives before the edge) | ps | 1 ps reported, accuracy a few ns |
| Temperature (OCXO, TCXO) | 0.0078 C | |
| DAC code applied | integer | known exactly |
| Receiver status: fix, satellites, time accuracy estimate, UTC parameters, leap second | | |

Derived per second: three phase-difference series (GNSS - OCXO, GNSS - TCXO,
OCXO - TCXO), each an exact integer in a common unit after counter extension and
scaling, plus the steering applied.

## What the hardware abstraction must offer (for phase 15)

- A free-running capture counter per oscillator domain (width, frequency nominal), with
  capture events delivered with their raw count; overflow-safe extension is the
  algorithms' job.
- The EFC actuator: write a code (bits, range), with the time it took effect.
- PHC: read, step, adjust the addend, and its PPS output edge programming.
- GNSS receiver byte stream (UART) with a receive timestamp in OCXO counts.
- Temperature reads with timestamps.

## Operating modes

| Mode | Entered when | Loop |
|---|---|---|
| Warm-up | Power on; OCXO frequency still moving fast (measured vs GNSS or TCXO) | No steering; frequency trend measured; time served from TCXO-corrected estimate with a large stated error |
| Acquire | Warm-up over, GNSS valid | Wide-bandwidth loop, phase step allowed once to align the PPS |
| Lock | Phase and frequency errors within bounds for a dwell time | Narrow loop (time constant 100 s to 10^4 s chosen from the OCXO and GNSS stability crossover) |
| Holdover | GNSS invalid, or rejected by integrity monitoring | Steering continues from the model (frequency and drift feed-forward, temperature feed-forward); the predicted time error and its bound are published |
| Recovery | GNSS valid again after holdover | Measured phase error is slewed out within a frequency limit, never stepped (unless beyond a step threshold) |

**Disciplining styles** (both supported by the algorithms):
- *Analog*: the OCXO EFC is steered; all derived clocks follow. Best 10 MHz output.
- *Digital*: the OCXO free-runs, the PHC addend and the PPS generator are trimmed by an
  NCO. No DAC noise or EFC nonlinearity; the 10 MHz output is not disciplined.

## Error budget (locked, 1 PPS vs UTC)

| Source | Size | Handled by |
|---|---|---|
| Receiver PPS quantization (sawtooth) | +/- 4 ns uniform | qErr correction |
| Receiver noise after qErr | ~2 to 5 ns rms | loop filtering (Kalman) |
| Capture quantization | +/- 2 ns uniform at 240 MHz | averaging; TDC optional |
| Antenna cable and receiver delay | 10s to 100s of ns, constant | calibration constant |
| Multipath, ionosphere (single band) | ns to tens of ns, slow | dual-band receiver; long loop time constant |
| DAC step | ~1e-13 fractional frequency | dither |
| Temperature (OCXO residual tempco) | 1e-11 to 1e-10 over the range | feed-forward |

## Algorithms, by layer (all in the `time/` area unless noted)

| Layer | Library | Algorithms |
|---|---|---|
| Numbers | `wide` (core) | `Int`, `UInt`, exact rationals |
| Numbers | `linalg` (core) | fixed-size matrices, UD and Cholesky factorizations, triangular solves (double) |
| Time representation | `timebase` | Q64.64 TAI time; the generic pieces of protocol formats (binary fixed point, decimal units with a binary remainder, unwrapping truncated values; the NTP and PTP formats themselves go in the `ntp` and `ptp` libraries); counter extension, exact affine clock maps (inverse, compose, piecewise-continuous), NCO with error-free accumulation, monotonic slewing, TAI/UTC/GPS with leap seconds |
| Robust statistics | `robust` | exact moments and covariance, rolling median, MAD, Hampel filter, P2 quantiles, CUSUM, normalized innovation test |
| Characterization | `stability` | ADEV family, Total, Theo, MTIE, TIE, GCODEV, DAVAR, holdover simulation, confidence intervals (EDF, chi-squared), three-cornered hat, power-law noise fit |
| Estimation | `estimation` | exact regression (regular and irregular, weighted, windowed), RLS, UD Kalman filter, clock models (2- and 3-state, q-parameters), alpha-beta-gamma |
| Control | `servo` | PI with anti-windup, slew limit, bumpless transfer and gain schedule; feed-forward; sigma-delta dither; EFC gain estimation; actuators (EFC DAC, NCO addend) |
| Device | `gpsdo` | qErr sawtooth correction, PPS capture to phase, steering-corrected phase, mode state machine, temperature compensation, calibration, holdover prediction and bounds, ensemble of OCXO and TCXO |
| Test | `clocksim` | power-law noise oscillators (WPM, FPM, WFM, FFM, RWFM, drift, temperature), GNSS PPS with sawtooth and outages, capture quantization, closed-loop twin |
