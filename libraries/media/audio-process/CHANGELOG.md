# Changelog

## Unreleased

- The examples that write a sound say why, when it cannot be written.
- `workspace<Sections, Channels>`: the states and the scratch in one object (decision 0247
  item 19). `bind` takes it as it takes a `workspace_view`.
- `describe(error)`: each error in words, for the person who runs the program.
- `USAGE.md`, the usage guide, with five examples whose output is tested; they replace the
  example that only called the API. The README has the common sections; its hazards are
  titled: a louder sound can exceed full scale, `bind` starts from silence, settings do
  not move.
- Breaking: the compatibility layer for earlier shapes of this unreleased library is
  gone. `bind` takes the storage as a `workspace_view` only (the positional
  states-and-scratch overload is removed); `progress` is `basic_progress<>` with no
  specialization (it is no longer a four-element aggregate); the `overlap` helper and
  the `audio_process::memory_overlaps` alias are removed (use `vtr::memory_overlaps`);
  `serial_stage` children implement `conflict_with` (the `conflicts` plus
  `conflict_fault` alternative is removed). The test's layout assertion now states the
  pay-for-use rule (the stage-free cascade holds no stage fields) instead of a
  pre-detail layout.

## 0.1.0 — 2026-12-11

- Select optional double output without changing default float layout/signature;
  add passive recursive readiness/equivalence and rights-aware cross-bank conflicts.

- Add named workspace binding, fixed-length serial wet stages and optional typed
  bind/progress detail for selected stages. Preserve the default/untyped API and
  empty-stage footprint. Access-aware conflicts are checked before stage reset.

Experimental independently packaged audio-process component for the WAV/SmartVektor
composition. Caller-owned storage; verification and limits in README.
