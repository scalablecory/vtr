# Changelog

## Unreleased

- The example `sample_louder` writes every whole sample when the sound ends inside one; it
  dropped the last block. It and `sample_pipe` say what they could not read or write, and
  `sample_louder` leaves the bytes of a Windows pipe as they are.
- `decoder`, for bytes that are cut anywhere; `dither`, and `encode` with it, which refuses
  no sample; `name(format)`; `sound`, `form`, `layout`, `mono` and `stereo`; the units
  `hertz`, `decibels`, `lufs` and `duration` with their literals (decision 0247 items 3, 4
  and 7). A new hazard: the noise of `dither` is no secret.
- `describe(error)`: why a block was refused, for the person who runs the program.
- `USAGE.md`, the usage guide, with five examples whose output is tested; they replace the
  example that only called the API. The README has the common sections; its hazards are
  titled: fewer bits without dither, hard clipping distorts, `float` holds 24 bits. "Not
  supported" names a sample that is split between two calls.

## 0.1.0 — 2026-12-11

Experimental independently packaged audio-sample component for the WAV/SmartVektor
composition. Caller-owned storage; verification and limits in README.
