# 0046: The X.509 certificate and path-validation profile

- Status: auto-accepted (decided by Claude under the owner's delegation, 2026-12-11; the owner
  has not reviewed it)
- Date: 2026-12-11
- Phase: 10
- Governs: `examples/https/`, `libraries/security/x509-crypto/`,
  `libraries/security/x509/`

## Context
Phase 10 asks for X.509 parsing and path validation for the TLS 1.3 stack: a DER reader,
RFC 5280 certificates, chain building to trust anchors, validity, basicConstraints,
keyUsage, extKeyUsage, name constraints, host-name matching (RFC 6125, now RFC 9525) and
signature verification through the crypto provider (decision 0045). RFC 5280 leaves many
choices to the relying party, the CA/Browser Forum's Baseline Requirements and the web
PKI's validators (Chrome, Mozilla, Go, rustls' webpki) answer some of them differently,
and x509-limbo (the C2SP test suite) encodes both sides of several as conflicting cases.
The library runs freestanding: no allocation, bounded work on hostile input.

## Alternatives
- A. Full RFC 5280 section 6: policy processing, every GeneralName type in name
  constraints, RFC 4518 name comparison, revocation. Large; policies and revocation are
  unused by TLS server authentication in practice, and string preparation needs Unicode
  tables (against pay-for-use on the constrained profiles).
- B. The web PKI's profile as webpki and Chrome apply it: strict DER, the extensions TLS
  needs, unknown critical extensions refused, a bounded path search, SAN-only host names.
  Some CABF rules (no CA leaves, EKU required) refuse certificates that private PKIs and
  development setups use.
- C. B, with RFC 5280's answer where the CABF rule would refuse a certificate that is
  safe to accept and common outside the public web PKI.

## Decision
C. Details:

**1. Parsing.** Strict DER (X.690 10): definite minimal lengths up to four octets, no
high-tag-number form, minimal INTEGERs, BOOLEAN 0x00/0xff, BIT STRINGs with zero unused
bits, DEFAULT values omitted (an explicit cA FALSE or critical FALSE is refused), no
trailing data. Version 3 only; version 1 for trust anchors (no extensions, no unique
IDs); version 2 never. UTCTime (YY < 50 is 20YY) and GeneralizedTime, both
`...SSZ` without fractions; GeneralizedTime is accepted for any year (RFC 5280 says CAs
MUST use UTCTime before 2050; the form is unambiguous, and Go and webpki accept it).
Serial numbers positive and at most 20 octets. Issuer non-empty, a CA's subject
non-empty, an empty subject needs a critical subjectAltName. The TBS and outer signature
AlgorithmIdentifiers equal byte for byte.

