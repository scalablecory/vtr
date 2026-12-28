# Changelog: i2s

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- The guide's tone on a Raspberry Pi Pico 2, and a timer for tea with a bell that does not
  click (`pico2_tea_timer`): on the simulated board, not on a real one yet.
- `output` and `input`, a port's two directions as concepts. `play` takes any output and
  `record` any input, and a controller may have a port of one direction, such as an
  amplifier's. The contract suite passes over the reads of a port that only plays.
- The guide's tone is softer: 42 dB below full scale, not 12.
- `vtr/i2s/stream.hpp`: `i2s::play(port, memory, fill)` and `i2s::record(port, memory,
  look)`, sound as a function of frames (decision 0274). The program gives or takes
  numbers in 32-bit full scale, for a port with two channels. The two buffers on the way,
  the bytes and the end are the library's; a gap is told by `after_gap()`. `bytes_for`
  says how much memory a length of sound needs. The guide's programs are written with
  them. Known hazard: a function of `play` or `record` holds up a controller without DMA.
- A new error, `timed_out`, from `io::within`. Breaking for a `switch` over all values.
- The guide's programs are run by `exec::run` (decision 0243).
- `describe(error)`: what happened and what to look at, for the person who runs the
  program.
- `USAGE.md`, the usage guide, on examples that replace the one that only called the API: a
  tone without a gap, a loudness meter with its faults, and the tone on a Raspberry Pi 3
  (compiled, not run). The README has the common sections.

## 0.1.0

- First version (phase 13f, decision 0088): stream configuration (rate, channels, sample
  and slot width, I²S, justified and DSP/TDM formats, clock role), a port that plays and
  captures buffers back to back and reports underruns and overruns, stop, the sample
  helpers, the concepts, a simulated controller with a far end and faults, and the
  contract suite.
- Known hazards: latency is the queue.
