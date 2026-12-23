# Changelog: crypto

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- AES-GCM with the CPU's instructions: from 128 octets on, GHASH adds the products of four
  blocks with H^4 to H and reduces once, in vector registers, on x86-64 and AArch64; on
  x86-64 the cipher runs eight blocks side by side (four before). The accelerated paths no
  longer copy the round keys to the stack, where the copies were not wiped.

- Review fixes (`plan/reviews/2026-12-11-p10-crypto-x509.md`): a moved-from
  `hmac_drbg` refuses to generate and to reseed (it emitted HMAC_DRBG from K = V = 0,
  P10C-1); `rsa_pss::verify_digest` bounds the salt length before the length sum, which
  wrapped and read past the message for a salt near SIZE_MAX (P10C-3); a target that
  guarantees AES-NI and PCLMULQDQ (or ARMv8 AES) compiles no portable AES or GHASH and
  its keys hold no bitsliced round keys (P10C-8); the constant-time check also runs at
  -O2, -Os and with 32-bit limbs (P10C-7; `VTR_CRYPTO_LIMB32`); the AEADs document the
  nonce-reuse rule (P10C-9); tests for the DRBG interval clamp and the PSS length guard
  (P10C-14).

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
