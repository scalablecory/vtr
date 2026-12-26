# Changelog

## Unreleased

- The guide's first program is a level meter for a recording of the reader's.
- `follower` in `follower.hpp`: a needle with its own times for up and down, a hold, blocks
  of several channels and a level in decibels (decision 0247 item 10). The hazard "the input
  is power" is now "two levels of one sound".
- `ahead` in `ahead.hpp`: the gain of a limiter, down before the peak arrives (item 26).
- `describe(error)`: each error in words, for the person who runs the program.
- `USAGE.md`, the usage guide, with four examples whose output is tested; they replace the
  example that only called the API. The README has the common sections; its hazards are
  titled: the input is power, a short time follows the wave, decibels and factors smooth
  differently.

## 0.1.0 — 2026-12-12

Experimental reusable component for caller-backed bass dynamics. No heap or I/O.
