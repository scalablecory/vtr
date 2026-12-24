# Changelog: adc

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- `describe(error)`: what happened and what to look at, for the person who runs the
  program.
- `USAGE.md`, the usage guide, on examples that replace the one that only called the API: a
  battery's voltage, a mean that cancels the hum of the mains, with its faults, and a
  battery watched once a second.
- Fixed: the simulated converter's `next_due()` is due at once after a queued capture's
  cancel.

## 0.1.0

- First version (phase 13f, decision 0099): one conversion or a paced capture with lost
  samples reported, the code conversions, the concepts, a simulated converter with faults,
  and the contract suite.
- Known hazards: a late poll loses samples (reported as a discontinuity).
