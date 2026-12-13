# Changelog: pwm

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0

- First version (phase 13f, decision 0088): waveforms changed at period boundaries,
  quantization to counter ticks, `apply` completing when in effect (superseded by a newer
  apply, cancel restoring the old waveform), the update slot drivers share, the concepts,
  a simulated controller with faults, and the contract suite.
- Known hazards: a canceled apply may have taken effect.
