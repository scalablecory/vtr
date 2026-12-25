# Changelog: clocksim

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- The GPSDO HAT's model has the Raspberry Pi's clock on its fifth input
  (`hat_params::pi_clock_hz`, `set_pi_clock`), with the truth in `hat_truth::pi_phase`. It is
  off until it gets a frequency, and the other clocks' noise is the same with it and without.
- Kinds of quartz by name (`quartz.hpp`), `oscillator::step` with a time and conditions in
  words, `run`, `offset` and `runs`; outages that come again, a receiver's error that
  lasts, and `bench`, a whole board (decision 0249), whose `count_after` catches the pulse
  of anything else that you simulate. `clocksim` depends on `nmea`, `time`
  and `timebase` for them. The calls with bare numbers are as they were.
- `gnss_receiver::add_outage` returns whether it was kept, and dropped the ninth without a
  word before. It and `add_jump` are `[[nodiscard]]` (decision 0249).
- A usage guide, `USAGE.md`, and its examples: three oscillators for a week, a loop
  through an outage, and the same loop on a hundred clocks. They replace `free_run.cpp`.
- Hazards named in the README: "Two models with one seed have the same noise".
- Experimental: simulated oscillators (power-law noise, drift, warm-up, temperature,
  EFC), GNSS receiver PPS (sawtooth, qErr, bias, ionosphere, outages) and capture
  counters (decision 0032, proposed).
- The GPSDO HAT's twin (`hat.hpp`): the AS6500 channel model (moved from gpsdo's
  capture tests), the two-DAC EFC chain, board temperatures and TMP117 sensors, and
  `gpsdo_hat`, driven one second at a time, with faults; closed-loop tests with gpsdo
  and servo. `oscillator::step` takes an external frequency, `jump_frequency()` steps
  it, and `gnss_receiver::add_jump()` shifts its time.
