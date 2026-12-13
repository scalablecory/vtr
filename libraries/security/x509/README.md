# x509

Status: experimental (0.1.0). Not reviewed for production use. Decisions 0045 and 0046.

X.509 certificates and certification path validation for the project's TLS 1.3 stack:
a strict DER reader, the RFC 5280 certificate profile, chain building to a caller's
trust anchors, and server identity checks (RFC 9525). Portable, freestanding, no
allocation, no exceptions; parsing is zero-copy over the caller's DER bytes. Signatures
are checked through a verifier the caller supplies, so x509 names no crypto algorithm
and links none (decision 0045's pay-for-use).

## API

- `vtr/x509/der.hpp`: `der::reader` (strict DER, X.690 10: `next`, `read(tag)`,
  `enter(tag)`, `finish`, and typed `integer`, `boolean`, `null`, `oid`, `bits`,
  `octets`, `time`), `der::decode_time`, `der::to_u64`, `der::days_from_civil`.
- `vtr/x509/certificate.hpp`: `parse(der, limits)` (version 3) and
  `parse_trust_anchor(der, limits)` (also version 1) into a `certificate` of views;
  `for_each_name` (subjectAltName), `for_each_subtree` (nameConstraints);
  `signature_algorithm`, `key_algorithm`, `public_key_view`; the `signature_verifier`
  concept (`bool verify(signature_algorithm, const public_key_view&, message,
  signature)`); `compatible(sig, key)`; `decode_ecdsa_signature` (DER Ecdsa-Sig-Value to
  r || s, for verifier adapters).
- `vtr/x509/path.hpp`: `verify_chain<MaxPeerCerts>(peer_chain, anchors, now, identity,
  verifier, options)` returning a `verified_path` (which peer certificates, which anchor)
  or the error of the deepest attempt; `check_name_constraints`; `verify_options`
  (`purpose`, `max_intermediates`, `max_signature_checks`, `max_name_comparisons`,
  `limits`).
- `vtr/x509/hostname.hpp`: `reference_identity::from_host` (a DNS name or an IP literal,
  copied into the identity), `from_ip`, `none`; `match_host`, `match_dns`,
  `valid_dns_name`, `parse_ip`.
- `vtr/x509/error.hpp`: `error` (one enum for DER, profile and path errors), `to_string`,
  and `to_alert`, the TLS alert for each (decode_error, bad_certificate,
  unsupported_certificate, certificate_expired, unknown_ca, certificate_unknown).

Example: `examples/validate.cpp` (an anchor parsed, a chain validated for two host names;
its verifier accepts everything, so it shows the path logic only). The verifier on
`vtr::crypto` is the separate library `x509-crypto` (`x509_crypto::verifier`), so x509
links no crypto; its example validates the same chain with real signatures.

Untrusted input: certificates from a peer's Certificate message (DER), fuzzed by `x509_parse_fuzz` (DER reader and parser) and `x509_path_fuzz` (chains and trust stores through path validation)
Footprint gate: `x509_footprint`

## Files

- `include/vtr/x509/der.hpp`: the strict DER `reader` and typed decoders (integers, bit
  strings, OIDs, times), zero-copy over the caller's bytes.
- `include/vtr/x509/certificate.hpp`: `certificate`, `parse` and `parse_trust_anchor`, the
  signature and key algorithms, `general_name`, the `signature_verifier` concept and
  `decode_ecdsa_signature`.
- `include/vtr/x509/path.hpp`: `verify_chain` (depth-first path building and RFC 5280
  6.1 validation), `verify_options`, `verified_path` and `check_name_constraints`.
- `include/vtr/x509/hostname.hpp`: `reference_identity` and `match_host`, RFC 9525
  identity checks against subjectAltName.
- `include/vtr/x509/error.hpp`: `error` for the reader, the profile and validation, with
  `to_alert` and `to_string`.
- `include/vtr/x509/detail/oids.hpp`: the profile's object identifiers as DER content
  octets.
- `src/der.cpp`: integer, OID, bit string and time decoding.
- `src/certificate.cpp`: certificate parsing and the profile's checks (extensions, names,
  string types).
- `src/path.cpp`: name comparison (RFC 4518 preparation), name constraints and chain
  search.
- `src/hostname.cpp`: DNS name validity and matching, IP literal parsing.

