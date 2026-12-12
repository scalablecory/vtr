# Changelog: x509

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Review fixes (`plan/reviews/2026-12-11-p10-crypto-x509.md`): excluded directoryName
  constraints no longer fail open; directory names compare per RFC 5280 7.1 (RFC 4518
  preparation for ASCII values, failing closed otherwise; decision 0046 amended, P10C-2).
  keyUsage with trailing zero bits is refused as non-DER (P10C-4); pathLenConstraint
  without cA is refused (P10C-5). Signatures in the tests are checked by vtr::crypto
  through the new `x509-crypto` verifier, cross-checked with OpenSSL (P10C-6).
  `reference_identity` copies the host name instead of viewing the caller's string
  (P10C-10). `verify_options::max_name_comparisons` bounds the name-constraint work
  (P10C-11). A self-issued leaf under name constraints is tested (P10C-13).

- Experimental, not reviewed for production use (decision 0045). New: a strict DER reader,
  X.509 v3 certificate parsing (RFC 5280 profile of decision 0046), path validation to
  caller-supplied trust anchors with signatures through a caller's verifier, name
  constraints, and server identity checks (RFC 9525). Validated with generated
  certificates, OpenSSL-verified signatures and the x509-limbo suite.
