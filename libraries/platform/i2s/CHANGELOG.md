# Changelog: i2s

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- The guide's programs are run by `exec::run` (decision 0243), and `play` returns why it
  ended.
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