## The profile (decision 0046)

Decided by Claude under the owner's delegation; decision 0046 has the alternatives.

- **DER**: definite minimal lengths (at most four octets), low tag numbers only, minimal
  INTEGERs, BOOLEAN 0x00/0xff, BIT STRING unused bits zero, DEFAULT values omitted, no
  trailing data. UTCTime (YY < 50 is 20YY) and GeneralizedTime as `...SSZ`, no fractions;
  GeneralizedTime is accepted for years before 2050 too.
- **Certificates**: version 3 (version 1 only as a trust anchor); TBS and outer signature
  algorithms equal; serials positive, at most 20 octets (not checked for an anchor:
  roots in service have zero serials); issuer non-empty; a CA's subject
  non-empty; an empty subject needs a critical subjectAltName. Names are SEQUENCEs of
  non-empty RDN SETs of one type and one value; string values are valid for their type
  (PrintableString, with '*' and '&' as certificates in service use them; NumericString,
  IA5String, VisibleString; UTF8String well formed; BMPString and UniversalString
  without surrogates; TeletexString not interpreted). Unique identifiers (v3) are
  checked as bit strings and ignored. pathLenConstraint is any non-negative INTEGER;
  past 2^32 - 2 it is no limit. Processed extensions:
  basicConstraints, keyUsage, extKeyUsage, subjectAltName, nameConstraints, authority and
  subject key identifiers, authorityInfoAccess (structure). Other critical extensions and
  repeated OIDs are refused. keyCertSign needs cA, and so does pathLenConstraint;
  keyUsage is DER (no trailing zero bits); nameConstraints only in CAs; key
  identifiers and AIA non-critical; subjectAltName dNSNames in preferred name syntax
  (a leftmost "*" label allowed).
- **Algorithms**: EC P-256/P-384 (named curves, uncompressed points), Ed25519, RSA
  2048-4096 bits (a multiple of 8); ecdsa-with-SHA256/384, Ed25519, sha256/384/512 with
  RSA (NULL parameters), RSASSA-PSS with SHA-256/384/512, MGF1 of the same hash, salt of
  the hash length. Others parse as `unsupported` and fail only where used.
- **Path**: depth-first from the leaf; issuers by byte-equal names, anchors first, matching
  key identifiers first (a mismatch is a hint: the candidate is still tried); failed
  candidates are skipped (backtracking). An anchor is an issuer, never a pin: its own
  signature, serial and key identifiers are not checked, and a leaf in the trust store
  validates only by a path to an issuer (or as itself when self-signed). Every CA in the
  path, the anchor included: validity, critical basicConstraints with cA, keyCertSign if
  keyUsage, the purpose or anyExtendedKeyUsage if extKeyUsage, a subjectKeyIdentifier,
  pathLenConstraint (self-issued intermediates not counted), name constraints. A v1
  anchor skips the extension checks. The leaf: validity, digitalSignature if keyUsage,
  the purpose if extKeyUsage (anyExtendedKeyUsage alone refused; no extKeyUsage
  accepted), a supported key, the reference identity; a CA certificate may be the leaf.
  Non-self-issued certificates from the peer need an authorityKeyIdentifier, which
  must carry a keyIdentifier; an anchor is trusted as configured (x509-limbo's
  cve-2024-0567 case anchors at a cross-signed root without one).
