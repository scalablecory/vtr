# Changelog

## Unreleased

- New: `replaces(path, from)` (`file.hpp`): whether a file saved to `path` takes the place
  of the file `from`, by any name or as the `.part` that is written first. A program that
  loads a sound and saves it asks this; without it, `take.wav.part` saved as `take.wav` was
  gone afterwards.
  Usage guide unchanged: its programs do not save what they read by a name that is given.
- `wav_meter` says when its numbers did not reach their file, and ends with 1.
- A sound to a file and back in one call: `load`, `save`, `open` and `create` in
  `file.hpp`; `from_bytes` and `to_bytes` for a file in memory; `input` and `output` over a
  source or a sink of the program's, without the heap (decision 0247 item 6). `problem` says
  why something was not read or written. New hazards: saving over a song loses its title, a
  recording that was stopped is `.part`.
- `load(path, {.rate = 48000})`: the sound at the rate that the program has (item 27).
- `reader` takes two kinds of file that it refused: a length of 0xFFFFFFFF, which is read to
  the end of the bytes (`open_ended` tells), and a last pad byte that is missing.
- The examples use the new calls. The component depends on `audio-sample`.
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
