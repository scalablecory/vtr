# Changelog: crypto

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Experimental, not reviewed for production use (decision 0045). New: SHA-256, SHA-384,
  SHA-512, HMAC and HKDF, the `hash` contract, constant-time `equal` and `wipe`.
- ChaCha20-Poly1305 (RFC 8439) and the `aead` contract.
- AES-128-GCM and AES-256-GCM: bitsliced portable AES and GHASH, AES-NI with PCLMULQDQ
  and ARMv8 AES with PMULL selected by a caller-supplied `cpu_features`.
- Public-key cryptography on one constant-time multiprecision core (64- or 32-bit limbs):
  X25519, ECDH on P-256 and P-384, ECDSA P-256/SHA-256 and P-384/SHA-384 with hedged
  RFC 6979 nonces, Ed25519, RSA PKCS#1 v1.5 and PSS verification; the `key_exchange`,
  `verifier` and `signer` contracts, `secret<N>` and `error`.
- HMAC_DRBG with SHA-256 (SP 800-90A), seeded from a `random::entropy_source`; the
  library now depends on `random`.
