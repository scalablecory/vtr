# Changelog: oscillator

Versions follow [decision
0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and
unlicensed (decision 0001).

## 0.1.0 (unreleased)

- `oscillator_first` and `oscillator_alone` refuse a line that is not three numbers, and
  too few lines; `oscillator_first` used a time that it had never read. Output that a full
  disk does not take is a failure.
- The example `oscillator_choose` refuses a line that is neither two numbers nor `-`; it
  took a third column's neighbors for the oscillators, and `1,5 2,5` for no pulse.
- `crystal`: a crystal's rate over the temperature, learned from the offsets, with how
  sure a prediction is and whether the temperature was ever seen; it allows for a
  thermometer that jitters. `steadiest<Count>`: the choice among oscillators over a span
  in seconds, in 16 KB for each (decision 0249). `model`, `pps_statistics` and `selector`
  stay as they are.
- Hazards named in the README: "`crystal` believes every comparison", "`crystal::predict`
  holds for a parabola".
- A usage guide, `USAGE.md`, and its examples: a watch crystal learned against the
  temperature, a week without a reference, the better of two oscillators, and made-up
  crystals as a test. They replace `oscillator_example.cpp`.
- Hazards named in the README: "A temperature never seen gets an answer all the same",
  "`model` does not check its input".
- Phase 13 (decision 0058): `pps_statistics` (windowed ADEV, MDEV, TDEV and TIE against
  PPS, telemetry export through `reports`), `selector` (the best oscillator per averaging
  time, with hysteresis), `model` (frequency offset, aging and temperature by recursive
  least squares).
