# Changelog: robust

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- A usage guide, `USAGE.md`, and its examples: a sensor's wrong readings, a small step
  found, the slowest hundredth, what refuses too much, and how often. They replace
  `screen_samples.cpp`.
- Hazards named in the README: "A window of accepted samples only never follows a real
  change", "A NaN stays".
- Experimental: exact and weighted moments, rolling median / MAD / Hampel, P-squared
  quantiles, CUSUM, NIS consistency tests (decision 0032, proposed).
- Phase 8: `hampel::outlier` computes the candidate's distance exactly; an extreme
  candidate overflowed int64 and could be called an inlier (review NM-2).
