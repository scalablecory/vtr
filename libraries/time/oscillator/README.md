# oscillator

Status: experimental (0.1.0). Decision 0058.

Names: target `vtr::oscillator`, include `<vtr/oscillator/...>`, namespace
`vtr::oscillator`.

Oscillator support against a PPS reference, independent of the hardware: how stable each
oscillator is now, which one to use for a given averaging time, and a model of its
frequency (offset, aging, temperature). The disciplining loop itself is
`gpsdo::discipline` (decision 0032); decision 0058 records its measured lock time and
jitter.

- a crystal's rate over the temperature, with its ageing, learned from comparisons with a
  better clock, and predicted with the range that holds the truth 19 times in 20;
- the steadiest of several oscillators over a span, with one statistic for each;
- windowed ADEV, MDEV, TDEV and TIE rms of an oscillator against a PPS, exact, restarted
  after a missing pulse rather than bridging it;
- a selector that chooses the oscillator with the least windowed ADEV, with hysteresis;
- a frequency model (offset, aging, temperature) learned by recursive least squares, so
  a temperature swing is not learned as aging nor aging as a tempco.

API: `vtr/oscillator/crystal.hpp` (`crystal`, `watch_crystal`),
`vtr/oscillator/steadiest.hpp` (`steadiest<Count>`), and below them
`vtr/oscillator/statistics.hpp` (`pps_statistics<K, Window>`, `selector`,
`reports`), `vtr/oscillator/model.hpp` (`model`, `no_temperature`); each header opens
with its contract.

[USAGE.md](USAGE.md) shows it in use. Examples: `examples/oscillator_first.cpp` (a rate
against temperature, learned), `oscillator_alone.cpp` (a week without the reference,
drawn), `oscillator_choose.cpp` (the better of two against a PPS) and
`oscillator_known.cpp` (a test on made-up crystals).

Untrusted input: none (phase samples from the composition's capture driver).
Footprint gate: `oscillator_footprint`.

## Files

Header-only.

- `include/vtr/oscillator/crystal.hpp`: `crystal`, its configuration, `comparison`,
  `prediction`, `crystal_kind` and `watch_crystal`.
- `include/vtr/oscillator/steadiest.hpp`: `steadiest`, its configuration.
- `include/vtr/oscillator/statistics.hpp`: `pps_statistics`, `reports` and `selector`.
- `include/vtr/oscillator/model.hpp`: `model`, the older model, by recursive least
  squares.

## Ownership, cancellation, allocation
Values only; no allocation. `pps_statistics` and `steadiest` own their history rings (they
point into the object, so it is not copyable).

## Limits and frames
- `steadiest`: 2048 readings of 8 bytes for each oscillator, spans of 1 to 511 s.
- `pps_statistics`' history: the next power of two above `Window + 3 * 2^(K-1) + 1`
  samples per oscillator, an entry of 3 wide sums each (MDEV and TDEV need the first
  moment).
- Phase in picoseconds as `int64_t`: an accumulated phase difference of up to 106
  days (2^63 ps); the composition keeps the phase it passes within that (an oscillator
  off by 1e-3 reaches it after 290 years).

## Known hazards
- **A wrong PPS phase noise** in `model_config` over- or under-weights each interval
  against the priors; the frequency estimate converges either way, sooner or later.
- **Hysteresis delays a needed switch** by up to the time the windows take to show a 1.2
  ratio; a composition that must react to a failing oscillator at once should also watch
  the oscillator's own alarms.
- **Dropouts bound the averaging time**: a dropout restarts the windows, and ADEV at
  factor 2^i needs 2^(i+1) + 1 consecutive pulses. With one pulse in 200 missing nothing
  past 64 s is reported and `selector::choose` returns -1 there.
- **The model never forgets** (`model_config::lambda` = 1): an
  oscillator whose aging rate changes over months is fitted with one line through its
  history. A forgetting factor is not the default because, measured, it breaks the
  constant-temperature case: with a memory of 30 days the unexcited y0-tempco direction
  winds up to its prior and the 6-day test's drift and prediction fail (drift off by
  more than 5%, prediction by more than 2e-12). A composition that runs for months
  sets `lambda` with a temperature that moves, or restarts the model on a schedule.
- **`crystal` believes every comparison.** One that is wrong by a second, or a clock that
  somebody set, looks to it like another crystal, for good. Take single wild ones out
  before it (`robust::outliers`), and add what was set to the offsets that follow.
- **`crystal::predict` holds for a parabola.** A crystal that follows another curve is
  outside its range at temperatures that it was not compared at (`seen` is false there).
- **A temperature never seen gets an answer all the same** from `model::frequency`, which
  gives no uncertainty: after a week at one temperature its answer elsewhere is made up,
  and looks no different. `crystal` says how sure it is.
- **`model` does not check its input.** A NaN phase or temperature stays in the estimate
  for good; filter readings before `pulse`.

## Not supported
PPS capture itself, flicker-floor detection, a loop other than `gpsdo::discipline`, MTIE
over the window (`stability::mtie` is exact and can run beside it), the curve of an AT-cut
crystal (a cubic).

## Verification
- `oscillator_crystal_test` (8 cases): `crystal` equals an independent implementation in
  50 digits (`tests/crystal_reference.py`) to a millionth of its spread; the true rate is
  within its range 94.9% of the time or more, in each of nine kinds of week.
- `oscillator_steadiest_test` (6 cases): `steadiest` chooses as `pps_statistics` and
  `selector` do, with the same deviation to the bit; holes, spans and the margin.
- `oscillator_test` (8 cases): the windowed ADEV of two oscillators of opposite character,
  the selector, dropouts, the telemetry export, `model`, and the loop of
  `gpsdo::discipline` on a simulated OCXO.
- The figures: `tests/README.md`; mutation specs: `tests/mutations.json`.

## Benchmarks
`benchmarks/oscillator_bench.cpp` (`oscillator_bench`). 2026-12-25, AMD Ryzen 9 5950X,
Clang 20 optimized (linux-clang), not pinned, under the machine lock at a 1-minute load of
0.97 to 1.26 on 32 threads, `tools/bench/collect.py --runs 5 oscillator_bench`, fastest
median of five:

| Benchmark | ns/op |
|---|---|
| statistics push (4 estimators x 10 factors) | 702.7 |
| model pulse | 32.9 |
| `crystal` compare | 198.1 |
| `steadiest<2>` over 16 s, add | 970.0 |
