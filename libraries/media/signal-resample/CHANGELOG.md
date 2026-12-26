# Changelog

## Unreleased

- The example `resample_file` refuses to write over its input by way of its `.part` too,
  and a rate with something behind it (`48000x`).
- The usage guide begins with a WAV file that the reader names, written at another rate
  (`examples/resample_file.cpp`).
- `resampler` takes a row of its table as it is where a frame's place is that row's own, as
  every place is between two rates of which one is 2, 4 or 8 times the other: a third fewer
  instructions from 192,000 to 48,000.
  Usage guide unchanged: the same samples come out, and nothing that a caller writes differs.

## 0.1.0 — 2026-12-24

Experimental. The first version (decision 0247 items 21 and 22): `resampler`, a signal at
another sample rate block by block, for any two rates up to 256 apart, with one filter and
one table for all of them. Its hazards: a click swings before itself, a peak can come out
higher, 60 KB of table.
