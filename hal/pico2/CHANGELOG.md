# Changelog: pico2

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- `computer`: a Raspberry Pi Pico 2 as one object that is given the list of what a program
  uses (decision 0276), with `led` and `output`, and a simulated Pico 2 for a program's own
  tests.
- Known hazards: "Two names swapped", "An unmasked interrupt", "A wait that holds the core".
