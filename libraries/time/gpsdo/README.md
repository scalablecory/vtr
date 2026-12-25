# gpsdo

Status: experimental (0.1.0). Decision 0032; hardware profile
`design/hardware/gpsdo.md`.

Names: target `vtr::gpsdo`, include `<vtr/gpsdo/...>`, namespace `vtr::gpsdo`.

The algorithms of a GPS-disciplined oscillator, independent of its hardware: what turns
PPS captures into a disciplined oscillator, an honest holdover and a judged GNSS source.
NTP and PTP are not here; they consume the disciplined clock.

- `clock.hpp`: `clock`, the ordinary case whole (decision 0249): a quartz by the name of
  its kind (`quartz.hpp`), a receiver by its jitter, a timer that catches the pulse and a
  DAC. One call a second; the code for the DAC comes out, and `status()`: the mode, what
  happened, and `good_to`, how far it is off at most, 19 times in 20 against the
  receiver's pulse. `time_at(count)` is the time of any count of the timer, `after(time)`
  how far it would be off by then alone. It finds out how the DAC pulls
  (`servo::knob`) and how large the receiver's lasting error is (`lasting.hpp`), and sees
  to missed calls, a wrapped timer, a jump, and a receiver that miscounts its seconds. It
  is made of the parts below.
- `ensemble_clock.hpp`: `ensemble_clock<N>`, beside a `clock`: receivers and second clocks
  told in the same words, read by the clock's timer. `times()` is the ensemble's time, the
  clock's and the raw receiver's, each with its `good_to`; `fault()` says who is off, and
  `trusts(i)` whether member i has a say. A receiver that was found wrong is left out
  until it agrees with the rest. `receiver::under("roof")` names a sky that several share.
- `pps.hpp`: `pps_phase<Bits>` turns raw capture-counter values of the GNSS PPS into
  exact phase samples (local minus GNSS, s), with the receiver's qErr and the calibrated
  cable/receiver delay applied; counts are extended from the elapsed GNSS seconds, so
  gaps of any length are resolved; a misnumbered edge is refused (its residual jumps by
  a second against the last accepted edge, which the oscillator can move by at most
  `max_offset` per second: so not after a gap longer than 1 / `max_offset`, 1e4 s).
  A streak of misnumbered edges stays refused however long it lasts: while each edge
  keeps to the track of the last refused one it continues the relabel, and the first
  edge back on the accepted track ends it; `refused()` counts them.
  Two paths feed it: a free-running counter's raw value (`add(raw, ...)`), or a
  time-to-digital converter's extended time (`add(ref_time, ...)`, with `capture_hz` the
  converter's reference frequency), whose fraction of a period is kept exactly.