- **Name constraints**: dNSName, iPAddress and directoryName (subject and SAN), permitted
  and excluded; non-critical ones applied too. The empty dNSName constraint holds every
  DNS name. A wildcard SAN is excluded if it could name an excluded host, and outside a
  permitted subtree narrower than it. An iPAddress constraint's host bits are masked
  off; an address of the other family (IPv4-mapped IPv6 included) is outside it.
  Multi-valued RDNs match attribute to attribute, one to one, in any order. Directory
  names compare per RFC 5280 7.1: ASCII values in their
  RFC 4518 prepared form (case, string type and insignificant spaces ignored;
  domainComponent as a DNS label); any other value equals only an identical encoding and
  otherwise fails closed, outside a permitted subtree and inside an excluded one
  (decision 0046's amendment, review P10C-2). The common name is never a DNS name. Other constraint types
  refuse a certificate with SANs of that type and are otherwise inert.
- **Host names**: subjectAltName only; ASCII without case; A-labels as they are; one
  whole-leftmost-label wildcard matching one label, over at least two labels ("*.com"
  matches nothing); IP references against iPAddress only.

## Ownership, cancellation, allocation

Nothing allocates or blocks; there are no coroutines. A `certificate` holds views into
the DER it was parsed from (the caller keeps those bytes alive as long as the
certificate, as `verify_chain`'s `peer_chain` and `anchors` must be for the call).
`verify_chain` parses the peer's certificates into a `std::array<certificate,
MaxPeerCerts>` on its stack (`sizeof(certificate)` is 328 bytes on x86-64; 2.6 KiB for
the default 8) and searches recursively, one frame per intermediate (at most
`max_intermediates` + 1 deep). The verifier is called through a function pointer
(one indirect call per signature); x509 does not copy or keep it.

## Limits and frames

- `parse_limits`: `max_extensions` (24), `max_general_names` (256 subjectAltName
  entries), `max_subtrees` (64 nameConstraints subtrees, permitted plus excluded).
  Exceeding one is an error (`too_many_extensions`, `too_many_names`,
  `too_many_subtrees`), never a truncation. The duplicate-extension check costs
  max_extensions^2 / 2 OID comparisons at most; a name-constraint check costs subtrees
  times names per pair of certificates.
- `verify_options`: `max_intermediates` (6 logical intermediates, self-issued ones not
  counted; `chain_too_long`), `leaf_key_usage` (digitalSignature), `max_signature_checks`
  (32 per call, over every path tried; `search_budget`), `max_name_comparisons` (16,384
  per call, over every path tried, one per subtree visited for each name; also
  `search_budget`). Every recursion step costs a signature check and the name-constraint
  comparisons of the issuer over the certificates below it, so the search does at most
  32 steps, each scanning the anchors and the peer's certificates, and at most 16,384
  name comparisons of names bounded by the certificate (review P10C-11: before the
  budget, 256 names under six CAs of 64 subtrees each took 11.9 ms of comparisons).
- `verify_chain<MaxPeerCerts>` (8 by default, at most 255): more certificates from the
  peer is `too_many_certificates`.
- DER lengths: at most four length octets (4 GiB); nothing in a certificate needs more.
- No coroutines.

## Known hazards

- Not independently reviewed: no production claim (decision 0045).
- **No revocation.** A revoked certificate validates until it expires; CRLs and OCSP are
  out of scope (decision 0046).
- **Chain building compares names byte for byte.** A chain whose issuer name differs
  from its issuer's subject only in case or string type (RFC 4518) does not build (it
  fails closed). Name constraints compare per RFC 5280 7.1 for ASCII values; a non-ASCII
  directory-name value under a directoryName constraint fails closed when not
  byte-identical, so such a certificate can be refused where a full RFC 4518 validator
  accepts it.
- **Wildcards and public suffixes.** "*.co.uk" matches any name under co.uk: there is no
  public suffix list, only the two-label rule.
- **Time is the caller's.** Validity is checked at the `now` passed in; a device without
  a trusted clock must not pass a guess.
- The example's verifier accepts every signature; a real composition passes
  `x509_crypto::verifier` (library `x509-crypto`) or another real verifier.

## Not supported

Certificate policies (policy mappings, policyConstraints, inhibitAnyPolicy: refused when
critical); revocation; RFC 4518 name comparison beyond ASCII values, and in chain
building at all; name constraints on rfc822Name, URI,
otherName and the other GeneralName types (see the profile); client identities by
email; RSASSA-PSS public keys (id-RSASSA-PSS SubjectPublicKeyInfo), compressed EC
points, explicit curves, P-521, DSA, SHA-1 and MD5 signatures; the public suffix list;
the subject common name as a host name; BER, high tag numbers, version 2 certificates.

## Verification

- `x509_der_test`: lengths (short, long, non-minimal, indefinite, oversized, truncated),
  tags (high-tag-number form, wrong tag, constructed primitives), INTEGER minimality and
  range, BOOLEAN, NULL, OID minimality and termination, BIT STRING unused bits, UTCTime
  and GeneralizedTime (the 2050 rule, Z only, no fractions, leap years, every field's
  range).
- `x509_certificate_test`: the generated certificates (`tests/certs`, from
  `tools/x509-certs/generate.py`): each profile rule's accepted and refused side, every
  truncation of a certificate, trailing data, each limit at its value and one over, the
  algorithm set and the unsupported ones, ECDSA signature conversion, the alert map.
- `x509_hostname_test`: DNS name syntax, wildcard placement, matching (case, one label,
  two-label minimum), IPv4 and IPv6 literal parsing, reference identities, SAN-only
  matching.
- `x509_path_test`: real signatures through `x509_crypto::verifier` on vtr::crypto
  (ECDSA P-256 and P-384, RSA PKCS#1 v1.5 and PSS with each hash, Ed25519), each call
  cross-checked with OpenSSL's libcrypto, and an accept-all verifier for the path logic:
  unordered chains with extras, unknown issuers, validity of each certificate at both
  boundaries, backtracking past failed candidates, basicConstraints, keyUsage and
  extKeyUsage of issuers and leaf, key identifiers, pathLenConstraint and self-issued
  certificates, v1 anchors, unsupported algorithms, a self-signed trusted leaf,
  unparsable intermediates, the four search bounds, the identity, a name constraints
  matrix (40 pairs: directory names across string types, case, spaces, BMPString, a
  non-ASCII value failing closed, domainComponent; a self-issued leaf still constrained)
  and constraints over intermediates.
- `x509_limbo_test`: the x509-limbo suite (github.com/C2SP/x509-limbo at commit
  068418658109075319b041766881190bc9e0c813, 2026-12-08), trimmed by
  `tools/x509-certs/limbo.py` to every case but the BetterTLS name-constraint suite, of
  which one case in 32 is kept (300 of 9,572): 535 cases, of which 475 pass, 0 fail and
  60 are skipped, each with its reason printed per case id in the test log: revocation
  (22), client validation with email identities (10), the subject common name not read
  (9, CABF 7.1.4.3), ML-DSA (6), certificate policies (1), and 12 where this profile
  decides otherwise (decision 0046; four of them are one side of a pair limbo marks as
  conflicting). A case without a validation time is checked at the suite's commit date.
- Other implementations' tests (`research/protocols/compliance/surveys/x509.md`): the
  behaviours BoringSSL, rustls-webpki, OpenSSL, s2n-tls and Go test, 144 rows, each
  covered by a test of ours (named "(survey N)" where it was added for the survey) or
  out of scope by decision; the RFC 5280 matrix is `research/protocols/compliance/
  rfc5280.md`.
- `x509_parse_fuzz`, `x509_path_fuzz`: seed corpora of real certificates and chains
  (`tools/x509-certs/corpus.py`), with the survey's malformed names, extensions and
  algorithm parameters among the parse seeds.
- Signatures in the tests are checked by vtr::crypto (`x509-crypto`; the tests depend
  on it, the library does not). OpenSSL in tests only, as the cross-check (decision
  0045): `tests/support.hpp` declares the OpenSSL 3 functions it calls, so the test
  links libcrypto without its headers; every vtr::crypto answer is compared with
  OpenSSL's and a disagreement fails the case. Without the library there is no
  cross-check, and nothing is skipped.
- Mutations (`tools/mutate.py`, 2026-12-11): 114 mutations, one per rule (each DER
  check, each profile rule, each path check, the host-name and constraint matching,
  the search order and bounds), all killed by a named test. One more survived because
  it was equivalent (a redundant basicConstraints-present check, since removed); eight
  first attempts did not compile or missed and were replaced, and the tests that let
  three survive were strengthened (wrong-length IP constraint, mixed-case constraint,
  a self-issued intermediate under `max_intermediates`).
- Mutations of the survey's tests (2026-12-13): 28, one per gap's behaviour, all killed
  by the "(survey N)" test named for it (two first attempts did not compile and were
  replaced). Survey 81's off-curve check lives in vtr::crypto: removing it is killed by
  crypto's point-decoding test, while x509-crypto's test still refuses the off-curve key
  (its signature cannot verify), so that test shows the consequence, not the check.

## Benchmarks

`x509_bench`: parsing a leaf, and validating a leaf and an intermediate to a root (with
the host name; the verifier accepts, so the numbers are x509's own). Not yet measured:
the machine is shared with other sessions' builds (2026-12-11).
