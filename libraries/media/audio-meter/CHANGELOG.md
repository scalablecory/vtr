# Changelog

## Unreleased

- The usage guide begins with a WAV file that the reader names
  (`examples/meter_file.cpp`); the sound made by a formula is under "Testing your
  program".
- `loudness`: ITU-R BS.1770-6 in LUFS while a sound plays, at 8 to 192 kHz, with
  `surround_5_1` and `surround_7_1` for more channels than two. Its low-pass above 48 kHz
  works on several samples at once and leaves out the taps that are 0.
  Usage guide unchanged: the low-pass and `true_peak` are faster, and nothing that a caller
  writes or reads is different.
- `true_peak`: the peak between the samples, and `frame_peak`, the same for each frame. Its
  sums are made for several samples at once.
- `meter<N>`: the measurements of `processor` in an object that holds its memory and takes
  whole blocks; `reading` has `peak_db()` and `rms_db()`, which end at -120.
- `error` is in `error.hpp`, which `meter.hpp` includes, has four more values and an error
  domain, and takes one byte.
- The hazard "a peak between samples is missed" is now "a sample peak is not the highest
  place", since `true_peak` finds it.
- `describe(error)`: each error in words, for the person who runs the program.
- `USAGE.md`, the usage guide, with six examples whose output is tested; they replace the
  example that only called the API. The README has the common sections, and its hazards are
  titled: RMS is not loudness, a forged state can pass.

## 0.1.0 — 2026-12-12

- Caller-backed float32 streaming sample peak, DC, RMS and exact sample/over-unity
  counts; compensated double sums and atomic nonsticky frame rejection.
