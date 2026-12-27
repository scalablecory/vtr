# Changelog

## Unreleased

- `with_less(setting, less)` for `enhancer` and `moving`: the setting whose room is that
  much smaller. With `room` it makes Contour an effect for `audio::with_room`, with each of
  its ways to leave room for the music (decision 0264).
- `moving`, in a header of its own: Contour with a third knob, `movement`, from -1 to 1.
  The bass knob moves by itself with each blow of the bass, deeper as it hits or deeper as
  it rings (decision 0263). At 0 it is `enhancer`, bit for bit, and a program without it
  has no code of it. `room` counts the movement, `room_for_any_movement` is one gain for
  its whole travel, and `movement_filter` is the filter alone, with `place()` for a
  display, which `moved_to` and `deepest_place` give the curve. The library now depends on
  `signal-envelope`.
- `enhancer`: Contour as one effect in a chain of `audio`, with two knobs from 0 to 1 and
  the middle as loud as it was. `bass` gives the frequency response that was measured on a
  ZO2 2.3, up to 14.9 dB at 23 Hz; `yellow`, `orange` and `red` are three places of it by
  name (decision 0260). `treble` rises as high, at 17 kHz, in even steps, and leaves the
  bass on its curve. The library now depends on `audio`.
- `room(enhancer)`: how much softer a sound has to be first, so that its bass and treble
  have room.
- Changed: `prepare` gives three sections, not four, and keeps 1 kHz as loud as it was; it
  came out 20 dB softer. The two `controls` are the enhancer's knobs: 0 leaves the sound
  as it is and 1 gives the most, for both. They were resistances, and `treble` worked
  backwards. Storage for a cascade is three states for each channel. Without arguments it
  is `yellow`.
- The guide says what makes it more than a boost, measured beside an ordinary boost: the
  top that slides as the knob turns, the deep notes, and when they come.
- `contour_listen` takes a song of yours, and makes its versions equally loud.
- `describe(error)`: each error in words, for the person who runs the program.
- `USAGE.md`, the usage guide, with examples whose output is tested; they replace the two
  that only called the API. The README has the common sections; its hazards are titled: "A
  boosted bass can exceed full scale", "`strength` is not the bass knob".
- `dynamics_stage` implements `conflict_with` (the one serial-stage child protocol);
  `conflict_fault` is removed.

## 0.1.0 — 2026-12-11

- The optional dynamics adapter now transports typed failure details. Add a
  compiled two-band streaming example and composition/lifecycle regressions.

- Renamed the package/API to Contour at the owner's request. SmartVektor remains
  an inspiration for the initial reference; the earlier description follows.

Experimental independently packaged smartvektor component for the WAV/SmartVektor
composition. Caller-owned storage; verification and limits in README.
