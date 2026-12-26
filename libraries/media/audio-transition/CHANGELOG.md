# Changelog

## Unreleased

- The usage guide's first program, `change_first`, changes the sound of a WAV file of
  yours, in place of a tone that it makes.
- `switcher<Sections, Channels>`: play these filters now, with both effects inside; a wish
  during a change waits, and the last one wins (decision 0247 item 18). New filters run
  unheard until they have settled, which the switcher works out from them.
- `shape::equal_power` as a second argument of `processor`, and a third of `switcher`. The
  default stays linear, and a program that does not choose it computes nothing new.
- `describe(error)`: each error in words, for the person who runs the program.
- `USAGE.md`, the usage guide, with five examples whose output is tested; they replace the
  example that only called the API. The README has the common sections; its hazards are
  titled: a cold bank can be heard, two sounds out of step cancel, nothing limits the
  output.

## 0.1.0 — 2026-12-12

- Caller-backed two-bank structural transitions, explicit warmup, linear endpoint
  fades and bounded cancellation, preserving typed bank failure information.
