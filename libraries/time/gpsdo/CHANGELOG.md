# Changelog: gpsdo

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- `ensemble_clock` begins in place. It made a second filter on the stack, so one of three
  members took 21 KiB when its clock locked and overflowed a microcontroller's 16 KiB; now
  it takes 9.3 KiB. The README has the instructions of a second on a Cortex-M33.
- `ensemble_clock` with two receivers that drift apart names the right one, by the word of
  the quartz, or says that it cannot tell (`blame::either`). It named the wrong one as often
  as not below 0.05 ns/s, and with a TCXO at any drift, while `good_to` stayed small.
- `pps_phase::set_delay`, and `zero_moved` in `discipline` and `clock_ensemble`: a cable's
  delay corrected while the clock runs, without a fault that nobody made.
- `pps_phase::grid`: where a second begins on the count, to compare another pulse with it.
- `clock` (`clock.hpp`, decision 0249): a whole clock with one receiver, one DAC and one
  timer, told in the words of three data sheets. `status().good_to` holds 19 times in 20;
  the two situations found in which it does not are in the guide. With it `quartz`
  (`quartz.hpp`), `lasting_error` (`lasting.hpp`), and `describe` for a `mode` and an
  `event`. The guide begins with it, and `gpsdo_events` is new.
- `ensemble_clock` (`ensemble_clock.hpp`, decision 0249): several receivers and second clocks
  beside a `clock`, told in the same words, and three times apart with how good each is.
  `gpsdo_three` shows it. For it `clock_ensemble` gained `expect_noise` and `watch_again`;
  its bodies are in `detail/clock_ensemble_impl.hpp`, a pure move.
- `discipline` gained `expect`, `doubt_frequency` and `source`, and `source_monitor`
  gained `allow`, all for `clock`. What was there gives the same results.
- Hazard named in the README: "A quartz's name is a promise too".
- A sample whose phase is a NaN or an infinity counts as no pulse in `discipline`,
  `clock_ensemble` and `ensemble`; it became the clock's phase for good
  before, in a loop that went on saying that it was locked. `discipline::not_finite()`
  counts them. `pps_phase` refuses an edge whose qErr is not finite. With finite input
  nothing changed by a bit (decision 0249).
- `describe` for `capture_error` and `fault`: each in words, for the person who runs the
  program.
- A usage guide, `USAGE.md`, and its examples: a quartz through eight hours without GPS,
  four receivers of which one lies, the noise of receivers and quartz learned from a day,
  the way from a timer's count to a DAC's code, times from a timer, what one receiver's
  jump does, and false alarms counted over days. They replace `disciplined_ocxo.cpp`.
- `monitor_config::cusum_h` is 15 by default, was 8 (decision 0032's amendment): a good
  receiver with independent errors is quarantined once in 190 simulated days, not five
  times a day. A 5 ns jump is found after 9 s, not 5, and a drift of 0.1 ns/s after 35 s,
  not 27; one of 2 ps/s, found before only by chance, is followed.
- Hazards named in the README: "An error that lasts looks like a fault",
  "A pulse error told too small refuses good pulses", "Two references are not enough".
- `monitor_config::recover` outside `min_recover` to `max_recover` (3 to 128) is refused:
  `source_monitor::valid()` says so, `clock_ensemble::valid()` includes it, and the
  monitor's constructor panics on it. It was clamped to that range without a word.
- `discipline`'s durations (`lock_dwell`, `warmup_min`, `warmup_max`, `holdover_after`,
  the warm-up history's spacing) counted `update()` calls as seconds, and `max_slew`
  applied per update: with `tau` other than 1 each was off by the factor `tau`. They are
  converted to updates at construction, and the slew limit is `max_slew * tau` (phase
  13h A5; behaviour at `tau` = 1 is unchanged).

- GPSDO HAT item L3 (decision 0086): `capture.hpp`, the time-to-digital converter path.
  `decode_result` reads an AS6500 channel's result bytes (fuzzed: `gpsdo_capture_fuzz`).
  `tdc_converter` extends REFID across its wraps from the PIO's coarse window and refuses
  a fine time outside it. `code_density` calibrates gain and nonlinearity by the
  code-density test. `frequency_phase` unwraps a picked clock-rate input's phase.
  `skew_calibration` and `interval` relate channels on one converter or both.
  `pps_phase` gains a TDC path (`add(ref_time, ...)`) beside the counter path, with
  the same misnumbered-edge refusal; its internal counts carry a Q0.32 fraction.
- gpsdo-hat L4: `clock_ensemble<N, G>` (`clock_ensemble.hpp`), an ensemble of N clocks
  against the local oscillator, each declared a reference, an oscillator (its own clock,
  or `same_clock` as another member) or a derived output, with G correlation groups
  (one common error state each); members come and go (a long-absent oscillator
  restarts), each has its own source monitor, a step in one of several references moves
  its offset rather than time, and faults are attributed to a member, a shared source,
  the local oscillator or several. `characterizer<N, K, Cap>` (`characterize.hpp`):
  pairwise AVAR of every clock pair from the ensemble's samples (gaps skipped, steering
  removed), the N-cornered hat, the noise fit per clock, weights, and `configure()`. The
  library now depends on `stability`. `ensemble` is unchanged. `source_monitor::rewatch()`
  restarts a quarantined source's watch window (the ensemble calls it when another
  member's re-alignment moved that source's prediction).

- Review P13T-10: `efc_dither` forgets: its running gain estimate weighs each period's
  sums by `1 - 1/dither_config::memory` (16 estimates; 0 keeps them all), so a gain that
  changes with age or temperature is followed.
- Phase 13 (decision 0055): `temperature_feedforward` regresses on differences of
  minute means 30 minutes apart, with a constant, so aging is a parameter of its own
  (`coefficients()[0]`, per second) instead of tempco learned during a swing (M3T-1's
  remainder); its reference temperature is the one at which it became active, held.
  `discipline::update(sample, celsius)` and `discipline_config::tempco_bound` put
  temperature-driven frequency wander in the filter's model (NM-17). `efc_dither`
  measures the EFC gain in lock, with `discipline::perturbed()` and
  `relabel_perturbation()`.
- M3 review: `pps_phase` keeps refusing a streak of misnumbered edges past 1e4 s and
  counts them (`refused()`, M3T-4); tests that fail without NM-3's last-edge bound
  (M3T-7) and NM-12's reacquire rate and covariance (M3T-6).
- Phase 8: `temperature_feedforward` (learned in lock, steered in every mode once the
  temperature has moved, as the change since the learning mean; zero priors on the
  temperature coefficients, review NM-1) and
  `efc_calibration` (the EFC gain from two code holds); `discipline::compensated()` and
  `free_frequency()`.
- M3 review: `temperature_feedforward` learns only while the temperature's spread over
  its memory is at least `min_spread`, instead of latching once excited: at a constant
  temperature after a swing, aging walked the coefficients without bound (M3T-1). Its
  counters are 64-bit (M3T-12). The "zero prior" is documented as a covariance cap
  (M3T-16).
- Phase 8: `pps_phase` bounds the residual's jump since the last accepted edge, so a
  misnumbered edge is refused however long the record (review NM-3); `ensemble`
  reacquires a GNSS step by re-aligning both clocks with the rate and re-opening their
  covariance, and no longer blames the TCXO for it (review NM-12).

- Experimental: PPS phase from captures, source monitor, disciplining loop with modes and
  holdover bound, steering ledger, OCXO-TCXO ensemble with fault attribution (decision
  0032, proposed).
