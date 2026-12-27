# Changelog: audio-effect

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- `choice<&effect::field>("name", names)`: a knob over an enumeration, whose number is a
  place in the list of names. The usage guide shows it.
- `running::room()` and the third argument of its constructor: the room that an effect with
  `audio::with_room` leaves now, and what an earlier sound needed (decision 0264).
  `host::table::now`, `host::standing::needed` and `host::dial::names` are the same for a
  system's half.
- The usage guide's first program, `audio_effect_first`, takes a WAV file of yours. The
  one with two threads is `audio_effect_turn`.
- Experimental: an effect with knobs as one struct, `running` for one thread that plays and
  another that turns, and the bytes with which Windows describes a sound (decision 0254).
  With a usage guide (`USAGE.md`), a fuzz target and an example whose output is checked.
- `running` takes a sample beyond 64 (`loudest`), or one that is no number, as silence.
  Strength, on and off turn without memory for a new chain.
- `retired_knobs` in an effect whose knobs have become others: what is stored of the old
  ones is not read as the new ones. `host::dial` has the `place` of each knob.
  Usage guide unchanged: it is for who stores settings by place, and the guide stores them by
  name.
- Known hazards (README): What is stored counts the knobs; A refused effect stays refused;
  Nothing limits the output.
