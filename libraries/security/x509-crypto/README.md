# x509-crypto

Status: experimental (0.1.0). Not reviewed for production use. Decisions 0045, 0046 and
0242.

Names: target `vtr::x509-crypto`, include `<vtr/x509-crypto/...>`, namespace
`vtr::x509_crypto`.

What `x509` and `crypto` do together: whether certificates are good for a host, whether a
certificate's key signed a text, and a certificate that a device makes for itself. A
separate library so x509 itself names no algorithm and keeps no crypto dependency
(decision 0045). Header-only, portable, freestanding; no allocation.
[USAGE.md](USAGE.md) says for whom it is, and shows it in use.

- `vtr/x509-crypto/chain.hpp`: `verify_chain_for<Algorithms>(host, sent, trusted, now)`,
  one call around x509's `verify_chain`. Its `chain_error` is x509's error and the number
  of the certificate that it is about. `now` is a `std::chrono` time of the system's clock
  in whole seconds or longer units (`judged_at`); another does not compile. An image, which
  has no such clock, says `judged_at::seconds_since_1970(count)`.
- `vtr/x509-crypto/signed_by.hpp`: `signed_by(certificate, text, signature)`, with a
  `signature_refusal` and its sentence.
- `vtr/x509-crypto/own_certificate.hpp`: `own_certificate(name, key, chance)`, x509's
  `issue` with a P-256 key, and `fingerprint(der)`, SHA-256 as browsers write it.
- `vtr/x509-crypto/server_credentials.hpp`: `server_credentials`, the certificates and the
  key of a server from the two files that an authority's client writes, and whether they
  belong together; a `credentials_error` has the line and a sentence.
- `vtr/x509-crypto/verifier.hpp`: `basic_verifier<Algorithms>`: `bool verify(alg, key,
  message, signature) const`, a `x509::signature_verifier`, for whoever calls
  `verify_chain`; `verifier` has all algorithms.

`Algorithms` is a mask of `algorithms::ecdsa_p256`, `ecdsa_p384`, `ed25519`, `rsa_pkcs1`,
`rsa_pss` (`algorithms::all` by default); an algorithm left out is not compiled in and
verifies nothing.

The mapping of `verifier`:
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

`signed_by` has one algorithm for each kind of key: ECDSA with SHA-256 for P-256 and with
SHA-384 for P-384, Ed25519, and RSA PKCS #1 v1.5 with SHA-256. A certificate that lists
uses of its key must have digitalSignature or nonRepudiation among them, and one that
lists purposes document signing (RFC 9336) or any; both lists count (RFC 5280 4.2.1.12).

