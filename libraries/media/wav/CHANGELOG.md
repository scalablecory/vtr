# Changelog

## Unreleased

- `describe(error)`: what is wrong with a file, for the person who runs the program. It is
  in `error.hpp` with `error`, which `wav.hpp` includes.
- `USAGE.md`, the usage guide, with four examples whose output is tested; they replace
  the example that only called the API. The README has the common sections; its hazards
  are titled: the payload is the caller's, the writer needs the frame count first, an odd
  payload needs a pad byte. "Not supported" names two kinds of file that other programs
  accept. A fifth example draws the guide's picture, the sound of the first program.

## 0.1.0 — 2026-12-11

Experimental independently packaged wav component for the WAV/SmartVektor composition.
Caller-owned storage; verification and limits in README.
