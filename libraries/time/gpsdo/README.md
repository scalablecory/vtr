# gpsdo

Status: experimental (0.1.0). Decision 0032; hardware profile
`design/hardware/gpsdo.md`.

The algorithms of a GPS-disciplined oscillator, independent of its hardware: what turns
PPS captures into a disciplined oscillator, an honest holdover and a judged GNSS source.
NTP and PTP are not here; they consume the disciplined clock.

- `pps.hpp`: `pps_phase<Bits>` turns raw capture-counter values of the GNSS PPS into
  exact phase samples (local minus GNSS, s), with the receiver's qErr and the calibrated
  cable/receiver delay applied; counts are extended from the elapsed GNSS seconds, so
  gaps of any length are resolved; a misnumbered edge is refused (its residual jumps by
  a second against the last accepted edge, which the oscillator can move by at most
  `max_offset` per second: so not after a gap longer than 1 / `max_offset`, 1e4 s).
  A streak of misnumbered edges stays refused however long it lasts: while each edge
  keeps to the track of the last refused one it continues the relabel, and the first
  edge back on the accepted track ends it (review M3T-4); `refused()` counts them.
  Two paths feed it: a free-running counter's raw value (`add(raw, ...)`), or a
  time-to-digital converter's extended time (`add(ref_time, ...)`, with `capture_hz` the
  converter's reference frequency), whose fraction of a period is kept exactly.
