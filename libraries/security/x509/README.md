# x509

Status: experimental (0.1.0). Not reviewed for production use. Decisions 0045 and 0046.

Names: target `vtr::x509`, include `<vtr/x509/...>`, namespace `vtr::x509`.

X.509 certificates and certification path validation for the project's TLS 1.3 stack:
a strict DER reader, the RFC 5280 certificate profile, chain building to a caller's
trust anchors, server identity checks (RFC 9525), and a DER writer that issues one kind
of certificate: the self-signed TLS server leaf a host makes at boot (decision 0108
items 18 and 19). Where there is a hosted standard library, it also reads PEM files
(decision 0242). Portable, freestanding, and without allocation but for PEM; parsing is
zero-copy over the caller's DER bytes and reports errors as values, the writer throws
(decision 0096; see Errors). Signatures are checked through a verifier the caller supplies and made by a
signer the caller supplies, so x509 names no crypto algorithm and links none (decision
0045's pay-for-use). [USAGE.md](USAGE.md) says for whom it is, and shows it in use.

Each header opens with its contract; `## Files` says which holds what. The entry points:

- `vtr/x509/path.hpp`: `verify_chain<MaxPeerCerts>`, path validation against a trust
  store at a caller's time, returning a `verified_path` or the deepest attempt's error, and
  on request which certificate that is about; its bounds are `verify_options`.
  `x509_crypto::verify_chain_for` asks it for a name, now, in one call.
- `vtr/x509/certificate.hpp`: `parse` and `parse_trust_anchor` into a `certificate` of
  views, with its `dns_names()`, and the `signature_verifier` concept a verifier meets.
- `vtr/x509/pem.hpp`: `read_pem`, the certificates of a PEM text in a `certificate_list`
  that owns them, or a `pem_error` with the line and a sentence. `x509-linux` and
  `x509-windows` have `system_anchors()`, which gives the system's list in the same type.
- `vtr/x509/pem_chain.hpp` and `vtr/x509/private_key.hpp`: `read_pem_chain` and
  `read_p256_key`, what a server has in its two files, into room of the caller's.
  `x509_crypto::server_credentials` reads both, and asks whether they belong together.
- `vtr/x509/system_trust.hpp`: `system_trust`, what else a system knows and a list can
  carry: whom it distrusts, and an authority that the list lacks. `verify_chain` heeds the
  first through a verifier that has `distrusts` (`heeding_verifier`).
- `vtr/x509/distrust_list.hpp`: `distrust_list`, the certificates that Windows' own list
  distrusts, by their hashes, read on any system.
- `vtr/x509/hostname.hpp`: `reference_identity`, the name or address a client expects.
- `vtr/x509/error.hpp`: one `error` enum for DER, profile and path errors, and
  `to_alert`, its TLS alert.
- `vtr/x509/der.hpp`: the strict DER reader underneath, usable alone.
- `vtr/x509/issue.hpp`: `issue(leaf_profile, spki, sign, out)`, the self-signed server
  leaf (its profile is the header comment: v3, ecdsa-with-SHA256, CN as a UTF8String,
  validity to 99991231235959Z, critical basicConstraints cA false and keyUsage
  digitalSignature, extKeyUsage serverAuth, the caller's subjectKeyIdentifier, a
  subjectAltName of the dNSName and the addresses); `p256_spki`, a P-256 key's
  SubjectPublicKeyInfo; `leaf_bound`, the buffer a profile needs. A host computes the
  key identifier (RFC 7093 method 1) and signs: x509 hashes nothing. `issue_for_names` is
  the same for a server with several names.
- `vtr/x509/der_writer.hpp`: `der::writer`, DER elements into a caller's buffer, lengths
  backpatched in place.

Examples: `examples/x509_first.cpp` (the names and dates of a certificate file),
`examples/x509_server.cpp` (a server's chain checked, with `x509-crypto`),
`examples/x509_device.cpp` (a device's own certificate, kept and recognised, with
`x509-crypto`).
The verifier on `vtr::crypto` is the separate library `x509-crypto`
(`x509_crypto::verifier`), so x509 links no crypto.

Untrusted input: certificates from a peer's Certificate message (DER), fuzzed by `x509_parse_fuzz` (DER reader and parser) and `x509_path_fuzz` (chains and trust stores through path validation); PEM files, fuzzed by `x509_pem_fuzz`, and a server's own, fuzzed by `x509_private_key_fuzz`; a system's list of distrusted certificates (PKCS #7), fuzzed by `x509_distrust_fuzz`; `x509_write_fuzz` writes fuzzed profiles with `issue` and parses them back, every field equal
Footprint gate: `x509_footprint`

## Files

- `include/vtr/x509/der.hpp`: the strict DER `reader` and typed decoders (integers, bit
  strings, OIDs, times), zero-copy over the caller's bytes.
- `include/vtr/x509/certificate.hpp`: `certificate`, `parse` and `parse_trust_anchor`, the
  signature and key algorithms, `general_name` and the `signature_verifier` concept.
- `include/vtr/x509/pem.hpp`: `certificate_list`, `read_pem`, `read_pem_bundle` for a
  system's list.
- `include/vtr/x509/pem_chain.hpp`: `read_pem_chain`, for a machine without a heap.
- `include/vtr/x509/pem_error.hpp`: `pem_error` and its sentences.
- `include/vtr/x509/private_key.hpp`: `read_p256_key`, `key_error` and its sentences.
- `include/vtr/x509/detail/pem_text.hpp`: lines, base64, and the reader of a text's
  certificates, for these.
- `include/vtr/x509/anchors_error.hpp`: `anchors_error`, what `system_anchors` of
  `x509-linux` and `x509-windows` throws.
- `include/vtr/x509/system_trust.hpp`: `system_trust`, its owner in a `certificate_list`,
  `trusted_view` and `heeding_verifier`.
- `include/vtr/x509/distrust_list.hpp`: `distrust_list`.
- `include/vtr/x509/testing/made_list.hpp`: writes such a list, for tests.
- `include/vtr/x509/path.hpp`: `verify_chain` (depth-first path building and RFC 5280
  6.1 validation), `verify_options`, `verified_path` and `check_name_constraints`.
- `include/vtr/x509/hostname.hpp`: `reference_identity` and `match_host`, RFC 9525
  identity checks against subjectAltName.
- `include/vtr/x509/error.hpp`: `error` for the reader, the profile and validation, with
  `to_alert` and `to_string`.
- `include/vtr/x509/der_writer.hpp`: `der::writer`, `length_size` and `element_size`.
- `include/vtr/x509/issue.hpp`: `leaf_profile`, `issue`, `issue_for_names`,
  `p256_spki`, `leaf_bound`.
- `include/vtr/x509/detail/oids.hpp`: the profile's object identifiers as DER content
  octets.
- `src/der.cpp`: integer, OID, bit string and time decoding.
- `src/der_writer.cpp`: the writer: lengths, integers, times (civil dates from seconds).
- `src/issue.cpp`: the leaf's TBSCertificate, its checks, and the Certificate around it.
- `src/certificate.cpp`: certificate parsing and the profile's checks (extensions, names,
  string types).
- `src/path.cpp`: name comparison (RFC 4518 preparation), name constraints and chain
  search.
- `src/hostname.cpp`: DNS name validity and matching, IP literal parsing.
- `src/pem.cpp`: the list, and its reading from a PEM text.
- `src/pem_chain.cpp`: the same into a caller's room, and the sentences of `pem_error`.
- `src/private_key.cpp`: the two forms of a private key.
- `src/distrust_list.cpp`: the parser of `distrust_list`, and the search in it.

## Ownership, cancellation, allocation

Nothing blocks, and there are no coroutines. Only `pem.hpp` allocates, from the heap: a
`certificate_list` owns the DER bytes and the `certificate`s that look into them. A move
takes both along, and the views stay good. `read_pem` keeps nothing of the text.

Everything else allocates nothing. A `certificate` holds views into
the DER it was parsed from (the caller keeps those bytes alive as long as the
certificate, as `verify_chain`'s `peer_chain` and `anchors` must be for the call).
`verify_chain` parses the peer's certificates into a `std::array<certificate,
MaxPeerCerts>` on its stack (`sizeof(certificate)` is 328 bytes on x86-64; 2.6 KiB for
the default 8) and searches recursively, one frame per intermediate (at most
`max_intermediates` + 1 deep). The verifier is called through a function pointer
(one indirect call per signature); x509 does not copy or keep it.

`issue` writes into the caller's `out` (size it with `leaf_bound`: 447 octets for
`vtr.local` as its common name and dNSName, with two addresses) and returns a prefix of
it; it keeps no view of the profile. It calls `sign` once, with the TBSCertificate (a view
into `out`), then moves the TBSCertificate right in place to put the Certificate's header
in front: no second buffer.

### Errors

The reader, the parser and path validation return `x509::error` values (a peer sends
them; E9 of decision 0096's conversion has not reached x509). `read_pem` returns a
`pem_error`, since the file is somebody's input, and nothing of a text in which one
certificate is damaged; it throws `std::bad_alloc` only. `read_pem_chain` returns the
same and `read_p256_key` a `key_error`; they throw nothing. The writer and `issue`
throw (decision 0096), each a failure of the caller's own input:

- `der::writer`: `vtr::out_of_space` (`errc::no_space`) for a write past the buffer, or
  a content over 2^32 - 1 octets; `vtr::invalid_argument` (`errc::invalid_argument`)
  from `time` for a time before year 0 or after 9999. After a throw the writer holds
  what it wrote before the failed call (basic guarantee); it is meant to be dropped.
- `issue`: `vtr::invalid_argument` (`errc::invalid_argument`) for a profile it cannot
  write (a common name empty, over 64 octets or not printable ASCII; a dNSName that is
  not a host name; an address of other than 4 or 16 octets; a serial that is zero once
  its top bit is cleared), checked before anything is written, and for a `sign` that
  returned an empty `std::optional`, an error in a `std::expected`, or a signature of no
  octets; `vtr::out_of_space` (`errc::no_space`) when `out` is too small; and what `sign`
  throws. After a throw `out` holds nothing usable. No conversion boundaries: nothing in
  x509 catches.

## Limits and frames

### The profile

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
  the hash length. Others parse as `unsupported` and fail only where used: a chain
  through an authority whose key is smaller is refused (`unsupported_public_key`), one
  that ends at a trusted root with such a key as well.
- **Path**: depth-first from the leaf; issuers by byte-equal names, anchors first,
  matching key identifiers first (a mismatch is a hint: the candidate is still tried);
  failed candidates are skipped (backtracking). An anchor is an issuer, never a pin: its
  own signature, serial and key identifiers are not checked, and a leaf in the trust store
  validates only by a path to an issuer (or as itself when self-signed). Every CA in the
  path, the anchor included: validity, critical basicConstraints with cA, keyCertSign if
  keyUsage, the purpose or anyExtendedKeyUsage if extKeyUsage, a subjectKeyIdentifier,
  pathLenConstraint (self-issued intermediates not counted), name constraints. A v1 anchor
  skips the extension checks. The leaf: validity, digitalSignature if keyUsage, the
  purpose if extKeyUsage (anyExtendedKeyUsage alone refused; no extKeyUsage accepted), a
  supported key, the reference identity; a CA certificate may be the leaf. Non-self-issued
  certificates from the peer need an authorityKeyIdentifier, which must carry a
  keyIdentifier; an anchor is trusted as configured (x509-limbo's cve-2024-0567 case
  anchors at a cross-signed root without one).
- **Name constraints**: dNSName, iPAddress and directoryName (subject and SAN), permitted
  and excluded; non-critical ones applied too. The empty dNSName constraint holds every
  DNS name. A wildcard SAN is excluded if it could name an excluded host, and outside a
  permitted subtree narrower than it. An iPAddress constraint's host bits are masked off;
  an address of the other family (IPv4-mapped IPv6 included) is outside it. Multi-valued
  RDNs match attribute to attribute, one to one, in any order. Directory names compare per
  RFC 5280 7.1: ASCII values in their RFC 4518 prepared form (case, string type and
  insignificant spaces ignored; domainComponent as a DNS label); any other value equals
  only an identical encoding and otherwise fails closed, outside a permitted subtree and
  inside an excluded one (decision 0046's amendment, review P10C-2). The common name is
  never a DNS name. Other constraint types refuse a certificate with SANs of that type and
  are otherwise inert.
- **Host names**: subjectAltName only; ASCII without case; A-labels as they are; one
  whole-leftmost-label wildcard matching one label, over at least two labels ("*.com"
  matches nothing); IP references against iPAddress only.

### Limits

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
- `read_pem`: `max_pem_text` (4 MiB) and `max_pem_certificates` (1,024). Over either
  nothing is read.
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
- **A valid chain is no proof of possession.** `verify_chain` says whose certificate it
  is, not that the sender holds its key: that takes a signature over something fresh
  (TLS's CertificateVerify).

## Not supported

Certificate policies (policy mappings, policyConstraints, inhibitAnyPolicy: refused when
critical); revocation; RFC 4518 name comparison beyond ASCII values, and in chain building
at all; name constraints on rfc822Name, URI, otherName and the other GeneralName types
(see the profile); client identities by email; RSASSA-PSS public keys (id-RSASSA-PSS
SubjectPublicKeyInfo), compressed EC points, explicit curves, P-521, DSA, SHA-1 and MD5
signatures; the public suffix list; the subject common name as a host name; a
`certificate_list` without a hosted standard library; PEM blocks other than certificates
and private keys (they are passed over, or named in the error); private keys that are not
on P-256, or locked with a password; BER, high tag numbers, version 2 certificates.

## Verification

- `x509_der_test`, `x509_certificate_test`, `x509_hostname_test`: each DER and profile
  rule's accepted and refused side, every truncation, each limit at its value and one
  over; host-name syntax and matching.
- `x509_path_test`: path validation with real signatures (vtr::crypto through
  `x509-crypto`, each cross-checked with OpenSSL's libcrypto in tests only, decision
  0045) and an accept-all verifier for the path logic, the search bounds and a name
  constraints matrix.
- `x509_limbo_test`: the x509-limbo suite, trimmed; every skip prints its reason.
- Other implementations' tests (`research/protocols/compliance/surveys/x509.md`), each
  covered by a test of ours or out of scope by decision; the RFC 5280 matrix is
  `research/protocols/compliance/rfc5280.md`.
- `x509_pem_test` (18 cases): files as people have them, each refusal with its line, the
  limits, and `dns_names()`; `x509_pem_fuzz` reads any text, and writes DER as PEM and
  reads it back.
- `x509_private_key_test` (11 cases): both forms of a private key, whatever else may be
  given in its place, every key cut short, and that nothing of one stays on the stack.
  `x509_private_key_fuzz` reads any text as a key and as a chain, which is compared with
  what `read_pem` says.
- `x509_distrust_test` (12 cases): lists of our own making with hashes of each length,
  each way to be damaged or of an unknown kind; paths with a distrusted certificate at
  each place; authorities with a date, at its second and one after; `check_leaf`.
  `x509_distrust_fuzz` reads any bytes as a list.
- `x509_distrust_refused_*`: somebody's own list that knows whom its system distrusts, and
  would lose that in a `trusted_view`, does not compile.
- `x509_parse_fuzz`, `x509_path_fuzz`, seeded with real certificates and chains.
- `x509_der_writer_test`: every element type, the length forms at each boundary (127,
  128, 255, 256, 65535, 65536), UTCTime and GeneralizedTime around 1950, 2050 and
  9999, and `out_of_space` at each kind of write, each read back by the reader.
- `x509_issue_test`: an issued leaf parsed field by field, signed with vtr::crypto's
  P-256 key and verified (cross-checked with OpenSSL), its host-name and address matches,
  every refusal, every short buffer, and `leaf_bound` against the largest profiles.
- `x509_write_fuzz`: fuzzed profiles written and parsed back (round trip).

Per-test evidence is in `tests/README.md`, with the mutations run so far. Those of the
writer, `issue`, PEM and the certificate that an error is about are in
`tests/mutations.json` (rerun with `tools/mutate.py --spec`).

## Benchmarks

`x509_bench`: parsing a leaf, and validating a leaf and an intermediate to a root (with
the host name; the verifier accepts, so the numbers are x509's own): 885 ns and 1,820
ns. `x509_crypto_bench`, the same validation with ECDSA P-256 verification through
`crypto`: 1.50 ms, of which one certificate signature is 0.75 ms. 2026-12-16, Intel Core
i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), linux-clang (clang 20, optimized),
under the measurement lock on a quiet machine (1-minute load 0.77 to 1.08, no other
work), `tools/bench/collect.py --runs 5`, fastest median of five.
