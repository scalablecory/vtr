# Changelog: x509-crypto

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased, phase 10)

- A usage guide (`USAGE.md`) and two examples whose output is tested.
- Fix: a certificate whose issuer's Ed25519 key has small order (32 zero bytes, for one) is
  refused; anybody could sign under such a key. `verify` is `[[nodiscard]]`.
- Experimental: the X.509 signature verifier on `vtr::crypto` (review P10C-6 of
  `plan/reviews/2026-12-11-p10-crypto-x509.md`): ECDSA P-256 and P-384 with either hash,
  Ed25519, RSA PKCS#1 v1.5 and PSS; `basic_verifier<Algorithms>` compiles in only the
  algorithms chosen. Known hazards: verification is variable time; high-s ECDSA and
  cofactorless Ed25519 are accepted.
