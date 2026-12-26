# Changelog

## Unreleased

- The example `band_first` refuses to write over its input by way of its `.part` too, and
  a note that is no whole number (`73,5`).
- The guide's first program holds back a note of the reader's own recording. The steady
  tone that it had is `examples/band_steady.cpp`, under "Testing your program".
- `describe(error)`: each error in words, for the person who runs the program.
- `workspace<Channels, Groups>`: the storage of a band in one object (decision 0247 item
  19). `bind` takes it as it takes a `workspace_view`.
- `config::bass_notes` and `config::hiss`: settings to begin with, by what is to be caught.
- `USAGE.md`, the usage guide, with six examples whose output is tested; they replace the
  example that only called the API. The README has the common sections; its hazards are
  titled: a gain that moves distorts, a peak passes first, freezing has a price, `reset`
  can click.

## 0.1.0 — 2026-12-12

- Default zero-amount tracking keeps filter/detector histories warm with exact
  dry output; explicit freeze remains available. Add readiness, rate/effective
  configuration equivalence and rights-aware storage queries for transitions.

- API-reviewed follow-through: split control/preparation/workspace/processor
  headers, named workspace binding, separate cold link geometry and noncopyable
  processors. Experimental bind callers must migrate to the new typed views.
- Independent sustain/relief timing and finite live amount/punch target ramps;
  reset restores initial current/target controls. No allocation or lookahead.

Experimental reusable component for caller-backed bass dynamics. No heap or I/O.