**2. Extensions.** basicConstraints, keyUsage, extKeyUsage, subjectAltName, nameConstraints,
authority and subject key identifiers, and authorityInfoAccess (structure only) are
processed; any other critical extension is refused, and a repeated extension OID is
refused. keyCertSign needs cA; nameConstraints only in a CA; the key identifiers and
authorityInfoAccess must not be critical. subjectAltName dNSNames must have the preferred
name syntax (letters, digits, hyphens; a leftmost "*" label), so underscores, IP
addresses and non-ASCII names in dNSName make the certificate malformed. A
nameConstraints extension that is not critical is still applied (RFC 5280 says CAs MUST
mark it critical; refusing such a CA would only lose the constraint's protection for
nothing, which is webpki's answer too).

**3. Algorithms** (decision 0045's set): EC P-256 and P-384 (named curves, uncompressed
points), Ed25519, RSA with 2048- to 4096-bit moduli that are a multiple of 8; signatures
ecdsa-with-SHA256/384, Ed25519, PKCS#1 v1.5 with SHA-256/384/512 (NULL parameters), and
RSASSA-PSS with SHA-256/384/512, MGF1 with the same hash and a salt of the hash length
(TLS 1.3's rsa_pss_rsae_*). Other algorithms parse as unsupported and fail only where used:
an anchor signed with SHA-1 still anchors.

**4. Path building.** Depth first from the leaf; candidate issuers by byte-equal names
(issuer to subject; no RFC 4518 string preparation: CAs copy their subject into what
they issue), anchors before the peer's intermediates, matching key identifiers first.
A failing candidate is skipped and the search backtracks. Bounded by a maximum number of
intermediates (6 by default) and of signature verifications (32), so a hostile chain
costs at most that many signature checks. The peer's chain may be unordered and hold
extras; an intermediate that does not parse is left out (it cannot be in a path), the
leaf must parse. The error returned is the deepest failure.

**5. Checks.** Every CA in the path, the trust anchor included (anchors are checked as
certificates, as limbo and Chrome expect, so an expired root or a root without
basicConstraints fails): validity, critical basicConstraints with cA, keyCertSign when
keyUsage is present, the purpose or anyExtendedKeyUsage when extKeyUsage is present
(EKU chaining, as Chrome, Mozilla and Go do), a subjectKeyIdentifier, pathLenConstraint
against the non-self-issued intermediates below it, its name constraints. A v1 anchor
has no extensions and is exempt from the extension checks. The leaf: validity,
digitalSignature when keyUsage is present, the purpose when extKeyUsage is present
(anyExtendedKeyUsage alone is refused); no extKeyUsage is accepted (RFC 5280; CABF
requires it of public CAs, but private PKIs omit it); a leaf with cA set is accepted
(RFC 5280; `openssl req -x509` makes such self-signed certificates); a supported key.
Every certificate from the peer that is not self-issued has an authorityKeyIdentifier
with a keyIdentifier (RFC 5280 4.2.1.1's MUST, which limbo expects); the anchor is
trusted as configured (limbo's cve-2024-0567 case anchors at a cross-signed root
without one). An anchor's serial number is not checked (Starfield Root G2, in service,
has serial 0). `max_intermediates` counts logical intermediates: self-issued ones (a
key rollover) do not count, as limbo's max-chain-depth cases expect. The keyUsage the
leaf needs (digitalSignature, RFC 8446 4.4.2.2) is an option.

**6. Name constraints.** dNSName (a subtree is the name and every name with more labels on
its left; no leading-dot form), iPAddress (address and prefix mask; non-prefix masks are
malformed) and directoryName (RDN prefix; RDNs compared per RFC 5280 7.1 where the
values are ASCII, failing closed elsewhere, as amended below), permitted and excluded,
applied by every CA to every certificate below it except self-issued intermediates. A
wildcard SAN is excluded if it could stand for an excluded name. The subject's common
name is not treated as a DNS name (host names come only from subjectAltName). A
constraint of another type (rfc822Name, URI, otherName, ...) cannot be evaluated: it
refuses a certificate that has a subjectAltName of that type, and is otherwise inert.

**7. Host names** (RFC 9525): subjectAltName only, never the common name; ASCII without
case; A-labels as they are; a wildcard only as the whole leftmost label, matching one
label, and only over at least two labels ("*.com" matches nothing; "*.co.uk" matches,
since there is no public suffix list). IP references match iPAddress entries only.

**8. Not in scope:** revocation (CRLs, OCSP), certificate policies, RFC 4518 name
comparison beyond ASCII values (amended below), client-certificate identities (email), RSASSA-PSS keys (id-RSASSA-PSS
SubjectPublicKeyInfo), compressed EC points, the public suffix list.

## Consequences
- A web PKI chain validates as it does in browsers, and so does a typical private or
  development PKI (no EKU, CA leaf).
- Chains that rely on case-folded name matching, on policies or on non-critical
  constraints being refused behave differently from a full RFC 5280 validator; limbo's
  cases on those points are listed as skipped with these reasons.
- Strictness costs: a certificate with one malformed dNSName (an underscore) fails as a
  whole; a CA without a subjectKeyIdentifier cannot issue.
- Revisit if the TLS client must check revocation, if an owner's PKI needs policies, or
  if a deployment needs the public suffix list for wildcards.

## Amendment: directoryName constraints compare per RFC 5280 7.1 (2026-12-11, decided by Claude under the delegation)

Review P10C-2 (`plan/reviews/2026-12-11-p10-crypto-x509.md`) found that byte-equal
RDNs fail open for an excluded directoryName: a CA excluded from `O=Evil`
(PrintableString) could issue `O=Evil` as a UTF8String, or `O=EVIL`, and the chain
validated. The owner's rule is no RFC deviations, so the comparison of name-constraint
subtrees now follows RFC 5280 7.1 where the profile can, and fails closed where it
cannot:

- **Prepared where ASCII.** An attribute value in a PrintableString, UTF8String,
  IA5String, BMPString or UniversalString whose characters are all ASCII is compared in
  its RFC 4518 prepared form. On ASCII the six steps reduce to: controls mapped to nothing
  and the other white space to SPACE (2.2), case folded (2.2 with RFC 3454 B.2, A-Z to
  a-z), insignificant space handling (2.6.1: leading and trailing spaces dropped, inner
  runs equal to one); NFKC, prohibition and bidi leave ASCII as it is. The string type
  does not matter. domainComponent compares as a DNS label, ASCII without case (7.3).
- **Fails closed otherwise.** A value outside that subset (non-ASCII characters, a
  TeletexString, a non-string) equals only a byte-identical value of the same type;
  against anything else the comparison is *unknown*, which is outside every permitted
  subtree and inside every excluded one. A full RFC 4518 needs the Unicode NFKC and
  case-folding tables (tens of kilobytes), too much for the constrained profiles; an
  unknown can only refuse a certificate RFC 5280 would accept, never accept one it would
  refuse, so no constraint can be evaded. A multi-valued RDN matches when each attribute
  matches one of the other's.
- **Unchanged:** chain building still matches issuer to subject byte for byte (CAs copy
  their subject into what they issue). That too can only fail to build a chain, never
  build a wrong one; full 7.1 matching there is a later item if a deployment needs it.

The comparisons are counted against `verify_options::max_name_comparisons` (16,384 by
default, review P10C-11), so a peer's intermediates cannot make the name-constraint
work unbounded. Tests: `x509_path_test` "name constraints over the leaf's names" (the
string type, case, spaces, BMPString, a non-ASCII value failing closed, a permitted
subtree matched across types, domainComponent).

## Evidence
- RFC 5280, RFC 9525, X.690 (2021), CA/Browser Forum Baseline Requirements 2.1, read
  2026-12-11.
- x509-limbo commit 068418658109075319b041766881190bc9e0c813 (2026-12-08): 475 of the
  535 kept cases pass, none fail, 60 are skipped with their reasons (12 of them this
  profile's decisions above: CA leaf (2), absent EKU, non-critical name constraints
  applied, anyExtendedKeyUsage beside serverAuth, critical EKU, an anchor with EKU,
  AKI with issuer and serial, an anchor's key identifiers not compared, a critical SAN
  with a subject, no public suffix list, an anchor without AKI); details in
  `libraries/security/x509/README.md`.