- `capture.hpp` (the GPSDO HAT's capture path, decision 0064): from a ScioSense AS6500
  result to exact time against the OCXO, and from there to phase.
  - `ref_time`: whole reference periods plus a Q0.32 fraction (23 fs at 10 MHz); exact
    `+` and `-`.
  - `decode_result`: a channel's six result bytes to (REFID, TSTOP), refusing the
    empty-FIFO marker, a stop at or above `REFCLK_DIVISIONS` and an index too wide.
  - `tdc_converter`: (REFID, TSTOP) and the PIO's coarse window to the edge's time since
    index 0. REFID is extended across its wraps (24 bits: 1.68 s at 10 MHz) to the period
    nearest the window's centre and the time is refused (`coarse_mismatch`) unless it
    lies in the window. The period comes from REFID's own low bits, never from the coarse
    count, so an edge next to a reference edge that the coarse clock places in the
    neighbouring period resolves on either side.
  - `code_density<Bins>`: the converter's residual calibration by the code-density test.
    The codes of edges uncorrelated with the reference (the TCXO's picked edges) are
    histogrammed, and the cumulative histogram maps a code to its true fraction of the
    reference period: gain error and nonlinearity together, with the reference period as
    full scale. It forgets by halving, `gain()` reports the gain error, and
    `statistical_bound()` the error left (1.63 / sqrt(n) of a period at 99%).
  - `frequency_phase`: the phase of a clock-rate input (10 MHz, 12 MHz, the Pi's GPCLK)
    sampled one edge per arm by an edge picker. It starts as the edge's position in the
    input period and is unwrapped across samples from the nominal period (num / den
    reference periods) and a rate hint. A sample that fits no whole number of input
    periods within `max_offset` and `noise` is refused; when two fit (a gap too long for
    the bound) a new segment starts.
  - `skew_calibration` and `interval`: the fixed skew between two channels, on one
    converter or across the two (which share the reference and RSTIDX, so their indexes
    align), from captures of a common edge; `interval` subtracts it exactly.
- `monitor.hpp`: `source_monitor` judges a source by the Kalman innovations: outliers
  (NIS gate), steps (a run of same-sign outliers, or a CUSUM alarm on innovations shrunk
  by a known bias allowance), excess noise (NIS window mean); a quarantined source is
  watched and offered back once its residuals follow a line again, with the offset and
  rate to re-align.
- `discipline.hpp`: `discipline`, the loop: a 3-state UD Kalman filter (phase, frequency,
  drift), the modes warm-up, acquire, lock, holdover and recovery, state-feedback
  steering with a time constant per mode, slew and range limits, one phase step in
  acquire, slewing (never stepping) in recovery, and a holdover bound
  (`holdover_sigma`). `crossover_time` picks the loop time constant from the GNSS and
  oscillator noise models. `steering_ledger` recovers the free-running phase from the
  steering applied, for holdover backtesting (`stability::holdover`).
- `compensation.hpp`: `temperature_feedforward`, the free-running frequency against
  temperature (a quadratic, learned by RLS in lock from `discipline::free_frequency()`),
  whose predicted change since the mean temperature it learned at is steered out in
  every mode and reported with `discipline::compensated()`, so a temperature swing in
  holdover is cancelled without GNSS. It learns only while the temperature moves (a
  standard deviation over its memory of `min_spread`, 0.5 K). The regression is on
  differences (decision 0055): minute means of the frequency, dT and dT^2, each minus the
  mean 30 minutes earlier, with a constant, so the oscillator's level drops out and its
  aging is a parameter of its own (`coefficients()[0]`, per second) instead of leaking
  onto the temperature terms during a swing (review M3T-1). The temperature
  coefficients' covariance is capped (1e-9/K, 1e-10/K^2), which bounds each step; it is
  not a zero-mean prior. `efc_calibration`, the EFC gain from two code holds (mid-scale
  -+ a span, the frequency at each the slope fitted to the phase samples) learned into
  `servo::efc_model`, with the loop paused; `efc_dither`, the same gain measured in lock
  (decision 0055): a square wave of +- A codes (1e-10 by default, 60 s each sign, so
  +-3 ns of triangle on the output) added to the loop's code and reported with
  `discipline::perturbed()` (the filter predicts it, the steering leaves it alone), the
  phase regressed on the whole code's integral with an offset and a frequency per
  period, a period with a missing or refused sample discarded, and every 32 periods
  the model's gain moved toward the estimate by at most 5% (`servo::efc_model::set_gain`;
  `discipline::relabel_perturbation()` keeps the held dither's value in step with it).
  The feed-forward's reference temperature is the one at which it became active, held
  (its running mean used to swing with a six-hour room by +-0.65 K and put a quarter of
  the swing back into the frequency).
- Temperature in the loop (review NM-17, decision 0055): `discipline::update(sample,
  celsius)` with `discipline_config::tempco_bound` adds the frequency wander a
  temperature change can cause to the filter's process noise, random-walk FM of
  (bound dT/dt)^2, the rate smoothed over 60 s and clamped (0.01 K/s), so a swinging
  room is not read as GNSS steps. The bound needs a margin over the true tempco (about
  twice: the smoothed rate lags and is zero where the temperature turns, and the loop's
  own steering errs by the EFC model's gain error).
- `ensemble.hpp`: `ensemble`, a 6-state filter of the OCXO and TCXO against GNSS with a
  monitor per measurement; the pattern of disturbed measurements names the faulty
  member (GNSS, OCXO or TCXO).

The caller owns the actuator: it turns `discipline_output::request` into an EFC code or
NCO addend (`servo`) and reports what was realized with `applied()`.

Example: `examples/disciplined_ocxo.cpp` (a cold start against the simulated hardware:
warm-up, acquire and lock, with the output's true error).

Untrusted input: the converter's result registers (`decode_result` and the conversion
after it, fuzzed by `gpsdo_capture_fuzz` with a seed corpus); otherwise capture counts and
measurement values, not bytes (a faulty or spoofed source is the source monitor's job,
tested with glitches, steps and outages)
Footprint gate: `gpsdo_footprint`

## Not supported
Feed-forward from features other than the
oscillator's temperature (supply voltage), receiver time-jump detection from
receiver messages (only the phase evidence is used), UTC/leap-second handling (in
`timebase`), the multi-oscillator output selection. In the capture path: the AS6500's
LVDS output, channel combination and high-resolution modes (only the SPI register
format), and learning a channel's constant offset from uncorrelated edges (the
code-density test cannot see one; it is the channel's skew).

## Ownership, cancellation, allocation
Values only; no allocation. A `discipline` is about 3 KiB (the monitor's windows). A
`code_density<1024>` is 8 KiB (a histogram and a table of 4-byte entries per bin).

## Limits and frames
- `pps_phase`: the oscillator's phase must move less than half a counter wrap between
  accepted edges (8.9 s for 32 bits at 240 MHz); `max_offset` bounds the believable
  frequency offset (default 1e-4).
- `tdc_converter`: REFCLK_DIVISIONS at most 2^20, REFID 2 to 24 bits, at most 1024 coarse
  ticks per reference period. A coarse window spans less than 2^29 ticks, starts within
  2^60 ticks of zero (so does `coarse_at_zero`), and must be within 2^(bits-1) periods of the truth (0.84 s at
  10 MHz with 24 bits) for the extension to be right. Outside that the edge is refused
  or, a whole number of wraps off, accepted at the window's wrap.
- `code_density<Bins>`: 2 to 65536 bins, at least one code per bin; at most 2^31 edges
  (`memory`), halved when reached. The table replaces the identity once `min_count`
  edges are in (2^24 by default) and `update()` is called; `update()` is O(Bins),
  `add()` and `fraction()` O(1).
- `frequency_phase`: the input period as num / den reference periods, num at most 2^20
  and den at most 2^16; samples at most 2^31 periods (214 s at 10 MHz) apart. An
  unwrap continues only while `max_offset` times the gap plus `noise` stays under half
  an input period (41 ms for a 12 MHz input at 1e-6 and 1 ns): arm the picker more
  often than that.
- `skew_calibration`: up to 2^20 pairs, each within 256 periods of the first.
- `source_monitor`: a 128-sample recovery window; a 300-sample NIS window.
- The loop runs once per PPS (`tau` = 1 s by default); every update is O(1).
- `temperature_feedforward`: a ring of up to 64 block means (`lag_blocks`, 30 by
  default; 1.5 KiB fixed); it learns once per block (60 s), after `learn_after` (600 s)
  plus `lag_blocks` blocks of unbroken lock.
- `efc_dither`: 8 sums per period, O(1) per second; the amplitude is a whole number of
  codes (at least one, at most 1e9).

## Known hazards
- **Capture quantization does not average when locked.** A locked oscillator barely moves
  against its own capture clock, so the ±half-count error becomes a slowly varying bias
  (a hanging bridge on the capture side): up to 2.1 ns at 240 MHz. Set
  `monitor_config::bias_allowance` to it (and to half the receiver clock period without
  qErr) or the step detector will call it a fault; a TDC or a dithered capture removes
  it in hardware.
- **The noise model must cover what the oscillator does.** Flicker FM and the tail of
  warm-up are not finite-state; the filter's q2 and q3 must be large enough to cover
  them, or the CUSUM sees model error as a step (found in the twin and fixed by the
  configuration; `fit_noise` on measured stabilities supplies the values). Temperature
  is covered only with the temperature given and `tempco_bound` set: without them a
  +-2 K, six-hour room throws a 5e-10/K OCXO's loop out of lock about every half hour
  (review NM-17, kept as a test), and the feed-forward, which needs 40 minutes of lock
  before its first difference, then never becomes active.
- **The holdover backtest is only as good as the actuator model.** The free-running phase
  subtracts the steering as the EFC model believes it was; a gain error of 20% leaves
  20% of the integrated steering in it.
- **A code-density table needs many edges.** Its error is the empirical distribution's:
  0.41 / sqrt(n) of a period rms and under 1.63 / sqrt(n) (99%). That is 10 ps rms after
  2^24 edges at 10 MHz, and a table from fewer edges than (period / INL)^2 is worse than
  the converter's own 20 ps INL. At a few hundred arms a second that is a day of edges.
  Arm the TCXO's picker faster while calibrating (the SPI reads 1.5 MSPS). The table
  takes over in one step when it is first built, which moves the phase of every channel
  using it by the correction (up to the uncalibrated error).
- **One table per converter core is an assumption.** Whether the AS6500's four channels
  share a nonlinearity is not in the datasheet. A PPS channel cannot calibrate itself:
  locked, its edges sit at one fraction. So its table must come from a channel that sees
  uncorrelated edges (bench, phase 15).
- **REFID's width.** The datasheet gives three bytes over SPI and, in section 8.1.2,
  "the maximum length of the reference index is 20 bits". `refid_bits` takes either; a
  wrong width shows as refusals (`coarse_mismatch`), not as a wrong period.

## Verification
`tests/gpsdo_test.cpp` (`gpsdo_test`), against the simulated twin (`clocksim`, fixed
seeds): PPS captures across a counter wrap, a misnumbered edge refused (also after 1e5 s of
edges, review NM-3), a relabel streak of 12000 edges refused to its end (M3T-4), a
clock 1e-5 off accepted for 1e5 edges (M3T-7), an ensemble reacquire carrying a 2e-10
rate change and re-opening the covariance for a second step 400 s later (M3T-6), a
two-hour gap
resolved; the crossover time; from a cold start (2e-7 warm-up transient, 3e-8 offset,
EFC gain 20% wrong) warm-up, acquisition and lock within an hour and under 5 ns rms
afterwards with a navigation-grade receiver and qErr; under 10 ns rms without qErr;
two hours of holdover within its predicted 3-sigma bound and under 1 us, then recovery
without a phase step and at a bounded frequency back to lock; 1 us outliers every 500 s
rejected without degrading the output; a 300 ns GNSS step quarantined and then accepted
deliberately without a frequency jump; the ensemble naming GNSS, the OCXO or the TCXO as
the faulty member; the steering ledger within the actuator model's error; in a room
swinging +-2 K over six hours (5e-10/K) with a tempco bound of 1.2e-9/K, no lock exit
and no step fault in 12 hours (and none in a day, 10.4 ns rms), a 300 ns GNSS step
still quarantined; without
the bound, 10 exits in 7 hours (NM-17; over a day, 6e-10/K left 7 exits, 2.4e-9/K gave
7.3 ns rms and 5e-9/K 5.1 ns); a NaN temperature adding nothing and 100 K and 1000 K
glitches clamped alike; in that room the temperature feed-forward learned in 14 hours of
lock cutting the two-hour holdover error from 2.41 us to 4.6 ns (the check: under a
twentieth), and with aging of 3e-15/s as well learning 2.47e-15/s of aging, 4.13e-10/K
(0.8 of the truth, the EFC model's units) and cutting it to 42 ns (M3T-1's remainder);
with an oscillator that has no tempco but ages 3e-15/s, a 12-hour swing then a day at a
constant 30 C learning -9.5e-15/K and missing a 2-hour, 5 K holdover ramp by 1.95 ns
against 1.12 ns plain (before the differenced regression 1.85e-10/K and 1.28 us), a
constant room leaving the feed-forward inactive and the holdover unchanged (1.43 ns),
and a +-1 K room learning 2e-13/K and keeping lock (review NM-1: the feed-forward used
to learn 1.8e-5/K from a constant room and miss by hundreds of microseconds); EFC
calibration recovering the true gain within 1% from a prior 20% low, and learning
nothing when no sample comes; the EFC dither, in lock, moving a gain 17.5% low to 0.9%
of the truth in five estimates of 32 periods without leaving lock (2.56 ns rms against
2.13 ns quiet; its first estimate, with the model still 17.5% low, 1.9% high), discarding
periods with a missing sample (exact on a synthetic phase with an offset and a
frequency), exact against a synthetic loop that fights 30% of the dither (regressed on
the whole code), and not starting without a model gain.

Mutations of the phase-13 work (`tools/mutate.py`, each killed by the named test):
the tempco bound's rate term dropped, the rate clamp dropped and a NaN temperature fed
in ("keeps lock and still catches a step", "clamps a glitch"); the feed-forward's aging
term dropped ("separates aging", and the M3T-1 scenario "constant temperature after a
swing"), its reference back to the running mean ("cuts the holdover error"), its
per-block excitation gate dropped; the dither's discard of incomplete periods, its
projection of the line, its regression on the whole code (to the square wave alone),
its 5% step limit, the steering's exclusion of the perturbation and its relabel ("learns
the gain while the loop stays locked", "discards periods"); `efc_model::set_gain`'s
curvature term and NaN guard (`servo_test`).

`tests/capture_test.cpp` (`gpsdo_capture_test`), against a simulated AS6500 channel
(REFID, a floored and clamped code of (1 + gain) f + INL(f), Gaussian timing noise;
fixed seeds):
- exact cases: a quarter period to 2^30 exactly, one LSB rounded to the nearest 2^-32,
  `ref_time` borrow and carry;
- REFID extended 1e13 periods (596046 wraps) from the coarse count, edges one wrap apart
  told apart, a sequence across the 24-bit wrap;
- an edge 1 ps before and 1 ps after a reference edge, the window centred in the wrong
  period, resolved on both sides, at period 1000 and at the wrap itself; the same
  edges with the window wholly on the wrong side refused;
- the window's inclusive ends exact to the tick, bad windows, a wrong period, the
  empty marker, a stop at `REFCLK_DIVISIONS`, a REFID too wide;
- the code-density table on 2^24 uncorrelated edges of a converter with a gain error of
  -2e-3, a 40 ps one-cycle INL, a 10 ps 64-cycle INL and 20 ps rms noise: worst error
  214.5 ps raw, 17.9 ps calibrated (6.5 ps rms; bound 39.8 ps); gain -1.915e-3;
- halving and its carry, codes out of range skipped, the identity before `min_count`;
- `pps_phase`'s TDC path equal to the counter path on whole counts (a two-hour gap, a
  misnumbered edge), a fraction reaching the phase exactly, a misnumbered edge refused;
- end to end, GNSS PPS edges swept through 20 periods by a 1e-9 offset, through that
  converter, its coarse windows and `pps_phase`: 20.4 ps rms about a line with the
  table, 84.1 ps without;
- the frequency unwrap exact on a 5/6 period (12 MHz on 10 MHz), an out-of-bound
  sample refused with the state kept, an ambiguous one and a run of misses starting
  new segments, an older capture refused;
- a 12 MHz input 2e-7 off, picked 300 times a second for 10 s with a 1 s outage: every
  edge count right, one new segment at the outage, 19.65 ps rms against the truth with
  20 ps in;
- a common edge on two converters with 20 ps each: skew 1229.88 ps against 1230, spread
  28.63 ps against sqrt(2) x 20 = 28.28.

`fuzz/capture_fuzz.cpp` (`gpsdo_capture_fuzz`, seed corpus in `fuzz/corpus/`): a result
register and a configuration and window from the input; an accepted time must carry
REFID's low bits and lie in its window, and a table's fractions must be monotonic.

Mutations of the capture path (`tools/mutate.py`, each killed by the `gpsdo_capture_test`
case named): the empty marker accepted ("result bytes"); REFID's difference taken
unsigned, and the period taken from the coarse count ("both sides of the boundary");
REFID left unextended ("extended across its wraps"); the window check dropped, and its
end widened by a tick ("outside the coarse window"); the table never applied, and its
interpolation within a bin dropped ("gain error and INL"); the uncalibrated fraction
used in the calibrated conversion ("PPS channel through a calibrated converter"); the
halving's carry dropped ("forgets by halving"); the out-of-bound refusal dropped ("exact
and unwrapped"); the ambiguity check dropped ("re-anchors when ambiguous", "picked
clock-rate input"); the run-of-misses restart dropped ("re-anchors"); the skew's mean
replaced by its first sample ("skew between two converters"); `pps_phase`'s fraction
dropped from the phase ("TDC path matches").

## Performance
`benchmarks/gpsdo_bench.cpp` (`gpsdo_bench`). 2026-12-09, Intel Core i7-4810MQ (Haswell,
2.8 GHz), Clang 20 -O2 (linux-clang), median of 5 per run, fastest of 3 runs, not
pinned, under the machine lock at a load average of 1.0 to 1.2:

| Operation | ns/op |
|---|---|
| discipline update (one PPS second) | 1361.4 |
| ensemble update (two measurements) | 2516.2 |

At one update per second, a few microseconds a second: negligible on any core vtr
targets, including a Cortex-M at a few hundred MHz.

The capture path, first numbers: 2026-12-12, the same machine and build, median of 5 per
run, fastest of 3 runs, not pinned. The machine was heavily loaded by other sessions:
the load average was 60 on 8 threads (`uptime`), and the runs spread by up to 3x. Treat
these as upper bounds.

| Operation | ns/op |
|---|---|
| capture one edge (decode, calibrate, extend, window check) | 316.3 |
| clock-rate input sample (frequency unwrap) | 357.1 |
| code-density add (one uncorrelated edge) | 16.0 |

A few hundred edges a second cost well under a millisecond a second. A calibration burst
at the SPI's rate needs only `add` per edge, with `update` once a second.
