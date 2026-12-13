# Changelog: i2s

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0

- First version (phase 13f, decision 0088): stream configuration (rate, channels, sample
  and slot width, I²S, justified and DSP/TDM formats, clock role), a port that plays and
  captures buffers back to back and reports underruns and overruns, stop, the sample
  helpers, the concepts, a simulated controller with a far end and faults, and the
  contract suite.
- Known hazards: latency is the queue.
