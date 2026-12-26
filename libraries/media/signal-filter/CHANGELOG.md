# Changelog

## Unreleased

- The example `filter_hum` refuses a pitch with something behind it (`50x`).
- The usage guide begins with a WAV file that the reader names, freed of its hum
  (`examples/filter_hum.cpp`); the heartbeat is under "Testing your program".
- `chain<N>` in `chain.hpp`: sections that keep their state, take any sample, and can be
  changed while a signal runs (decision 0247 item 9). `section_error` is a byte.
- `time_constant` and `settled_times` in `settling.hpp`: how long filters need to settle.
  Usage guide unchanged: they are for a library that changes filters, as `audio` and
  `audio-transition` do; a program calls `chain<N>::change`.
- `describe(section_error)`: each error in words, for the person who runs the program.
- `USAGE.md`, the usage guide, with five examples whose output is tested; they replace the
  example that only called the API. The README has the common sections; its hazards are
  titled: stable coefficients can be unstable in motion, `evaluate` keeps what it is
  given, projection is no fade.

## 0.1.0 — 2026-12-11

Experimental normalized binary64 section arithmetic, named caller-owned state,
strict stored-coefficient validation, checked advancement and optional history
projection. Independent release gates are recorded in the ad-hoc plan.
