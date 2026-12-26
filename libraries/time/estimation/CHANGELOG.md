# Changelog: estimation

Versions follow [decision
0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and
unlicensed (decision 0001).

## 0.1.0 (unreleased)

- The usage guide's first program, `estimation_first`, reads what your gauge showed from
  standard input, in place of readings that are written in it.
- `clock_filter`: the filter of one clock in units, from what is known of it beforehand.
  It leaves out what cannot be, and begins again when the clock was set (decision 0249).
  `plain_crystal`: a computer's crystal, for it.
- Hazard named in the README: "An error that all readings share is not seen".
- Usage guide unchanged: `fit_noise`'s comment says what its column scaling is for, now
  that `linalg::nnls` tests each column against its own norm.
- A usage guide, `USAGE.md`, and its examples: a tank's level, a clock followed over a
  network, appliances told apart on one meter, and what a filter gets wrong. They replace
  `clock_filter.cpp`.
- Hazards named in the README: "A gate needs a way out", "A NaN stays", "An `init`
  that is refused leaves a filter certain of its state".
- gpsdo-hat L4: `fit_noise` skips points whose AVAR or tau is not positive (a cornered
  hat's unresolved value) and is not ok with fewer than five left.

- Phase 13: `rls::set_theta`, an estimate known better from elsewhere (the covariance
  kept), for `servo::efc_model::set_gain`.
- Experimental: UD Kalman filter, Zucca-Tavella clock model with noise fitting and
  holdover variance, exact and weighted regression, RLS, alpha-beta-gamma filter
  (decision 0032, proposed).
- Phase 8: `rls` with a prior variance per parameter, capping each diagonal of the
  covariance (review NM-1).
