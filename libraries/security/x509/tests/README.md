# x509 tests

The evidence behind the Verification summary in `../README.md`. The reader's and the
parser's mutations run so far are summarized under "Mutations not in mutations.json"
below: no spec of them is in the tree. Those of the writer, `issue`, PEM and the
certificate that an error is about are in `mutations.json`.

## x509_der_writer_test

Each element type's encoding byte for byte; lengths at 0, 127, 128, 255, 256, 65535 and
65536, written at once and backpatched by close (the content moved right); nesting; INTEGER
minimality (leading zeros, a set top bit, zero, 2^64 - 1); the time forms at 1949, 1950,
2049, 2050, 2400-02-29, 9999 and years 0 and 1, each read back to the same second, and
`invalid_argument` past them; `out_of_space` for each kind of write one octet short, and
what a writer holds after it.

## x509_issue_test

An issued leaf parsed field by field (version, serial with its top bit cleared, issuer
and subject, validity, key, the five extensions and their criticality, the SAN names in
order, the signature); host-name and address matches; a leaf signed with a generated
P-256 key verifying under its own key through `x509_crypto::verifier`, cross-checked with
OpenSSL, and failing on a changed TBS byte; no subjectAltName without names; each refusal
(`invalid_argument`), a signer that says no among them; `out_of_space` for every buffer
shorter than the certificate; and `leaf_bound` at most 8 octets over the largest profiles
of each shape.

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
algorithms, a self-signed trusted leaf, unparsable intermediates, a `const` verifier, the
four search bounds, the identity, a name constraints matrix (40 pairs: directory names
across string types, case, spaces, BMPString, a non-ASCII value failing closed,
domainComponent; a self-issued leaf still constrained), constraints over intermediates, and
which certificate each kind of error is about.

OpenSSL is used in tests only, as the cross-check (decision 0045): `tests/support.hpp`
declares the OpenSSL 3 functions it calls, so the test links libcrypto without its
headers; every vtr::crypto answer is compared with OpenSSL's and a disagreement fails the
case. Without the library there is no cross-check, and nothing is skipped.

## x509_limbo_test

The x509-limbo suite (github.com/C2SP/x509-limbo at commit
068418658109075319b041766881190bc9e0c813), trimmed by `tools/x509-certs/limbo.py` to every
case but the BetterTLS name-constraint suite, of which one case in 32 is kept (300 of
9,572; the trimmed suite, `tests/limbo/limbo.txt`, is derived from x509-limbo under the
Apache License 2.0, whose text is `tests/limbo/LICENSE`): 535 cases, of which 475 pass, 0
fail and 60 are skipped, each with its reason printed per case id in the test log:
revocation (22), client validation with email identities (10), the subject common name not
read (9, CABF 7.1.4.3), ML-DSA (6), certificate policies (1), and 12 where this profile
decides otherwise (decision 0046; four of them are one side of a pair limbo marks as
conflicting). A case without a validation time is checked at the suite's commit date.

In the 9 and the 12 the suite refuses a chain that this library accepts. The 12:

- a wildcard over a public suffix (`*.co.uk`): there is no public suffix list;
- a server certificate that is marked as an authority's (two cases), that has no
  extKeyUsage, a critical one, or `anyExtendedKeyUsage` beside the purpose;
- a critical subjectAltName beside a subject;
- a nameConstraints that is not critical: it is applied, not refused;
- a trust anchor with an extKeyUsage, or whose key identifiers are missing, do not match,
  or name an issuer and serial: an anchor is trusted as configured.

## Other implementations' tests

`research/protocols/compliance/surveys/x509.md`: the behaviours BoringSSL, rustls-webpki,
OpenSSL, s2n-tls and Go test, 144 rows, each covered by a test of ours (named
"(survey N)" where it was added for the survey) or out of scope by decision.

## x509_pem_test, x509_pem_fuzz

The test certificates written as PEM: one and a chain; LF, CRLF and CR, indented lines, no
end of the last line; text and blocks of other kinds in between. What stands in place of a
certificate: nothing, a key, a locked key, a request, another block, DER, UTF-16. Half a
block, a wrong character at its line, surplus and missing pads, bits after the last byte,
version 1, both limits at the value and one over, a system's list with damaged entries, and
views that stay good through a move and through growth.

The fuzz target reads its input as a text, strictly and as a system's list, compares the
two, and then writes the same input as PEM with a line length and line end of its choice:
what the parser takes must come back byte for byte. Seeds in `fuzz/corpus/pem/`.
`read_pem_chain` reads by the same code: its cases are the room, exact and one byte or one
certificate too small, and one text of each kind of refusal.

## x509_private_key_test, x509_private_key_fuzz

Keys of counted bytes, written with the DER writer in both forms: with and without the
public key, the curve named outside, inside, twice and nowhere. What a person gives in a
key's place: nothing, a certificate, a public key, a locked key in both forms, RSA by its
label and by its algorithm (longer than what is kept, and shorter), other curves and
kinds, half a key, damaged lines. Every key cut short at every byte. A key that was read,
and one that was refused, is searched for on the stack that the call ran on.

The fuzz target reads its input as a key and as a chain, and compares the chain with
`read_pem`'s; then it writes the input as a key's PEM: what is read must be 32 of its
bytes. Seeds in `fuzz/corpus/private_key/`.

## x509_write_fuzz

Fuzz bytes become a leaf profile (a common name, an LDH host name or raw bytes, up to
eight addresses, the serial, key identifier, point, signature bytes and two times from
year 0 to 9999), written by `issue` into a buffer of exactly `leaf_bound`'s size or a
shorter one, then parsed: every field must equal the profile's. `invalid_argument` must
come exactly for the profiles the fuzz target independently judges invalid, and
`out_of_space` only for a shorter buffer. Seeds in `fuzz/corpus/write/`.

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
