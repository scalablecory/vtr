# x509-crypto

Status: experimental (0.1.0). Not reviewed for production use. Decisions 0045 and 0046.

Names: target `vtr::x509-crypto`, include `<vtr/x509-crypto/...>`, namespace
`vtr::x509_crypto`.

The X.509 signature verifier on `vtr::crypto`: x509 names no algorithm and checks
signatures through a caller's `signature_verifier` (decision 0045); this is that
verifier, mapping x509's `signature_algorithm` and `public_key_view` onto crypto's ECDSA,
Ed25519 and RSA verifiers. A separate library so x509 itself keeps no
crypto dependency. Header-only, portable, freestanding; no allocation, no exceptions.
[USAGE.md](USAGE.md) says for whom it is, and shows it in use.

`vtr/x509-crypto/verifier.hpp`:
- `basic_verifier<Algorithms>`: `bool verify(alg, key, message, signature) const`, a
  `x509::signature_verifier`. `Algorithms` is a mask of `algorithms::ecdsa_p256`,
  `ecdsa_p384`, `ed25519`, `rsa_pkcs1`, `rsa_pss` (`algorithms::all` by default); an
  algorithm left out is not compiled in and verifies nothing.
- `verifier`: `basic_verifier<algorithms::all>`.

The mapping:
- ecdsa-with-SHA256/384 under a P-256 or P-384 key: ECDSA on the key's curve over the
  signature algorithm's hash. When that is not the curve's own hash (a P-384 CA signing
  with SHA-256, a P-256 CA with SHA-384), the digest is verified with `verify_digest`
  (bits2int takes its leftmost bits). The signature is the DER Ecdsa-Sig-Value from the
  certificate, decoded strictly by crypto.
- Ed25519: pure Ed25519 over the TBSCertificate.
- sha256/384/512WithRSAEncryption: RSASSA-PKCS1-v1_5; RSASSA-PSS with SHA-256/384/512,
  MGF1 of the same hash, salt of the hash length (the only PSS parameters x509 parses as
  supported). The modulus and exponent come from x509 without leading zeros.
- Anything else, or a key that cannot make the algorithm (`x509::compatible`): false.

Examples: `examples/x509_crypto_first.cpp` (a chain validated with P-256 signatures, then
refused with one bit of the leaf changed), `examples/x509_crypto_document.cpp` (a text
that was signed with a certificate's key).

Untrusted input: keys and signatures from a peer's certificates, fuzzed by `x509_crypto_verify_fuzz`
Footprint gate: `x509-crypto_footprint`, `x509_crypto_footprint_p256`
Compliance matrices (`research/protocols/compliance/`): `rfc5280.md`.

## Ownership, cancellation, allocation

Stateless: a verifier is an empty object; `verify` reads the views it is given for the
call and keeps nothing. No allocation, no coroutines, nothing blocks.

## Limits and frames

Those of x509 (what parses as a supported key and algorithm) and crypto (RSA 2048 to 4096
bits; ECDSA signatures in short-form DER). `verify` runs on the caller's stack: the RSA
paths hold two 512-byte buffers and the Montgomery state, the deepest of the paths.

## Known hazards

- Not independently reviewed: no production claim (decision 0045).
- **Verification is variable time** (the inputs are public); it is not a constant-time
  operation and must not be given secrets.
- ECDSA accepts high s and Ed25519 is cofactorless, as crypto documents; a certificate
  signature that another validator refuses for malleability can verify here.

## Not supported

Algorithms outside decision 0045's set (SHA-1, P-521, DSA, RSASSA-PSS with other salt
lengths or MGF hashes): x509 parses them as `unsupported`, and this verifier refuses them.

## Verification

- `x509_crypto_test`, over x509's generated certificates (`tools/x509-certs/generate.py`):
  every algorithm of the profile verifies (14 issuer and subject pairs: ECDSA P-256 and
  P-384, each with the other curve's hash, RSA PKCS#1 v1.5 and PSS with each hash,
  Ed25519, an RSA key under an ECDSA CA); another key, a changed byte at the start, middle
  and end of the TBSCertificate or of the signature, a truncated or extended signature,
  and every other signature algorithm against each pair are refused; a P-256-only verifier
  accepts only the P-256 pairs; no chain ends at an anchor whose Ed25519 key is zeros.
  Every answer over the pairs is cross-checked with OpenSSL's libcrypto when it is found
  (OpenSSL in tests only, decision 0045).
- x509's own tests use this verifier for every real signature (`x509_path_test`,
  `x509_limbo_test`: the x509-limbo cases), each call cross-checked with OpenSSL.
- `x509_crypto_verify_fuzz`: certificate pairs, every algorithm against the issuer's key;
  seeds are pairs of the generated certificates.
- `x509_crypto_dropped_*`: a dropped answer of `verify`, or of x509's `verify_chain`,
  `match_host` and `check_name_constraints`, draws a warning. Mutations:
  `tests/mutations.json`.
- `x509_crypto_footprint_p256`: the example, built for P-256 only, links no RSA, Ed25519
  or P-384 code.

## Benchmarks

`x509_crypto_bench`: validating the example chain (two P-256 signatures, parsing and the
path checks), 1.50 ms, and one P-256 certificate signature, 0.75 ms. The machine, its load
and x509's own part are in x509's README, "Benchmarks".