- `capture.hpp` (the GPSDO HAT's capture path, decision 0086): from a ScioSense AS6500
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
  onto the temperature terms during a swing. The temperature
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
  (a running mean would swing with the room and put part of the swing back).
- Temperature in the loop (decision 0055): `discipline::update(sample,
  celsius)` with `discipline_config::tempco_bound` adds the frequency wander a
  temperature change can cause to the filter's process noise, random-walk FM of
  (bound dT/dt)^2, the rate smoothed over 60 s and clamped (0.01 K/s), so a swinging
  room is not read as GNSS steps. The bound needs a margin over the true tempco (about
  twice: the smoothed rate lags and is zero where the temperature turns, and the loop's
  own steering errs by the EFC model's gain error).
- `ensemble.hpp`: `ensemble`, a 6-state filter of the OCXO and TCXO against GNSS with a
  monitor per measurement; the pattern of disturbed measurements names the faulty
  member (GNSS, OCXO or TCXO). The standalone profile's fixed form; the HAT uses
  `clock_ensemble`.
- `clock_ensemble.hpp`: `clock_ensemble<N, G>`, an ensemble of N clocks measured against
  the local (steered) oscillator, whose estimate of the local oscillator against true
  time is the ensemble time (`time()`: phase, frequency, drift and their covariance).
  Each member is declared a `reference` (a time source: white PM and an offset,
  calibrated or estimated against the other references), an `oscillator` (phase,
  frequency and drift with q1 to q3; or `same_clock` as another member: a second output
  of one clock, with its own noise and offset), or `derived` (an output made from the
  local oscillator, monitored against `expect()`, never estimating). G correlation
  groups each add one common error state (white or Gauss-Markov) to their members'
  measurements, so a box disciplined to GNSS is not counted as independent of GNSS.
  Members may be absent; a long-absent oscillator restarts from its next sample. Each
  member has its own `source_monitor`; a step in one of several references moves its
  offset, a step in the only reference moves time. Per member: `status()` (used, fault,
  residual, the Kalman gain on the ensemble time this epoch) and `member()` (its
  estimate). Fault attribution: `blame::local` (every present member, across independent
  sources), `source` (one group or clock family), `member`, `several`.
- `characterize.hpp`: `characterizer<N, K, Cap>`, every pair of the N + 1 clocks' AVAR at
  K octave taus from the ensemble's own samples (stability's exact streaming estimator,
  each pair over the samples both have without a gap, the local oscillator's steering
  removed), each clock's own AVAR by the N-cornered hat (`stability::n_cornered_hat`),
  its noise model by `estimation::fit_noise`, the weights 1/sigma^2 at a tau, and
  `configure()`, which writes the fits into a `clock_ensemble_config`.

The caller owns the actuator: it turns `discipline_output::request` into an EFC code or
NCO addend (`servo`) and reports what was realized with `applied()`.

[USAGE.md](USAGE.md) shows it in use. Examples: `examples/gpsdo_first.cpp` (`clock`
through warm-up, lock, eight hours of holdover and recovery), `gpsdo_events.cpp` (the same
told by data sheets, with a receiver that fails in four ways), `gpsdo_three.cpp`
(`ensemble_clock` beside a clock whose receiver goes wrong), `gpsdo_liar.cpp` (four
references of which one drifts away, drawn), `gpsdo_learn.cpp` (`characterizer`),
`gpsdo_dac.cpp` (from a timer's count to a DAC's code, with `servo`), `gpsdo_timer.cpp`
(`pps_phase`), `gpsdo_trouble.cpp` (a drifting reference among one to four) and
`gpsdo_days.cpp` (false alarms and errors, counted over nine simulated days).

Untrusted input: the converter's result registers (`decode_result` and the conversion after it, fuzzed by `gpsdo_capture_fuzz`); otherwise capture counts and measurements, not bytes.
Footprint gate: `gpsdo_footprint`.

## Files
- `include/vtr/gpsdo/clock.hpp`: `clock`, a whole clock with one receiver, one DAC and
  one timer; `receiver`, `clock_config`, `clock_reading`, `clock_status`, `event`. Its
  bodies are in `include/vtr/gpsdo/detail/clock_impl.hpp`.
- `include/vtr/gpsdo/ensemble_clock.hpp`: `ensemble_clock<N>`, `ensemble_member`,
  `second_clock`, `time_quality`, `ensemble_times`. Its bodies are in
  `include/vtr/gpsdo/detail/ensemble_clock_impl.hpp`, and what it asks the quartz when only
  two receivers are left, in `include/vtr/gpsdo/detail/third_witness.hpp`.
- `include/vtr/gpsdo/quartz.hpp`: `quartz::ovenized`, `quartz::tcxo`,
  `quartz::data_sheet`.
- `include/vtr/gpsdo/lasting.hpp`: `lasting_error`, the receiver's error that lasts, found
  from the filter's surprises.
- `include/vtr/gpsdo/capture.hpp`: `tdc_converter`, an AS6500 reading (REFID, TSTOP) to
  exact time against the reference oscillator; `code_density` calibration,
  `skew_calibration`, and the `input_phase` and `frequency_phase` channels.
- `include/vtr/gpsdo/pps.hpp`: `pps_phase`, PPS captures to exact phase samples.
- `include/vtr/gpsdo/monitor.hpp`: `source_monitor`, outliers, steps, noise, quarantine.
- `include/vtr/gpsdo/discipline.hpp`: `discipline`, the loop and its modes;
  `crossover_time`; `steering_ledger`.
- `include/vtr/gpsdo/compensation.hpp`: `temperature_feedforward`, `efc_calibration`,
  `efc_dither`.
- `include/vtr/gpsdo/ensemble.hpp`: `ensemble`, the fixed OCXO, TCXO and GNSS form.
- `include/vtr/gpsdo/clock_ensemble.hpp`: `clock_ensemble<N, G>`, the N-clock ensemble. Its
  bodies are in `include/vtr/gpsdo/detail/clock_ensemble_impl.hpp`.
- `include/vtr/gpsdo/characterize.hpp`: `characterizer`, pair AVARs, the N-cornered hat,
  noise fits and weights.

## Ownership, cancellation, allocation
Values only; no allocation. A `clock` is about 5 KiB, a `discipline` about 4 of them (the
monitor's windows). A
`code_density<1024>` is 8 KiB (a histogram and a table of 4-byte entries per bin).

## Limits and frames
- `clock`: a timer of up to 10 GHz that wraps after more than 4 s (`clock_config::valid`;
  the constructor panics otherwise). A missed or doubled call of `second` is resolved from
  the count if the next pulse comes within half a wrap; each missed one costs one update
  of the loop then. The pulse has to stay within 1 ms, and 1e-4 of the time since the last
  one, of its place in the second: after 60 that do not, the clock starts again there.
- `pps_phase`: the oscillator's phase must move less than half a counter wrap between
  accepted edges (8.9 s for 32 bits at 240 MHz); `max_offset` bounds the believable
  frequency offset (default 1e-4).
- `tdc_converter`: REFCLK_DIVISIONS at most 2^20, REFID 2 to 24 bits, at most 1024 coarse
  ticks per reference period. A coarse window spans less than 2^29 ticks, starts within
  2^60 ticks of zero (so does `coarse_at_zero`), and must be within 2^(bits-1) periods of
  the truth (0.84 s at 10 MHz with 24 bits) for the extension to be right. Outside that
  the edge is refused or, a whole number of wraps off, accepted at the window's wrap.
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
- `source_monitor`: a recovery window of `monitor_config::recover` samples, 3 to
  `max_recover` (128; outside, `source_monitor::valid` refuses it and the constructor
  panics); a 300-sample NIS window.
- The loop runs once per PPS (`tau` = 1 s by default); every update is O(1). The
  discipline's durations (`lock_dwell`, `warmup_min`, `warmup_max`, `holdover_after`, the
  warm-up history's 60 s) are seconds at any `tau`: each becomes ceil(seconds / tau)
  updates, and `max_slew` allows `max_slew * tau` per update.
- `temperature_feedforward`: a ring of up to 64 block means (`lag_blocks`, 30 by
  default; 1.5 KiB fixed); it learns once per block (60 s), after `learn_after` (600 s)
  plus `lag_blocks` blocks of unbroken lock.
- `efc_dither`: 8 sums per period, O(1) per second; the amplitude is a whole number of
  codes (at least one, at most 1e9).
- `clock_ensemble<N, G>`: S = 3 + 3N + G states (25 for the HAT's seven members and one
  group); one update is a UD predict, O(S^3) (it builds S x S transition and noise
  matrices and an S x 2S work matrix on the stack: 8.5 KiB at S = 13 on a Cortex-M33, and
  by the square of S about 32 KiB at 25), plus one O(S^2) scalar update per member. A
  member's start, restart or reacquire is one more O(S^3) predict. The object holds the
  filter (S^2 + S doubles) and a `source_monitor` per member (about 3 KiB each).
- `ensemble_clock<N>`: a `clock_ensemble<N, N / 2>`, about 200 bytes for each member, and
  the witness that two receivers need: 10.0 KiB for N = 2 and 19.2 KiB for N = 4 on a
  64-bit machine. An error that lasts is taken to be the same for minutes, and counts in
  each pulse's variance; receivers under one sky weigh as one.
- `characterizer<N, K, Cap>`: a ring of Cap samples per member (8 bytes each, Cap a
  power of two of at least 2^K + 1; 2^(K+1) by default) and an exact AVAR estimator per
  pair, (N + 1) N / 2 of them at K factors; for N = 7, K = 8: 28 KiB of rings. Averaging
  times reach 2^(K-1) epochs: longer ones need a decimated record (not provided). Phases
  are kept in femtoseconds; a member whose phase moves 2^62 fs (4600 s) from the start
  of its run starts a new run.

## Known hazards
- **A quartz's name is a promise too.** `clock` counts on what cheap parts of the name
  keep. One six times worse lay outside `good_to` in all four runs of 8 hours alone, and
  inside it for 99% of a day with pulses. `quartz::data_sheet` takes the part's own
  numbers.
- **Capture quantization does not average when locked.** A locked oscillator barely moves
  against its own capture clock, so the ±half-count error becomes a slowly varying bias
  (a hanging bridge on the capture side): up to 2.1 ns at 240 MHz. Set
  `monitor_config::bias_allowance` to it (and to half the receiver clock period without
  qErr) or the step detector will call it a fault; a TDC or a dithered capture removes
  it in hardware.
- **The noise model must cover what the oscillator does.** Flicker FM and the tail of
  warm-up are not finite-state; the filter's q2 and q3 must be large enough to cover them,
  or the CUSUM sees model error as a step (found in the twin and fixed by the
  configuration; `fit_noise` on measured stabilities supplies the values). Temperature is
  covered only with the temperature given and `tempco_bound` set: without them a +-2 K,
  six-hour room throws a 5e-10/K OCXO's loop out of lock 31 times a day (kept as a test),
  and the feed-forward, which needs 40 minutes of lock before its first difference, then
  never becomes active.
- **An ensemble's correlations are declared, not discovered.** Two members that share a
  source but are not declared so (`same_clock`, a group) are counted as independent: the
  ensemble reports a variance smaller than its error (a box's PPS and 10 MHz undeclared:
  5/3 too small in holdover; GNSS and a box disciplined to it: 1.46; both measured in
  the tests). The characterizer's cornered hat assumes independence too: leave
  correlated members out of its mask.
- **The cornered hat cannot resolve a clock far quieter than the rest.** Its value for
  that clock is a difference of large numbers and can be negative; the fit skips such
  points and fails with fewer than five left, so the ensemble's configured noise for the
  quietest clock (often the OCXO) should come from a fit at the averaging times where it
  is resolved, or from its datasheet.
- **A step seen by several members takes two recovery windows.** After a step of the
  local oscillator or of a box (PPS and 10 MHz) every member that saw it is quarantined;
  the first to settle re-aligns, and every other quarantined member whose prediction that
  moved starts its watch again (`source_monitor::rewatch`), since its residuals so far
  were measured against the old prediction (without that, the box's 10 MHz re-aligned by
  the step its PPS had already corrected, and faulted again). Those return one
  `monitor_config::recover` window later. A re-aligned state is reopened by four times
  the member's predicted variance, not its noise alone: a 10 MHz re-aligned against the
  box phase its 1 ns PPS had just set otherwise locked its offset 0.5 ns off, and the PPS
  was quarantined every few hundred seconds after.
- **A reference step with no other healthy reference moves time.** As in `ensemble`, the
  only trusted reference defines time: its step is followed (deliberately, after the
  quarantine), and every clock moves with it.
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
- **An error that lasts looks like a fault.** The step detector takes the errors of
  successive samples to be independent. Then the default `cusum_h` quarantines a good PPS
  once in 190 days (31 times in 5996 simulated days). A receiver's error that lasts for
  minutes (multipath, satellites that come and go) breaks that at any threshold: 1 ns of
  it with a time constant of 100 s, beside 2 ns of white noise and included in
  `measurement_variance`, gives 66 to 82 quarantines a day (`examples/gpsdo_days.cpp`).
  Set `monitor_config::bias_allowance` to three times its standard deviation; a lasting
  fault about as small then goes unseen. `fault::step` alone therefore does not mean that
  the receiver moved: `discipline_output::phase` after the return is the size of the step.
- **A pulse error told too small refuses good pulses.** With the standard deviation behind
  `measurement_variance` 10% below the true one, `cusum_h`'s default quarantines a good
  PPS once in 37 days, and 20% below, once in 1.7 days (300 simulated days: decision
  0032). Round it up.
- **Two references are not enough.** Only the local oscillator can tell which of two
  drifts, and only while the drift is faster than its own wandering. Of 60 simulated days
  (q1 1e-24, q2 1e-29) with one drifting at 0.001 ns/s, 58 ended more than 20 ns off; at
  0.01 ns/s none did, but 17 did with q1 and q2 a hundred times larger, by up to 640 ns.
  Four references stayed within 1 ns in 30 such days with either rate and the noisier
  oscillator.

## Not supported
Feed-forward from features other than the oscillator's temperature (supply voltage),
receiver time-jump detection from receiver messages (only the phase evidence is used),
UTC/leap-second handling (in `timebase`), the multi-oscillator output selection. In the
capture path: the AS6500's LVDS output, channel combination and high-resolution modes
(only the SPI register format), and learning a channel's constant offset from uncorrelated
edges (the code-density test cannot see one; it is the channel's skew). In
`clock_ensemble`: flicker noises (only q1 to q3 and white PM are modelled), a reference
with a rate of its own (its offset may wander as a random walk, `bias_noise`), a clock
observed by a reference (`same_clock` names an oscillator), the PPS quantization of a
receiver whose clock is also a member (the sawtooth's link to CLK_OUT's phase is not
modelled; use qErr), and averaging times beyond the characterizer's ring.

## Verification
- `gpsdo_test`, against the simulated twin (`clocksim`, fixed seeds): PPS captures and
  misnumbered edges; from a cold start, warm-up, acquisition and lock within an hour,
  under 5 ns rms with qErr; holdover within its predicted bound and recovery; outliers
  and GNSS steps; the temperature bound, the feed-forward (tempco and aging), EFC
  calibration and the dither; the durations are seconds at any update interval.
- `gpsdo_coverage_test`, 30 situations on `clocksim::bench`, 4 seeds each: how often the
  truth lay within `good_to`; 95% or more but for the two that the guide names.
- `gpsdo_clock_test`: the events of a bad day in order, missed calls, refused codes.
- `gpsdo_ensemble_clock_test`: the same count for three times in ten situations, and
  who is blamed, left out and believed again. `gpsdo_two_receivers_test`: with two, the
  right one is named or none.
- `gpsdo_ensemble_test`, clocksim oscillators with fixed seeds: each ensemble result
  against its closed form (groups, steering, gaps, step attribution) and the
  characterizer's fits.
- `gpsdo_capture_test`, against a simulated AS6500 channel: exact conversions, REFID
  extension and the window, the code-density table, `pps_phase`'s TDC path, the
  frequency unwrap and the skew between two converters.
- `gpsdo_capture_fuzz`: an accepted time lies in its window; fractions are monotonic.
- Evidence: `tests/README.md`; mutation specs: `tests/mutations.json`.

## Benchmarks
`benchmarks/gpsdo_bench.cpp` (`gpsdo_bench`), Clang 20 optimized (linux-clang), not
pinned, under the measurement lock on a quiet machine, `tools/bench/collect.py --runs 5
gpsdo_bench`, fastest median of five, ns for each operation. 5950X: 2026-12-25, AMD Ryzen
9 5950X, 1-minute load 0.97 to 1.26 on 32 threads. i7: 2026-12-16, Intel Core i7-4810MQ
(Haswell, 2.8 GHz), load 0.99 to 1.14 on 8 threads.

| Operation | 5950X | i7 |
|---|---|---|
| capture one edge (decode, calibrate, extend, window check) | 11.3 | 44.9 |
| clock-rate input sample (frequency unwrap) | 13.8 | 35.3 |
| code-density add (one uncorrelated edge) | 1.4 | 6.1 |
| discipline update (one PPS second, locked) | not measured | not measured |
| ensemble update (two measurements) | 380.3 | 2,510 |
| `clock_ensemble` update (7 members, 1 group, 25 states) | 18,340 | 42,040 |
| `characterizer` add (7 members, 28 pairs, 8 taus) | 1,146 | 3,537 |
| `clock`, one second, locked | 181.0 | not measured |
| the same with an `ensemble_clock` of 3 receivers | 2,898 | not measured |

The i7's number for the ensemble update is from before `fmath::sqrt` used the processor's
instruction. With the integer root of that day the 5950X takes 1,027 ns for it. Processors
without a root for doubles still use that one.

At one update per second this is at most some tens of microseconds a second on these
machines.

A microcontroller, counted: instructions of a Cortex-M33 with its doubles in software
(`-Os`, GCC 16.1), the average of 1000 locked seconds in QEMU, 2026-12-25. The program is
`cm_gpsdo_second` of `platforms/mps2-an505`, whose README has the command.

| A second of | instructions | of a core that does 150 million | in `fmath::sqrt` | stack, at most |
|---|---|---|---|---|
| `clock` | 163,000 | 0.11% | 28%, 6 roots | 1.6 KiB |
| `ensemble_clock<3>`, besides | 1,843,000 | 1.2% | 7%, 16 roots | 9.3 KiB |

An instruction takes a cycle or more, so the shares of a real chip's time are larger; how
much was not measured. A clock that starts again (`event::started_again`) takes about
5 KiB of stack for that moment, by the compiler's numbers.

A few hundred edges a second cost well under a millisecond a second. A calibration burst
at the SPI's rate needs only `add` per edge, with `update` once a second.
