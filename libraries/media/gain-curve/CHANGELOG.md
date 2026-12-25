# Changelog

## Unreleased

- `leveler` in `leveler.hpp`: the factor for any level, silence included, with a make-up
  gain (decision 0247 item 11). A new hazard: make-up gain raises the noise too.
- `describe(error)`: each error in words, for the person who runs the program.
- `USAGE.md`, the usage guide, with four examples whose output is tested; they replace the
  example that only called the API. The README has the common sections; its hazards are
  titled: a gain that changes distorts, a cut can be total.

## 0.1.0 — 2026-12-12

- Add immutable `prepared_compression` for validation/constant work at setup;
  retain the checked one-call transfer API and independent reference tests.

Experimental reusable component for caller-backed bass dynamics. No heap or I/O.
