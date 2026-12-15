# x509 tests

The evidence behind the Verification summary in `../README.md`. The mutations run so far
are summarized under "Mutations not in mutations.json" below: no spec of them is in the
tree.

## x509_der_test

Lengths (short, long, non-minimal, indefinite, oversized, truncated), tags (high-tag-
number form, wrong tag, constructed primitives), INTEGER minimality and range, BOOLEAN,
NULL, OID minimality and termination, BIT STRING unused bits, UTCTime and GeneralizedTime
(the 2050 rule, Z only, no fractions, leap years, every field's range).

## x509_certificate_test

The generated certificates (`tests/certs`, from `tools/x509-certs/generate.py`): each
profile rule's accepted and refused side, every truncation of a certificate, trailing
data, each limit at its value and one over, the algorithm set and the unsupported ones,
the alert map.

## x509_hostname_test

DNS name syntax, wildcard placement, matching (case, one label, two-label minimum), IPv4
and IPv6 literal parsing, reference identities, SAN-only matching.

## x509_path_test

Real signatures through `x509_crypto::verifier` on vtr::crypto (ECDSA P-256 and P-384,
RSA PKCS#1 v1.5 and PSS with each hash, Ed25519), each call cross-checked with OpenSSL's
libcrypto, and an accept-all verifier for the path logic: unordered chains with extras,
unknown issuers, validity of each certificate at both boundaries, backtracking past
failed candidates, basicConstraints, keyUsage and extKeyUsage of issuers and leaf, key
identifiers, pathLenConstraint and self-issued certificates, v1 anchors, unsupported
algorithms, a self-signed trusted leaf, unparsable intermediates, the four search bounds,
the identity, a name constraints matrix (40 pairs: directory names across string types,
case, spaces, BMPString, a non-ASCII value failing closed, domainComponent; a self-issued
leaf still constrained) and constraints over intermediates.

OpenSSL is used in tests only, as the cross-check (decision 0045): `tests/support.hpp`
declares the OpenSSL 3 functions it calls, so the test links libcrypto without its
headers; every vtr::crypto answer is compared with OpenSSL's and a disagreement fails the
case. Without the library there is no cross-check, and nothing is skipped.

## x509_limbo_test

The x509-limbo suite (github.com/C2SP/x509-limbo at commit
068418658109075319b041766881190bc9e0c813), trimmed by `tools/x509-certs/limbo.py` to every
case but the BetterTLS name-constraint suite, of which one case in 32 is kept (300 of
9,572; the trimmed suite, `tests/limbo/limbo.txt`, is derived from x509-limbo under the
Apache License 2.0, whose text is `tests/limbo/LICENSE`): 535 cases, of which 475 pass, 0 fail and 60 are skipped, each with its reason
printed per case id in the test log: revocation (22), client validation with email
identities (10), the subject common name not read (9, CABF 7.1.4.3), ML-DSA (6),
certificate policies (1), and 12 where this profile decides otherwise (decision 0046;
four of them are one side of a pair limbo marks as conflicting). A case without a
validation time is checked at the suite's commit date.

## Other implementations' tests

`research/protocols/compliance/surveys/x509.md`: the behaviours BoringSSL, rustls-webpki,
OpenSSL, s2n-tls and Go test, 144 rows, each covered by a test of ours (named
"(survey N)" where it was added for the survey) or out of scope by decision.

## x509_parse_fuzz, x509_path_fuzz

Seed corpora of real certificates and chains (`tools/x509-certs/corpus.py`), with the
survey's malformed names, extensions and algorithm parameters among the parse seeds.

## Mutations not in mutations.json

Run with `tools/mutate.py` and recorded only as counts; they need rewriting as
`mutations.json` entries before they can be rerun.

- 114 mutations, one per rule (each DER check, each profile rule, each path check, the
  host-name and constraint matching, the search order and bounds), all killed by a named
  test. The tests that let three survive at first were strengthened (wrong-length IP
  constraint, mixed-case constraint, a self-issued intermediate under
  `max_intermediates`).
- 28 of the survey's tests, one per gap's behaviour, all killed by the "(survey N)" test
  named for it. Survey 81's off-curve check lives in vtr::crypto: removing it is killed
  by crypto's point-decoding test, while x509-crypto's test still refuses the off-curve
  key (its signature cannot verify), so that test shows the consequence, not the check.
