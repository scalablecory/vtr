# Changelog

## Unreleased

- The filters by name, in `named.hpp`: `low_pass`, `high_pass`, `band_pass`, `notch`,
  `low_shelf`, `high_shelf`, `peaking` with named fields, and the Butterworth ones of
  orders 2 to 16. `bilinear` takes a pitch to `keep`. `response_db` says what sections do to
  a pitch (decision 0247 item 8). A new hazard: near half the rate, curves are narrower.
- `describe(error)`: each error in words, for the person who runs the program.
- `USAGE.md`, the usage guide, with five examples whose output is tested; they replace the
  example that only called the API. The README has the common sections; its hazards are
  titled: `bilinear` bends frequencies, a boost needs headroom, a band that moves is
  another matter. "Not supported" names the shapes that have no function, and the
  response.

## 0.1.0 — 2026-12-11

Experimental independently packaged filter-design component for the WAV/SmartVektor
composition. Caller-owned storage; verification and limits in README.
