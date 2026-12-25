# Changelog

## Unreleased

- `describe(error)`: each error in words, for the person who runs the program.
- `USAGE.md`, the usage guide, with six examples whose output is tested; they replace the
  two that only called the API. The README has the common sections; its hazards are
  titled: the middle comes out 20 dB softer, `treble` works backwards, the parts are
  assumed.
- `dynamics_stage` implements `conflict_with` (the one serial-stage child protocol);
  `conflict_fault` is removed.

## 0.1.0 — 2026-12-11

- The optional dynamics adapter now transports typed failure details. Add a
  compiled two-band streaming example and composition/lifecycle regressions.

- Renamed the package/API to Contour at the owner's request. SmartVektor remains
  an inspiration for the initial reference; the earlier description follows.

Experimental independently packaged smartvektor component for the WAV/SmartVektor
composition. Caller-owned storage; verification and limits in README.
