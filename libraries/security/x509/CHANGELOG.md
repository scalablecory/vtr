# Changelog: x509

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Experimental, not reviewed for production use (decision 0045). New: a strict DER reader,
  X.509 v3 certificate parsing (RFC 5280 profile of decision 0046), path validation to
  caller-supplied trust anchors with signatures through a caller's verifier, name
  constraints, and server identity checks (RFC 9525). Validated with generated
  certificates, OpenSSL-verified signatures and the x509-limbo suite.
