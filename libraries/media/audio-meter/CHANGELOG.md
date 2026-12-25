# Changelog

## Unreleased

- `describe(error)`: each error in words, for the person who runs the program.
- `USAGE.md`, the usage guide, with five examples whose output is tested; they replace the
  example that only called the API. The README has the common sections; its hazards are
  titled: a peak between samples is missed, RMS is not loudness, a forged state can pass.

## 0.1.0 — 2026-12-12

- Caller-backed float32 streaming sample peak, DC, RMS and exact sample/over-unity
  counts; compensated double sums and atomic nonsticky frame rejection.
