# Changelog: x509-crypto

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased, phase 10)

- New: `server_credentials` (`server_credentials.hpp`), a server's certificates and key
  from its two PEM files, refused with a line and a sentence when they do not belong
  together, are of a kind that TLS cannot serve with, or have ended. Its `order()` says
  whether each certificate signed the one before it.
Usage guide unchanged but for a line: a program has it through `web::from_files`, which
`web-server`'s guide shows.
- The example `x509_crypto_document` says that it cannot read a directory, and fails when
  its answer cannot be written.
- New (decision 0242): `verify_chain_for` (`chain.hpp`), whether certificates are good for a
  host now, and which one is not; `signed_by` (`signed_by.hpp`), whether a certificate's
  key signed a text, with one algorithm for each kind of key and a look at what the
  certificate allows; `own_certificate` and `fingerprint` (`own_certificate.hpp`), a
  device's certificate in one call.
- New: `verify_chain_for` takes a whole `certificate_list`, and then also refuses what the
  system that it came from distrusts (`error::distrusted`), and heeds the date that an
  authority has.
- A usage guide (`USAGE.md`) and three examples whose output is tested.
- Fix: a certificate whose issuer's Ed25519 key has small order (32 zero bytes, for one) is
  refused; anybody could sign under such a key. `verify` is `[[nodiscard]]`.
- Experimental: the X.509 signature verifier on `vtr::crypto` (review P10C-6 of
  `plan/reviews/2026-12-11-p10-crypto-x509.md`): ECDSA P-256 and P-384 with either hash,
  Ed25519, RSA PKCS#1 v1.5 and PSS; `basic_verifier<Algorithms>` compiles in only the
  algorithms chosen. Known hazards: verification is variable time; high-s ECDSA and
  cofactorless Ed25519 are accepted.
