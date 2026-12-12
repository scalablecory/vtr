# Changelog: estimation

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Phase 13: `rls::set_theta`, an estimate known better from elsewhere (the covariance
  kept), for `servo::efc_model::set_gain`.
- Experimental: UD Kalman filter, Zucca-Tavella clock model with noise fitting and
  holdover variance, exact and weighted regression, RLS, alpha-beta-gamma filter
  (decision 0032, proposed).
- Phase 8: `rls` with a prior variance per parameter, capping each diagonal of the
  covariance (review NM-1).
