# Changelog: crypto

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Experimental, not reviewed for production use (decision 0045). New: SHA-256, SHA-384,
  SHA-512, HMAC and HKDF, the `hash` contract, constant-time `equal` and `wipe`.
- ChaCha20-Poly1305 (RFC 8439) and the `aead` contract.
- AES-128-GCM and AES-256-GCM: bitsliced portable AES and GHASH, AES-NI with PCLMULQDQ
  and ARMv8 AES with PMULL selected by a caller-supplied `cpu_features`.
