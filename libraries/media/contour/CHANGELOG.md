# Changelog

## Unreleased

- `enhancer`: Contour as one effect in a chain of `audio`, with a listener's two knobs in
  decibels, the middle as loud as it was, and `hold` (decision 0247 item 20). `range` says
  how far the knobs go, and `knobs_for` finds `prepare`'s two resistances. The library now
  depends on `audio`. A turn of its knobs costs about 0.01 ms.
- `filters_for`: the enhancer's four filters alone, the middle as loud as it was. A
  chain's `turned<enhancer>()` says how far `hold` has the bass down now, for a display.
- The guide says what makes it more than a boost, measured beside an ordinary boost and a
  bass shelf: the top that slides as the knob turns, and the deep notes that come later. It
  names the patent once, and `hold` as the library's own.
- `contour_listen` takes a song of yours, and makes its four versions equally loud.
- `describe(error)`: each error in words, for the person who runs the program.
- `USAGE.md`, the usage guide, with eight examples whose output is tested; they replace the
  two that only called the API. The README has the common sections; its hazards are
  titled: the middle comes out 20 dB softer, `treble` works backwards, a boosted bass can
  exceed full scale, the parts are assumed.
- `dynamics_stage` implements `conflict_with` (the one serial-stage child protocol);
  `conflict_fault` is removed.

## 0.1.0 — 2026-12-11

- The optional dynamics adapter now transports typed failure details. Add a
  compiled two-band streaming example and composition/lifecycle regressions.

- Renamed the package/API to Contour at the owner's request. SmartVektor remains
  an inspiration for the initial reference; the earlier description follows.

Experimental independently packaged smartvektor component for the WAV/SmartVektor
composition. Caller-owned storage; verification and limits in README.
