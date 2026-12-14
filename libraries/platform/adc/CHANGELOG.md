# Changelog: adc

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0

- First version (phase 13f, decision 0099): one conversion or a paced capture with lost
  samples reported, the code conversions, the concepts, a simulated converter with faults,
  and the contract suite.
- Known hazards: a late poll loses samples (reported as a discontinuity).
