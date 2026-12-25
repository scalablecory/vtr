# Changelog

## 0.1.0 — 2026-12-24

Experimental. The first version (decision 0247 items 21 and 22): `resampler`, a signal at
another sample rate block by block, for any two rates up to 256 apart, with one filter and
one table for all of them. Its hazards: a click swings before itself, a peak can come out
higher, 60 KB of table.