Examples: `examples/x509_crypto_server.cpp` (a server's certificates against the system's
list), `examples/x509_crypto_first.cpp` (a chain validated with P-256 signatures only,
then refused with one bit of the leaf changed), `examples/x509_crypto_document.cpp` (a
text that was signed with a certificate's key).

Untrusted input: keys and signatures from a peer's certificates, fuzzed by `x509_crypto_verify_fuzz`
Footprint gate: `x509-crypto_footprint`, `x509_crypto_footprint_p256`
Compliance matrices (`research/protocols/compliance/`): `rfc5280.md`.

## Files

- `include/vtr/x509-crypto/chain.hpp`: `verify_chain_for`, `chain_error`, `judged_at`.
- `include/vtr/x509-crypto/signed_by.hpp`: `signed_by`, `signature_refusal`.
- `include/vtr/x509-crypto/own_certificate.hpp`: `own_certificate`, `fingerprint`.
- `include/vtr/x509-crypto/server_credentials.hpp`: `server_credentials`,
  `credentials_error`, `credentials_refusal`.
- `include/vtr/x509-crypto/verifier.hpp`: `basic_verifier`, `verifier`, `algorithms`.

## Ownership, cancellation, allocation

No allocation, no coroutines, nothing blocks. The functions read the views they are given
for the call and keep nothing. An `own_certificate` holds its DER bytes inside the object,
and `der()` looks into it; a `fingerprint` holds its text. A `server_credentials` holds
the certificates (up to eight, 12 KiB together, which it always takes) and the key, which
it wipes when it goes; it does not move, since its views look into it.

### Errors

- `verify_chain_for`, `signed_by` and `server_credentials::read` return an
  `std::expected`, since what they judge comes from somebody else. They throw nothing.
  After an error `server_credentials` holds nothing.
- `own_certificate` throws, and there is then no certificate: `vtr::invalid_argument` for
  a name that is no host name or has more than 64 characters, `vtr::io_failure`
  (`crypto::error::entropy_failure`) when the source of chance cannot deliver, for the
  serial number or for the signature.
- A source that says that it is predictable does not compile (decision 0242 item 7).

## Limits and frames

Those of x509 (what parses as a supported key and algorithm) and crypto (RSA 2048 to 4096
bits; ECDSA signatures in short-form DER). `verify_chain_for` takes up to eight
certificates; `x509::verify_chain<N>` takes more. `verify` runs on the caller's stack: the
RSA paths hold two 512-byte buffers and the Montgomery state, the deepest of the paths.

## Known hazards

- Not independently reviewed: no production claim (decision 0045).
- **A good chain is no proof of who sent it.** `verify_chain_for` judges certificates,
  which anybody can copy. That the sender holds the key takes a signature over something
  fresh, which TLS asks for. It does not ask whether a certificate was withdrawn, either.
- **`signed_by` does not judge the certificate.** Whose it is, its dates, who signed it
  and whether it was withdrawn are the caller's to know.
- **Verification is variable time** (the inputs are public); it is not a constant-time
  operation and must not be given secrets.
- ECDSA accepts high s and Ed25519 is cofactorless, as crypto documents; a certificate
  signature that another validator refuses for malleability can verify here.

## Not supported

Algorithms outside decision 0045's set (SHA-1, P-521, DSA, RSASSA-PSS with other salt
lengths or MGF hashes): x509 parses them as `unsupported`, and this verifier refuses them.
A text signed with another algorithm than its key's one (RSASSA-PSS, SHA-512): `signed_by`
says `not_signed`, and `verifier::verify` takes the algorithm. An `own_certificate` for an
address, or for several names: `x509::issue`. A server's key that is not on P-256:
`server_credentials` refuses it, and says so.

## Verification

- `x509_crypto_test`, over x509's generated certificates (`tools/x509-certs/generate.py`):
  each of 14 issuer and subject pairs verifies with its algorithm and no other; another
  key, a changed byte of text or signature, a cut or longer signature are refused.
  OpenSSL's libcrypto is asked the same where it is found (in tests only, decision 0045).
- `x509_crypto_calls_test` (18 cases): `verify_chain_for` over names, times and chains
  with the number in each refusal, with a list whose system distrusts one, and with an
  authority that has a date; `signed_by`
  over a bill that OpenSSL signed with a key of each kind, and certificates for ten
  combinations of uses and purposes (`tools/x509-certs/documents.py`); `own_certificate`
  and `fingerprint` against OpenSSL's.
- `x509_crypto_server_credentials_test` (8 cases): pairs that belong together, and each
  way in which two files do not; the last second; and that nothing of the key stays.
- x509's own tests use this verifier for every real signature (`x509_path_test`,
  `x509_limbo_test`), and `x509_crypto_verify_fuzz` fuzzes pairs of certificates.
- `x509_crypto_dropped_*`: a dropped answer draws a warning. `x509_crypto_refused_*`: a
  predictable source and a time in fractions of a second do not compile. Mutations:
  `tests/mutations.json`.
- `x509_crypto_footprint_p256`: P-256 only links no RSA, Ed25519 or P-384 code.

## Benchmarks

`x509_crypto_bench`: validating the example chain (two P-256 signatures, parsing and the
path checks), 1.50 ms, and one P-256 certificate signature, 0.75 ms. The machine, its load
and x509's own part are in x509's README, "Benchmarks".
