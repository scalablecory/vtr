# Changelog: x509

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- New: `read_p256_key` (`private_key.hpp`), the private key of a server from PEM, as
  PKCS #8 or SEC 1, with a line and a sentence for every other text, a certificate request
  and a key whose lines have become one among them; and `read_pem_chain`
  (`pem_chain.hpp`), `read_pem` without a heap. Both are fuzzed by
  `x509_private_key_fuzz`. `pem_error` is in a header of its own, which `pem.hpp`
  includes, and there without a hosted standard library too.
Usage guide unchanged: a program has both through `web::from_files`, which `web-server`'s
guide shows.
- New: `issue_for_names`, `issue` for a server that has several host names.
Usage guide unchanged: its device has one name.
- The example `x509_device` keeps its key and its certificate in one file, with `secrets`,
  in one place from whatever folder it is started.
- The example `x509_device` makes its key's file with its user's rights from the first
  moment, keeps no key on a disk that knows no rights, and takes back half a file; a first
  start that failed is no longer in the way of the next one. `x509_first` says that it
  cannot read a directory, and refuses a day with something behind it (`2026-12-24x`).
- New: `read_pem` and `certificate_list` (`pem.hpp`), PEM files with one certificate or
  many, whose errors have a line and a sentence; fuzzed by `x509_pem_fuzz`. The system's
  own list comes in the same type from `x509-linux` and `x509-windows` (`system_anchors`).
- New: `distrust_list` (`distrust_list.hpp`), Windows' list of distrusted certificates,
  fuzzed by `x509_distrust_fuzz`; `system_trust` (`system_trust.hpp`), what a system knows
  beside its list of authorities, which a `certificate_list` can carry; and
  `error::distrusted`, by which `verify_chain` refuses a path with such a certificate when
  its verifier has `distrusts`.
- Fix: `system_trust.hpp` builds for a board again, which has no `<vector>`: `authority_for`
  shows its caller the authority (`authority_taker`) and allocates nothing.
  Usage guide unchanged: it does not call `authority_for`, which `tls::connect` does.
- New: an authority in a `certificate_list` can have a date, `add(der, issued_until)`, and
  then counts only for servers' certificates that were issued until then. `certificates()`
  and `encoded()` show those without one, `size()` counts all, and `trusted()` is the
  whole list as a `trusted_view`, whose `certificates_for(server)` chooses, and whose
  `dated()` and `dates()` show the rest. Somebody's own list type with `system()` or
  `distrusts()` needs a `trusted()`, or it does not compile.
- New: `check_leaf` (`path.hpp`), the checks of the server's own certificate alone:
  whether another authority could change a refusal.
- `distrusted` is the error also when a chain over a distrusted certificate leads to
  nobody who is trusted, unless the server's own certificate is refused already.
- New: `certificate::dns_names()`, a range of `std::string_view`.
- New: `verify_chain` says which certificate its error is about, through a last argument
  that is left out as before by whoever does not ask.
- The guide's programs read PEM, name the certificate that is refused, and keep a device's
  key and certificate over a restart.
- Fix: `verify_chain` takes a `const` verifier, whose `verify` is `const`. It did not
  compile, and the error came from inside.
- `issue` takes a `sign` that can say no, by an empty `std::optional` or an error in a
  `std::expected`, and throws `invalid_argument` for it. Fix: so it does for a signature of
  no octets, which it wrote into a certificate that nobody could verify.
- A usage guide (`USAGE.md`) and three examples whose output is tested, in place of
  `validate.cpp`, whose verifier accepted every signature.
- Known hazards, now in the README; the code is as it was: "A valid chain is no proof of
  possession." It joins "No revocation", "Chain building compares names byte for byte",
  "Wildcards and public suffixes" and "Time is the caller's".
- `verify_chain`, `match_host` and `check_name_constraints` are `[[nodiscard]]`: a dropped
  answer is a certificate nobody checked.
- New: a DER writer (`der_writer.hpp`, `der::writer`) and `issue` (`issue.hpp`), which
  writes one profile, the self-signed TLS server leaf of decision 0108 item 18, with the
  caller's signer, SubjectPublicKeyInfo (`p256_spki`) and key identifier; `leaf_bound`
  sizes its buffer. Both throw (decision 0096): `out_of_space`, `invalid_argument`.
  Fuzzed by `x509_write_fuzz` (write, then parse, every field equal).

- Removed `decode_ecdsa_signature`: nothing outside its tests called it. The verifier
  hands crypto the DER signature, and crypto decodes it strictly.
- Other implementations' tests (`surveys/x509.md`, 2026-12-13): its 27 gaps closed, each
  with a test named "(survey N)", and an RFC 5280 compliance matrix. Fixed: name
  attribute values are checked against their string type (`bad_string`); a version too
  large for 64 bits is `bad_version`; unique identifiers are checked as bit strings; a
  pathLenConstraint past 64 bits is no limit instead of an error (RFC 5280: 0..MAX); in
  a directoryName constraint, an RDN's attributes pair one to one (a repeated attribute
  no longer matches an RDN holding it once). New: `der::decode_bit_string`.
- Review fixes (`plan/reviews/2026-12-11-p10-crypto-x509.md`): excluded directoryName
  constraints no longer fail open; directory names compare per RFC 5280 7.1 (RFC 4518
  preparation for ASCII values, failing closed otherwise; decision 0046 amended, P10C-2).
  keyUsage with trailing zero bits is refused as non-DER (P10C-4); pathLenConstraint
  without cA is refused (P10C-5). Signatures in the tests are checked by vtr::crypto
  through the new `x509-crypto` verifier, cross-checked with OpenSSL (P10C-6).
  `reference_identity` copies the host name instead of viewing the caller's string
  (P10C-10). `verify_options::max_name_comparisons` bounds the name-constraint work
  (P10C-11). A self-issued leaf under name constraints is tested (P10C-13).

- Experimental, not reviewed for production use (decision 0045). New: a strict DER reader,
  X.509 v3 certificate parsing (RFC 5280 profile of decision 0046), path validation to
  caller-supplied trust anchors with signatures through a caller's verifier, name
  constraints, and server identity checks (RFC 9525). Validated with generated
  certificates, OpenSSL-verified signatures and the x509-limbo suite.
