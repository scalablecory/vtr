# X.509: behaviour checklist from other implementations' tests

Scope: `x509` (`libraries/security/x509/`) and `x509-crypto`, as the TLS client uses them
to authenticate a server (`tls/authenticate.hpp`), under the profile of decision 0046
(algorithms from decision 0045). This is the behaviour checklist of `plan/rules.md`
"External test evidence", rule 1: the behaviours the established implementations test,
deduplicated, each set against our own tests. It sits beside the compliance matrices; RFC
5280 has no matrix of its own yet. 2026-12-13.

Sources, read at these commits (test names, data names and comments only; rule 4: the
ideas are taken, no test code or vectors are copied):

- BoringSSL (`google/boringssl` a6b31b98e6b8b0760021cfbfc6a4518965346ee8):
  `crypto/x509/x509_test.cc`; `pki/verify_certificate_chain_unittest.cc` and its
  `testdata/verify_certificate_chain_unittest/` case names, `pki/name_constraints_unittest.cc`,
  `pki/verify_name_match_unittest.cc`, `pki/parsed_certificate_unittest.cc`,
  `pki/path_builder_unittest.cc`. Written "BSSL" below.
- rustls-webpki (`rustls/webpki` 7b4e6fc5025a6b8b2062291aeb67c962307fa56b): `tests/`
  (`integration.rs`, `tls_server_certs.rs`, `client_auth.rs`, `signatures.rs`,
  `cert_v1_unsupported.rs`, `cert_without_extensions.rs`) and the unit tests in
  `src/verify_cert.rs`, `src/der.rs`, `src/time.rs`, `src/subject_name/`. "webpki".
- OpenSSL (`openssl/openssl` 84f4b459b43fd870f304a3b5b678da50790f372d):
  `test/verify_extra_test.c`, `test/v3nametest.c`, `test/certs/setup.sh` and the case
  descriptions in `test/recipes/25-test_verify.t`. "OSSL".
- s2n-tls (`aws/s2n-tls` 0fc5c501efaa99055fcb31367a13009934f3474e):
  `tests/unit/s2n_x509_validator_test.c`,
  `tests/unit/s2n_x509_validator_certificate_signatures_test.c`. "s2n".
- Go (`golang/go` 8b66a5f5102d116d51deb9fcf0619e908ec192ac): `src/crypto/x509/verify_test.go`,
  `name_constraints_test.go`, `x509_test.go`, `parser_test.go`. "Go".
- x509-limbo (C2SP, 068418658109075319b041766881190bc9e0c813, the commit
  `x509_limbo_test` runs): cited where one of its case ids clearly tests the behaviour.
  "covered (limbo)" means the case runs in `x509_limbo_test` and passes; a case that
  `limbo.txt` skips does not count as coverage.

Our tests are the `TEST_CASE` names of `x509_der_test`, `x509_certificate_test`,
`x509_hostname_test`, `x509_path_test`, `x509_limbo_test` and `x509_crypto_verifier_test`
(`libraries/security/x509-crypto/tests/verifier_test.cpp`). A row is `covered` only where
a named test checks that behaviour. It is `out of scope` where decisions 0045 or 0046
leave the feature out. It is `gap` where nothing of ours checks it, which includes
behaviours the profile decides but that only a skipped limbo case touches.

Counts: 144 rows. 107 covered (6 of them only by limbo), 10 out of scope, 27 gaps.

## DER (X.690)

| # | Behaviour | Seen in | Status | Our test |
|---|---|---|---|---|
| 1 | Definite lengths in their minimal form: short form below 128, no leading zero octet in long form | BSSL BER; webpki read_tag_and_get_value_limited_non_canonical, der_encode_length | covered | "der: short and long length forms"; "der: non-minimal lengths are refused" |
| 2 | Indefinite lengths and more than four length octets are refused | BSSL BER; webpki read_tag_and_get_value_limited_limits | covered | "der: indefinite and oversized lengths are refused" |
| 3 | An element that runs past its container, and every truncation of a certificate, is refused | BSSL TestFromBuffer, TestFailedParseFromBuffer; s2n "alter a random byte" | covered | "der: an element past its container is truncated"; "certificate: every truncation of a certificate is refused" |
| 4 | The high-tag-number form is refused | BSSL BER (tags must be minimal); webpki read_tag_and_get_value_limited_high_form | covered | "der: the high-tag-number form is refused" |
| 5 | A constructed encoding of a primitive type (a constructed string) is refused | BSSL BER | covered | "der: read, enter and finish check tags and trailing data" |
| 6 | Data after the certificate is refused | BSSL TrailingDataX509, TestFromBufferWithTrailingData; s2n "Test one trailing byte in cert validator" | covered | "certificate: trailing data after the certificate is refused" |
| 7 | INTEGERs are minimal and non-empty (serial numbers included) | BSSL SerialNotMinimal, SerialNumberZeroPadded; webpki test_small_nonnegative_integer | covered | "der: integer encodings must be minimal and non-empty"; "der: to_u64 takes non-negative values that fit" |
| 8 | BOOLEAN TRUE is 0xff only; 0x01 and other lengths are refused | BSSL VerifyUnusualTBSCert (non-canonical TRUE in critical); webpki test_optional_boolean | covered | "der: booleans are 0x00 or 0xff" |
| 9 | An Extension whose critical field is an explicit FALSE (a DEFAULT encoded) is refused | BSSL VerifyUnusualTBSCert ("A FALSE critical bit is encoded instead of omitted") | gap | |
| 10 | basicConstraints with an explicit cA FALSE is refused | BSSL BasicConstraintsCaFalse | covered | "certificate: basicConstraints with an explicit FALSE is not DER" |
| 11 | NULL has no content; OBJECT IDENTIFIERs are non-empty, minimal and terminated | webpki oid_decoding; Go TestLargeOID | covered | "der: null has no content"; "der: object identifiers are minimal and terminated" |
| 12 | BIT STRING: unused bits at most 7, padding bits zero, an empty string has zero unused bits | BSSL BER (padding bits); webpki misencoded_bit_string_flags, mispadded_bit_string_flags, empty_bit_string_flags | covered | "der: bit strings have zero unused bits of at most 7" |
| 13 | The certificate's signatureValue BIT STRING has zero unused bits | BSSL VerifyUnusedBits; Go TestASN1BitLength | gap | |
| 14 | keyUsage is a DER named bit list: no trailing zero bits or octets | webpki misencoded_bit_string_flags, valid_bit_string_flags; BSSL BadKeyUsage | covered | "certificate: keyUsage is DER, without trailing zero bits" |
| 15 | A Name with an empty RDN SET, or an RDN that is not a SET, is refused | BSSL verify_name_match FailOnEmptyRdn, FailOnRdnNotSet, FailOnAttributeTypeAndValueShort | gap | |
| 16 | Name attribute values are valid for their string type (PrintableString's character set, well-formed UTF-8, BMPString of even length without surrogates) | BSSL SubjectNotPrintableString, IssuerBadPrintableString, FailOnInvalidPrintableStringChars, FailOnBmpStringSurrogates; Go TestParseASN1String | gap | |

## Time

| # | Behaviour | Seen in | Status | Our test |
|---|---|---|---|---|
| 17 | UTCTime YY below 50 is 20YY, 50 and above 19YY | BSSL TestPrintUTCTIME; s2n ("The issues with 2050"); Go | covered | "der: UTCTime years before 50 are 20YY, from 50 19YY" |
| 18 | GeneralizedTime is accepted for any year, before 2050 too | Go; webpki | covered | "certificate: validity times in their RFC 5280 forms"; "der: GeneralizedTime with four-digit years" |
| 19 | Times end in Z, have seconds, carry no fraction; time-zone offsets are refused | BSSL Expiry (offsets refused by default); limbo rfc5280::validity::notbefore-fractional, notafter-fractional | covered | "der: times must end in Z with seconds and no fraction"; "certificate: validity times in their RFC 5280 forms" |
| 20 | Impossible dates and times are refused (29 February of a common year, month 13, hour 24, second 60) | webpki test_days_in_month, test_time_from_ymdhms_utc | covered | "der: impossible dates and times are refused" |
| 21 | Times before 1970 and far ahead (2038, 2250, 9999) convert without overflow | s2n (2038-01-01, 2250-01-01); webpki test_days_before_unix_epoch | covered | "der: days from civil dates"; "der: GeneralizedTime with four-digit years" |
| 22 | Only UTCTime and GeneralizedTime are read as times | Go | covered | "der: time reads only the two time types" |

## Certificate fields

| # | Behaviour | Seen in | Status | Our test |
|---|---|---|---|---|
| 23 | Version 3; version 1 only for a trust anchor; version 2 and an explicitly encoded v1 refused | webpki test_cert_v1_unsupported; BSSL V1ExplicitVersion, InvalidVersion; Go X509v1Intermediate; limbo webpki::v1-cert | covered | "certificate: version 1 only as a trust anchor"; "certificate: version 2, an explicit v1 and v1 with extensions are refused"; "path: version 1 is accepted for anchors only" |
| 24 | Unknown versions (the value 3 and above, or one too large for an integer) are refused | BSSL InvalidVersion | gap | |
| 25 | A v1 certificate with extensions is refused | BSSL InvalidVersion | covered | "certificate: version 2, an explicit v1 and v1 with extensions are refused" |
| 26 | issuerUniqueID and subjectUniqueID in a v3 certificate are accepted and ignored; in v1 refused | webpki read_ee_with_issuer_and_subject_unique_ids; BSSL VerifyUnusualTBSCert; Go TestParseUniqueID | gap | |
| 27 | Serial numbers positive and at most 20 octets (21 with the sign octet); zero and negative refused | webpki read_ee_with_neg_serial, read_ee_with_large_pos_serial; BSSL SerialNumberNegative, SerialNumber37BytesLong, SerialNumberZero; Go TestParseNegativeSerial, TestEmptySerialNumber; limbo rfc5280::serial::* | covered | "certificate: serial numbers are positive and at most 20 octets" |
| 28 | A trust anchor's serial number is not checked (roots with zero or negative serials) | webpki read_root_with_zero_serial, read_root_with_neg_serial | covered | "certificate: an anchor's serial number is not checked"; "path: an anchor with a zero serial anchors" |
| 29 | The TBS signature AlgorithmIdentifier equals the outer one, byte for byte | BSSL MismatchAlgorithms; Go TestMismatchedSignatureAlgorithm, TestSigAlgMismatch; limbo rfc5280::mismatching-signature-algorithm | covered | "certificate: the TBS signature algorithm must equal the outer one" |
| 30 | The issuer is non-empty; a CA's subject is non-empty; an empty subject needs a critical subjectAltName | BSSL SubjectBlankSubjectAltNameNotCritical; Go TestEmptySubject; limbo rfc5280::ee-empty-issuer, rfc5280::ca-empty-subject, rfc5280::san::noncritical-with-empty-subject | covered | "certificate: names must be non-empty where RFC 5280 requires" |
| 31 | A critical subjectAltName beside a non-empty subject is accepted (decision 0046) | limbo webpki::san::san-critical-with-nonempty-subject (skipped: limbo expects refusal) | gap | |

## Extensions

| # | Behaviour | Seen in | Status | Our test |
|---|---|---|---|---|
| 32 | An unknown critical extension is refused on the leaf, an intermediate or the anchor | webpki critical_extensions; BSSL target-unknown-critical-extension, intermediate-unknown-critical-extension, CriticalExtension; Go CriticalExtLeaf, CriticalExtIntermediate; OSSL "reject critical unknown extension"; limbo rfc5280::unknown-critical-extension-ee, -intermediate, -root | covered | "certificate: unknown critical extensions are refused, others ignored"; "path: an intermediate that does not parse is left out" |
| 33 | An unknown non-critical extension is ignored | BSSL intermediate-unknown-non-critical-extension; OSSL "accept non-critical unknown extension" | covered | "certificate: unknown critical extensions are refused, others ignored" |
| 34 | An unknown critical extension on a certificate outside the path does not fail the path | limbo rfc5280::unknown-critical-extension-unrelated-root, -unrelated-intermediate | covered (limbo) | limbo rfc5280::unknown-critical-extension-unrelated-root, -unrelated-intermediate |
| 35 | A repeated extension OID is refused | BSSL ExtensionsDuplicateKeyUsage; Go TestDuplicateExtensionsCert; limbo rfc5280::duplicate-extensions | covered | "certificate: duplicate extensions are refused" |
| 36 | A v3 certificate with no extensions field parses; an extensions field holding an empty SEQUENCE is refused | webpki cert_without_extensions_test, cert_with_empty_extensions_test; BSSL ExtensionsEmptySequence, VerifyUnusualTBSCert; Go TestOmitEmptyExtensions | gap | |
| 37 | Data after the Extensions SEQUENCE, or after the structure inside an extension's OCTET STRING, is refused | BSSL ExtensionsDataAfterSequence, SubjectAltNameTrailingData, BasicConstraintsUnconsumedData; Go TestParseExtensionTrailingData, TestParseCertificateExtensionTrailingData, TestParseAITrailingData | gap | |
| 38 | Parse limits (extensions, subjectAltName entries, nameConstraints subtrees) are errors at one over, never truncation | BSSL ManyNamesAndConstraints; webpki read_tag_and_get_value_limited_limits | covered | "certificate: the extension count limit is an error"; "certificate: the subjectAltName count limit is an error"; "certificate: the name-constraint subtree limit is an error" |
| 39 | An issuer needs basicConstraints, critical, with cA (intermediates and anchors) | BSSL intermediate-basic-constraints-ca-false, intermediate-basic-constraints-not-critical, intermediate-lacks-basic-constraints, root-lacks-basic-constraints, root-basic-constraints-ca-false; Go; OSSL "fail non-CA untrusted intermediate", "fail trusted non-ca root"; limbo rfc5280::intermediate-ca-without-ca-bit, root-missing-basic-constraints, root-non-critical-basic-constraints | covered | "path: issuers need critical basicConstraints with cA" |
| 40 | pathLenConstraint without cA is refused | BSSL BasicConstraintsPathLenButNotCa, target-has-pathlen-but-not-ca; Go TestMaxPathLenNotCA; OSSL "reject non-ca with pathlen:0 with strict flag" | covered | "certificate: basicConstraints with pathLenConstraint needs cA" |
| 41 | pathLenConstraint values past 0: 255, 256 and beyond, negative | BSSL BasicConstraintsPathlen255, BasicConstraintsPathlen256, BasicConstraintsNegativePath, BasicConstraintsPathTooLarge; Go TestParseCertificateNegativeMaxPathLength | gap | |
| 42 | pathLenConstraint counts the non-self-issued intermediates below; the leaf is not counted; a lower CA's larger pathLen does not lift the upper bound | BSSL violates-basic-constraints-pathlen-0, violates-pathlen-1-from-root, basic-constraints-pathlen-0-self-issued; OSSL test_pathlen_chain; Go TestMaxPathLen; limbo pathlen::* | covered | "path: pathLenConstraint counts the intermediates below"; "path: a self-issued intermediate does not count toward pathLen"; limbo pathlen::intermediate-pathlen-may-increase, pathlen::validation-ignores-pathlen-in-leaf, pathlen::self-issued-certs-pathlen |
| 43 | A certificate with cA TRUE is accepted as the leaf (decision 0046) | BSSL target-has-ca-basic-constraints, target-not-end-entity; limbo rfc5280::ca-as-leaf | covered | "path: a CA certificate is accepted as the leaf"; limbo rfc5280::ca-as-leaf |
| 44 | keyUsage has at least one bit set; keyCertSign needs cA | BSSL target-has-keycertsign-but-not-ca; limbo rfc5280::leaf-ku-keycertsign | covered | "certificate: keyUsage needs a bit set, and keyCertSign needs cA" |
| 45 | An issuer's keyUsage, when present, has keyCertSign (anchors too); an issuer without keyUsage passes | BSSL intermediate-lacks-signing-key-usage, root-lacks-keycertsign-key-usage, KeyUsageCertSign; webpki intermediate_without_key_cert_sign_rejected, intermediate_without_key_usage_accepted, trust_anchor_without_key_cert_sign_accepted (webpki accepts the anchor; we refuse); OSSL "fail trusted root excluding key usage KeyCertSign"; limbo rfc5280::ica-ku-keycertsign, rfc5280::root-inconsistent-ca-extensions | covered | "path: keyUsage of issuers needs keyCertSign"; limbo rfc5280::root-inconsistent-ca-extensions |
| 46 | The leaf's keyUsage, when present, has digitalSignature (an option) | webpki key_usage_digital_signature_accepted, key_usage_without_digital_signature_rejected; BSSL target-serverauth-various-keyusages | covered | "path: keyUsage of the leaf needs digitalSignature"; "path: the keyUsage required of the leaf is an option" |
| 47 | The leaf's extKeyUsage, when present, names the purpose (serverAuth); clientAuth alone is refused; both are accepted | webpki cert_with_serverauth_eku_rejected_for_client_auth, cert_with_both_ekus_accepted_for_client_auth; BSSL target-eku-clientauth, target-eku-many; Go EKULeaf, EKULeafValid; OSSL "fail server leaf purpose"; limbo rfc5280::eku::ee-wrong-eku | covered | "path: extKeyUsage of the leaf names the purpose; absent is accepted" |
| 48 | A leaf without extKeyUsage is accepted (decision 0046) | BSSL target-eku-none; webpki cert_with_no_eku_accepted_for_client_auth; limbo rfc5280::eku::ee-without-eku | covered | "path: extKeyUsage of the leaf names the purpose; absent is accepted"; limbo rfc5280::eku::ee-without-eku |
| 49 | anyExtendedKeyUsage alone on the leaf is refused | BSSL target-eku-any | covered | "path: extKeyUsage of the leaf names the purpose; absent is accepted" |
| 50 | anyExtendedKeyUsage beside serverAuth on the leaf is accepted (decision 0046) | limbo webpki::eku::ee-anyeku (skipped: limbo expects refusal) | gap | |
| 51 | A critical extKeyUsage on the leaf is accepted (decision 0046) | limbo webpki::eku::ee-critical-eku (skipped) | gap | |
| 52 | An empty extKeyUsage SEQUENCE is refused | webpki eku_fail_empty; limbo rfc5280::eku::ee-eku-empty | covered | "certificate: extKeyUsage purposes, and an empty one refused" |
| 53 | EKU chaining: an issuer's extKeyUsage, when present, names the purpose or anyExtendedKeyUsage; an unknown purpose alone refuses; no extKeyUsage passes | Go "invalid, serverAuth not nested", "valid, intermediate has no EKU", "invalid, intermediate has unknown EKU", "invalid, ladder"; BSSL intermediate-eku-clientauth, intermediate-eku-any-and-clientauth, root-eku-clientauth; OSSL purpose cases | covered | "path: extKeyUsage of issuers, if present, allows the purpose" |
| 54 | An anchor whose extKeyUsage names serverAuth anchors (decision 0046) | limbo webpki::eku::root-has-eku (skipped) | gap | |
| 55 | Netscape Server Gated Crypto in an intermediate's extKeyUsage stands for serverAuth | BSSL intermediate-eku-server-gated-crypto, ServerGatedCryptoEKUs | out of scope: decision 0046 accepts only the purpose or anyExtendedKeyUsage in an issuer; SGC is an unknown purpose and is refused, as row 53 tests | |
| 56 | An empty subjectAltName (no GeneralNames) is refused | BSSL SubjectAltNameGeneralNamesEmptySequence | covered | "certificate: subjectAltName dNSName syntax and iPAddress lengths" |
| 57 | subjectAltName dNSNames have the preferred name syntax: an underscore, an IP address, an empty name, a partial or inner wildcard make the certificate malformed | webpki invalid_subject_alt_names; Go TestEmptySANEntries, TestDomainNameValid; limbo rfc5280::san::underscore-dns, rfc5280::san::ip-in-dns, rfc5280::san::malformed | covered | "certificate: subjectAltName dNSName syntax and iPAddress lengths"; "hostname: presented DNS name syntax" |
| 58 | A non-ASCII dNSName (an IA5String outside ASCII, a U-label) is refused | BSSL SubjectAltNameDnsNotAscii; Go TestIA5SANEnforcement; limbo webpki::san::unicode-emoji-san, webpki::san::wildcard-embedded-ulabel-san | covered (limbo) | limbo webpki::san::unicode-emoji-san, webpki::san::wildcard-embedded-ulabel-san |
| 59 | An iPAddress SAN is 4 or 16 octets | BSSL SubjectAltNameBadIp | covered | "certificate: subjectAltName dNSName syntax and iPAddress lengths" |
| 60 | A subjectAltName of only email and URI entries parses and matches no host | webpki list_uri_names, mixed_san_types; s2n "SAN URI callback is invoked" | covered | "hostname: no subjectAltName means no match, whatever the common name" |
| 61 | nameConstraints only in a CA, critical or not | limbo rfc5280::nc::not-allowed-in-ee-critical, -noncritical | covered | "certificate: nameConstraints only in CAs, well formed" |
| 62 | Malformed nameConstraints are refused: an empty permitted or excluded list, neither, minimum or maximum present, a leading-dot or wildcard dNSName, a non-prefix or wrong-length IP mask | BSSL FailsOnEmptyPermitted, FailsOnNoPermittedAndExcluded, FailsOnGeneralSubtreeWithMinimum, IPAddressesFailOnInvalidMaskNotContiguous, DNSNamesFailOnInvalidIA5String, NameConstraintsBadIp; Go TestBadIPMask, TestAdditionFieldsInGeneralSubtree, TestEmptyNameConstraints; webpki empty_name_constraint_sequences_rejected; limbo rfc5280::nc::invalid-dnsname-leading-period, invalid-dnsname-wildcard, invalid-ipv4-address, invalid-ipv6-address | covered | "certificate: nameConstraints only in CAs, well formed" |
| 63 | A non-critical nameConstraints is applied (decision 0046) | limbo webpki::nc::permitted-dns-match-noncritical | covered | "path: name constraints over the leaf's names" (nc_dns_noncritical) |
| 64 | authorityKeyIdentifier and subjectKeyIdentifier are not critical | Go TestRejectCriticalAKI, TestRejectCriticalSKI; limbo rfc5280::aki::critical-aki, rfc5280::ski::critical-ski | covered | "certificate: key identifier extensions must not be critical" |
| 65 | authorityKeyIdentifier carries a keyIdentifier | limbo webpki::aki::root-with-aki-missing-keyidentifier | covered | "certificate: authorityKeyIdentifier must carry a keyIdentifier" |
| 66 | authorityCertIssuer and authorityCertSerialNumber in authorityKeyIdentifier are accepted | limbo webpki::aki::root-with-aki-authoritycertissuer, -authoritycertserialnumber (run); -all-fields (skipped) | covered (limbo) | limbo webpki::aki::root-with-aki-authoritycertissuer, webpki::aki::root-with-aki-authoritycertserialnumber |
| 67 | authorityInfoAccess is non-critical and well formed | Go TestRejectCriticalAIA, TestParseAITrailingData; limbo rfc5280::ee-aia, rfc5280::ee-critical-aia-invalid, webpki::malformed-aia | covered | "certificate: authorityInfoAccess is checked for structure" |
| 68 | Certificate policies, policy mappings, policyConstraints and inhibitAnyPolicy are processed | BSSL policies-*, policy-mappings-*, Policy; Go TestPoliciesValid, TestInvalidPolicyWithAnyKeyUsage; OSSL "Certificate policy", "Bad certificate policy"; limbo rfc5280::pc::ica-noncritical-pc (skipped) | out of scope: decision 0046 (no policy processing; a critical policy extension is an unknown critical extension, row 32) | |
| 69 | Revocation: CRLs, OCSP, CRL distribution points | BSSL TestCRL, CRLScope*; s2n OCSP cases; OSSL CRL cases; limbo rfc5280::crl::* (skipped) | out of scope: decision 0046 (no revocation) | |

## Algorithms and keys

| # | Behaviour | Seen in | Status | Our test |
|---|---|---|---|---|
| 70 | Every signature algorithm of the profile verifies: ECDSA P-256 and P-384, Ed25519, PKCS#1 v1.5 and PSS with SHA-256/384/512; mixed RSA and EC chains | webpki signatures.rs (ed25519, ecdsa_*, rsa_pkcs1_*); Go TestECDSA, TestRSAPSSSelfSigned, TestEd25519SelfSigned; OSSL "accept mixed RSA/ECC chain" | covered | "path: every signature algorithm of the profile verifies"; "x509-crypto: every signature algorithm of the profile verifies" |
| 71 | ECDSA with the other hash of the profile: a P-384 key with SHA-256, a P-256 key with SHA-384 | webpki ecdsa_p256_sha384, ecdsa_p384_sha256 | covered | "x509-crypto: every signature algorithm of the profile verifies" (leaf_p384_sha256, leaf_p256_sha384) |
| 72 | A key is not used for a signature algorithm of another family | webpki ecdsa_p384_key_rejected_by_other_algorithms, rsa_2048_key_rejected_by_other_algorithms | covered | "path: a key that cannot make the signature's algorithm is bad_signature"; "x509-crypto: a signature checked as another algorithm is refused" |
| 73 | A wrong signature, a changed TBS byte or a changed signature byte is refused | BSSL target-wrong-signature, intermediate-and-target-wrong-signature; s2n "flip a byte right in the middle of the cert"; OSSL "fail wrong intermediate CA key", "fail wrong root key" | covered | "path: a wrong signature is bad_signature"; "x509-crypto: a changed byte of the signed part or of the signature is refused"; "x509-crypto: another key's signature is refused" |
| 74 | SHA-1 and MD5 signatures (sha1WithRSAEncryption, ecdsa-with-SHA1, md5WithRSAEncryption) fail on the leaf and on intermediates | BSSL SHA1Signatures, target-signed-with-sha1, intermediate-signed-with-sha1; Go TestSHA1, TestMD5; s2n "does not trust a SHA-1 signature in a certificate chain"; OSSL md5 auth-level cases | gap | |
| 75 | An anchor's own signature is not checked: a root self-signed with SHA-1 (or another unsupported algorithm) still anchors | s2n "ignores a SHA-1 signature on a root certificate"; OSSL "accept md5 self-signed TA at auth level 2" | gap | |
| 76 | RSA moduli below 2048 bits, or not a multiple of 8 bits, are refused where used | BSSL target-has-512bit-rsa-key, target-signed-by-512bit-rsa; OSSL "reject RSA 768 leaf at auth level 1"; limbo webpki::forbidden-weak-rsa-in-leaf, webpki::forbidden-weak-rsa-key-in-root, webpki::forbidden-rsa-key-not-divisible-by-8-in-leaf, webpki::forbidden-rsa-not-divisible-by-8-in-root | covered | "certificate: algorithms outside the profile parse as unsupported"; "path: unsupported algorithms where they are used"; limbo |
| 77 | RSA moduli above 4096 bits are unsupported | webpki rsa_pkcs1_2048_8192_* (webpki accepts to 8192) | gap | |
| 78 | P-192, DSA, explicit curve parameters and compressed points are refused where used | limbo webpki::forbidden-p192-leaf, -root, webpki::forbidden-dsa-leaf, -root, webpki::explicit-curve; OSSL "reject explicit curve leaf with named curve intermediate"; Go TestParseCertificateWithDsaPublicKey | covered | "certificate: algorithms outside the profile parse as unsupported"; "path: unsupported algorithms where they are used"; limbo |
| 79 | P-521 keys and ecdsa-with-SHA512 | webpki ecdsa_p521_*; Go | out of scope: decision 0045's algorithm set (parse as unsupported, row 78's path) | |
| 80 | An EC point of the wrong length is refused | Go TestParsePublicKeyECDSATrailingData; BSSL intermediate-invalid-spki | covered | "certificate: wrong parameters of known algorithms are refused" |
| 81 | An EC public key not on its curve is refused by the verifier | BSSL intermediate-invalid-spki | gap | |
| 82 | PKCS#1 v1.5 signature AlgorithmIdentifiers carry NULL parameters; an Ed25519 key has none | BSSL AlgorithmParameters (accepts absent for RSA); Go TestRSAMissingNULLParameters, TestSignatureAlgorithmParameters; webpki sanofi_rsa_signature_with_absent_algorithm_params (accepts absent) | covered | "certificate: wrong parameters of known algorithms are refused" |
| 83 | ECDSA and Ed25519 signature AlgorithmIdentifiers with NULL parameters are refused; an rsaEncryption key without NULL parameters is refused | BSSL AlgorithmParameters ("P-256 parameters should be omitted, but we accept NULL ones"), VerifyUnusualTBSCert; Go TestSignatureAlgorithmParameters | gap | |
| 84 | RSASSA-PSS: a salt other than the hash length parses as unsupported; an explicit trailerField is refused | BSSL TestPSSBadParameters; Go TestRSAPSAParameters | covered | "certificate: algorithms outside the profile parse as unsupported"; "certificate: wrong parameters of known algorithms are refused" |
| 85 | RSASSA-PSS: the SHA-1 default hash (an absent hashAlgorithm) and an MGF1 hash other than the hash are unsupported; hash parameters NULL or absent are both accepted | BSSL TestPSS, TestPSSBadParameters; Go TestAcceptablePSSParametersEncodings | gap | |
| 86 | RSASSA-PSS public keys (id-RSASSA-PSS SubjectPublicKeyInfo) | OSSL "CA producing regular PKCS#1 v1.5 signature with PSA-PSS key" | out of scope: decision 0046 | |
| 87 | ML-DSA keys and signatures | BSSL TestMLDSA65; Go TestMLDSA; limbo rfc9881::* (skipped) | out of scope: decision 0045's algorithm set | |
| 88 | An ECDSA signature value is a DER SEQUENCE of two positive minimal INTEGERs that fit the curve | Go; BSSL | covered | "certificate: ECDSA signatures convert to r \|\| s" |
| 89 | A verifier built for some algorithms verifies nothing else | webpki (algorithm lists passed per call) | covered | "x509-crypto: a verifier built for P-256 verifies nothing else" |

## Host names (RFC 9525)

| # | Behaviour | Seen in | Status | Our test |
|---|---|---|---|---|
| 90 | DNS names match exactly, ASCII without case | Go MixedCase, TestMatchHostnames; webpki presented_matches_reference_test; limbo webpki::san::exact-dns-san, webpki::san::mismatch-domain-san | covered | "hostname: exact names match without case" |
| 91 | A reference with a trailing dot matches a name without one; a presented name with a trailing dot is malformed | Go "Valid (fqdn)"; webpki presented_matches_reference_test | covered | "hostname: reference identities"; "hostname: presented DNS name syntax" |
| 92 | A wildcard only as the whole leftmost label: "f*", "*f", "xn--*", inner and double wildcards are malformed | webpki presented_matches_reference_test; OSSL v3nametest ("*www.example.com"); limbo webpki::san::wildcard-embedded-leftmost-san, webpki::san::wildcard-not-in-leftmost-san | covered | "hostname: wildcards only as the whole leftmost label"; "certificate: subjectAltName dNSName syntax and iPAddress lengths" |
| 93 | A wildcard matches exactly one non-empty label: not the parent, not two labels, not an empty label | webpki presented_matches_reference_test; Go TestValidHostname; OSSL v3nametest ("*.www.example.com" against ".www.example.com"); limbo webpki::san::wildcard-match-across-labels-san, webpki::san::mismatch-apex-subdomain-san, webpki::san::leftmost-wildcard-san | covered | "hostname: a wildcard matches exactly one label"; "hostname: the leaf's DNS names" |
| 94 | A bare "*" and "*.tld" match nothing | Go TestVerifyBareWildcard; webpki ("*.org"); limbo webpki::san::san-wildcard-only, webpki::san::san-wildcard-only-tld, webpki::san::public-suffix-wildcard-san | covered | "hostname: a wildcard over fewer than two labels matches nothing"; "hostname: wildcards over a top-level domain match nothing" |
| 95 | A wildcard over a multi-label public suffix ("*.co.uk") is refused | limbo webpki::san::public-suffix-multi-label-wildcard-san (skipped) | out of scope: decision 0046 (no public suffix list) | |
| 96 | A-labels compare as ASCII; a wildcard may stand for an A-label | OSSL v3nametest ("*.example.com" against "xn--rger-koa.example.com", "*.xn--bar.com"); webpki xn-- rows | covered | "hostname: exact names match without case"; "hostname: a wildcard matches exactly one label" |
| 97 | A U-label (non-ASCII) reference identity is refused; the caller converts to A-labels | webpki (DnsName is ASCII only); Go TestSystemVerifyInvalidUTF8DNSName | gap | |
| 98 | An embedded NUL or control character in a presented dNSName or in the reference identity is refused (the null-prefix attack) | OSSL test_vpm_copy_string_nul_term, "Name constraints URI with embedded NUL"; webpki presented_names_escape_control_characters | gap | |
| 99 | Labels of at most 63 octets, names of at most 253; an all-numeric last label is not a DNS name | Go TestDomainNameValid; webpki is_valid_dns_id | covered | "hostname: presented DNS name syntax"; "hostname: a reference identity outlives the caller's string" |
| 100 | The subject common name is never a host name, with or without a subjectAltName | BSSL CommonNameFallback (X509_CHECK_FLAG_NEVER_CHECK_SUBJECT); Go IgnoreCNWithSANs, ValidCN; s2n "Name matches CN on certificate"; OSSL v3nametest ("set CN"); limbo webpki::san::no-san | covered | "hostname: no subjectAltName means no match, whatever the common name"; "path: the reference identity is checked against the leaf" |
| 101 | An IP reference matches iPAddress entries only (IPv4 and IPv6, in any text form), never a dNSName | Go TestVerifyHostnameIPAddresses, IPMissing, TestMatchIP; webpki test_presented_id_matches_reference_id; s2n "matches the IPv6 address"; limbo webpki::san::exact-localhost-ip-san | covered | "hostname: the leaf's IP addresses, never as DNS names" |
| 102 | An IPv4-mapped IPv6 reference does not match an IPv4 entry | Go TestIPv4MappedIPsParse | covered | "hostname: the leaf's IP addresses, never as DNS names" |
| 103 | IP literal syntax: leading zeros, hexadecimal, short forms, too many groups and zone IDs are refused | BSSL ParseIPAddress; OSSL yolo_ip_validation | covered | "hostname: IPv4 literals"; "hostname: IPv6 literals" |
| 104 | Host-name mismatch fails a valid path; no identity skips the check | Go HostnameMismatch; s2n "No connection server name supplied" | covered | "path: the reference identity is checked against the leaf" |

## Path building

| # | Behaviour | Seen in | Status | Our test |
|---|---|---|---|---|
| 105 | Intermediates in any order, with extra certificates | BSSL TestCertIssuerOrdering; Go "valid, full chain"; OSSL "accept 2-level chain" | covered | "path: intermediates in any order, with extras" |
| 106 | A missing intermediate or untrusted root is unknown_issuer; a root the peer sends is not trusted for being sent | Go MissingIntermediate, RootInIntermediates; BSSL incorrect-trust-anchor; OSSL "fail untrusted partial chain"; limbo rfc5280::chain-untrusted-root, webpki::cryptographydotio-chain-missing-intermediate | covered | "path: a missing intermediate or anchor is unknown_issuer" |
| 107 | An empty chain, and an empty trust store, are refused | s2n "Validator fails if cert chain is empty", "test empty trust store"; Go TestVerifyEmptyCertificate | covered | "path: an empty chain is refused"; "path: a missing intermediate or anchor is unknown_issuer" |
| 108 | A trust anchor is preferred over the peer's copy of it | OSSL "accept trusted-first path"; BSSL TrustedFirst | covered | "path: anchors are tried before the peer's copy of them" |
| 109 | Backtracking: an expired, wrongly signed or EKU-refused candidate does not hide another path | BSSL TestBacktracking, TestMultipleRootMatchesOnlyOneWorks; Go "all paths", "ignore invalid EKU path"; OSSL test_alt_chains_cert_forgery; limbo pathological::multiple-chains-expired-intermediate, rfc5280::nc::nc-forbids-alternate-chain-ica | covered | "path: a failed candidate does not hide another path" |
| 110 | The error of the deepest attempt is the one reported | BSSL TestOnlyPartialPathResult, TestTwoPartialPathResults | covered | "path: the error reported is the deepest attempt's" |
| 111 | Candidates whose subjectKeyIdentifier matches the child's authorityKeyIdentifier are tried first | BSSL KeyIdPrioritization, TrustAndKeyIdPrioritization | covered | "path: matching key identifiers are tried first" |
| 112 | An issuer whose subjectKeyIdentifier differs from the child's authorityKeyIdentifier is still tried, the key identifiers being hints (decision 0046; OpenSSL and BoringSSL refuse) | BSSL AKIDAndSKIDMatch; limbo webpki::aki::root-with-aki-ski-mismatch (skipped) | gap | |
| 113 | Non-self-issued certificates from the peer need an authorityKeyIdentifier; CAs need a subjectKeyIdentifier; an anchor is trusted as configured | Go AKIDNoSKID, TestNoAuthorityKeyIdInSelfSignedCert, TestAuthKeyIdOptional; OSSL "reject X25519 EE cert in strict mode since AKID is missing"; limbo rfc5280::aki::leaf-missing-aki, intermediate-missing-aki, self-signed-root-missing-aki, rfc5280::ski::root-missing-ski, intermediate-missing-ski | covered | "path: key identifiers RFC 5280 requires" |
| 114 | A cross-signed root and a key rollover through a self-issued certificate build | BSSL key-rollover, TestRolloverOnlyOldRootTrusted, TestRolloverBothRootsTrusted; OSSL "accept rollover chain through untrusted transition cert"; limbo cve::cve-2024-0567 | covered | "path: matching key identifiers are tried first"; "path: key identifiers RFC 5280 requires" (root_cross); limbo cve::cve-2024-0567 |
| 115 | A trust anchor that is not self-signed (an intermediate or cross-sign in the store) ends the path, with its validity checked | BSSL non-self-signed-root, Expiry (partial chain); OSSL "accept trusted partial chain", "reject expired trusted partial chain" | covered | "path: key identifiers RFC 5280 requires" (root_cross_no_aki); "path: the validity of intermediates and anchors" |
| 116 | A self-signed leaf trusted directly validates; untrusted it is unknown_issuer | BSSL TargetIsSelfSignedTrustAnchor, TestEndEntityIsTrustRoot; Go LeafInRoots; OSSL "accept last-resort direct leaf match", "accept trusted self-signed EE cert with key usage keyCertSign also when strict" | covered | "path: a self-signed certificate trusted directly" |
| 117 | A leaf that is not self-signed, configured as a trust anchor (pinning), has a defined and tested result | BSSL TargetHasNameAndSpkiOfTrustAnchor, TargetWithSameNameAsTrustAnchorFails; Go LeafInRootsInvalid | gap | |
| 118 | Root and intermediate (or CA and leaf) swapped in the chain fail | OSSL "fail Ed25519 CA and EE certs swapped"; limbo rfc5280::root-and-intermediate-swapped | covered (limbo) | limbo rfc5280::root-and-intermediate-swapped |
| 119 | A cycle of intermediates, and repeated copies of one, end the search within its budget | Go "ignore cross-sig loops"; BSSL TestReturnsPartialPathEndedByLoopChecker, TestDuplicateIntermediates, TestDuplicateIntermediateAndRoot; limbo pathological::intermediate-cycle-distinct-cas, -same-logical-ca, -distinct-cas-max-depth | covered | "path: the signature budget ends a search through a loop"; limbo pathological::intermediate-cycle-* |
| 120 | Many candidates with the same subject (fan-out) are bounded by a signature-check budget | Go TestPathologicalChains; BSSL TestIterationLimit, ExploreAllPathsWithIterationLimit; webpki test_too_many_signatures, test_too_many_path_calls, test_too_many_intermediates_examined; limbo pathological::pathological-chain-* | covered | "path: the signature budget ends a search through a loop"; limbo pathological::pathological-chain-same-subject-distinct-key and three more |
| 121 | A maximum number of intermediates; self-issued ones not counted | BSSL TestDepthLimit, TestDepthLimitMultiplePaths; webpki longest_allowed_path, path_too_long; OSSL "reject chain with verify_depth 0", "accept chain with verify_depth 1"; limbo pathlen::max-chain-depth-* | covered | "path: max_intermediates bounds the path" |
| 122 | More certificates in the peer's message than the workspace holds is an error | s2n "make sure max depth is honored on the read" | covered | "path: more certificates than the workspace holds" |
| 123 | A peer intermediate that does not parse is left out; a leaf that does not parse fails | s2n "certs after the leaf cert can have an arbitrary number of trailing bytes" (s2n accepts); BSSL InvalidExtensions | covered | "path: an intermediate that does not parse is left out" |
| 124 | Issuer to subject names compared byte for byte: a difference in case or string type does not chain | BSSL issuer-and-subject-not-byte-for-byte-equal (BoringSSL normalizes and accepts); BSSL verify_name_match | out of scope: decision 0046 (no RFC 4518 in chain building; fails closed) | |

## Validity, name constraints

| # | Behaviour | Seen in | Status | Our test |
|---|---|---|---|---|
| 125 | The leaf's validity is inclusive at both ends; one second outside fails | Go Expired; BSSL expired-target; OSSL "Certificate valid at time ..."; limbo rfc5280::validity::notbefore-exact, notafter-exact, expired-1-second, not-yet-valid-1-second | covered | "path: the leaf's validity period, inclusive at both ends" |
| 126 | Intermediates' and the anchor's validity is checked | BSSL expired-intermediate, expired-root; OSSL "reject expired trusted root"; limbo rfc5280::validity::expired-root, expired-intermediate | covered | "path: the validity of intermediates and anchors" |
| 127 | dNSName constraints: the name and names with more labels on the left; label boundaries; no case | BSSL DNSNames, DNSNamesExcludeOnly; Go TestConstraintCases; webpki presented_matches_constraint_test; OSSL "Name Constraints hostname excluded", "Name constraints nested DNS name not permitted 1"; limbo rfc5280::nc::permitted-dns-match, excluded-dns-match and the BetterTLS subset | covered | "path: name constraints over the leaf's names" |
| 128 | An empty-string dNSName constraint covers every DNS name (exclude all, permit all) | BSSL DNSNamesExcludeAll; Go TestConstraintCases | gap | |
| 129 | A wildcard SAN is refused if it could name an excluded host, and accepted under a permitted parent | webpki wildcard_san_rejected_if_could_match_excluded_subtree, wildcard_san_accepted_if_in_subtree; limbo rfc5280::nc::nc-forbids-dnsname-wildcard-san, webpki::nc::nc-permits-dns-san-pattern | covered | "path: name constraints over the leaf's names" (ncleaf_wildcard) |
| 130 | A wildcard SAN under a permitted subtree narrower than the wildcard ("*.example.com" under permitted "a.example.com") is refused | webpki wildcard_san_rejected_if_could_match_name_outside_permitted_subtree | gap | |
| 131 | iPAddress constraints, permitted and excluded, IPv4 and IPv6; an address of the other family is outside | BSSL IPAddresses, IPAddressesExcludeOnly; webpki ip4_address_san_*, ip6_address_san_*, ip46_mixed_address_san_allowed; limbo rfc5280::nc::permitted-ipv4-match, excluded-ipv6-match | covered | "path: name constraints over the leaf's names"; "path: name constraints with real signatures" |
| 132 | iPAddress constraint edge cases: host bits set in the constraint's address, /0 and /32 (/128) masks, an IPv4-mapped IPv6 constraint against an IPv4 address | BSSL IPAddressesNetmaskPermitSingleHost, IPAddressesNetmaskPermitAll, IPAddressesNetmaskPermitPrefixLen31, IPAddressesMapped; Go TestNameConstraintIPNonZeroHostBits | gap | |
| 133 | directoryName constraints over the subject and directoryName SANs, compared per RFC 5280 7.1 (case, string type, spaces), failing closed outside ASCII | BSSL DirectoryNames, CaseInsensitivity, CollapseWhitespace, NormalizableTypesAreEqual, UnicodeConversionsAreEqual; limbo rfc5280::nc::permitted-dn-match, excluded-dn-match | covered | "path: name constraints over the leaf's names" |
| 134 | Multi-valued RDNs in directoryName constraints: an extra or duplicated attribute does not match; order within the RDN does not matter | BSSL ExtraAttrDoesNotMatch, DupeAttrDoesNotMatch, ExtraRdnDoesNotMatch | gap | |
| 135 | A name in both a permitted and an excluded subtree is excluded | limbo rfc5280::nc::excluded-match-permitted-and-excluded | covered (limbo) | limbo rfc5280::nc::excluded-match-permitted-and-excluded |
| 136 | Constraints of several CAs all apply; a lower CA cannot widen a higher one's permitted subtree | Go "MultipleConstraints"; limbo rfc5280::nc::restrictive-permits-in-intermediates-narrows, -widens | covered (limbo) | limbo rfc5280::nc::restrictive-permits-in-intermediates-narrows, -widens |
| 137 | A CA's constraints apply to the intermediates below it, and the anchor's to the whole path | limbo rfc5280::nc::intermediate-with-san-rejected-by-intermediate-nc, -by-root-nc | covered | "path: name constraints apply to intermediates below the CA"; limbo |
| 138 | A self-issued intermediate is exempt; a self-issued leaf is constrained | limbo rfc5280::nc::permitted-self-issued, excluded-self-issued-leaf | covered | "path: name constraints over the leaf's names" (ncleaf_self_issued); limbo |
| 139 | A constraint of a type the certificate has no name of has no effect | webpki we_ignore_constraints_on_names_that_do_not_appear_in_cert; limbo rfc5280::nc::permitted-different-constraint-type, excluded-different-constraint-type | covered | "path: name constraints over the leaf's names" (nc_dns_permitted with an IP SAN) |
| 140 | A constraint of a type not evaluated (rfc822Name, URI, otherName, x400Address, ediPartyName, registeredID) refuses a certificate with a SAN of that type and is otherwise inert | BSSL OtherNamesInPermitted, URIsInExcluded, X400AddresssInPermitted, EdiPartyNamesInExcluded, RegisteredIDsInPermitted; webpki reject_constraints_on_unimplemented_names; OSSL "CVE-2022-4203 type confusion test", "Name constraints bad othername name constraint"; limbo rfc5280::nc::nc-forbids-othername, nc-forbids-othername-noop, nc-permits-uri-host-rejects-subdomain | covered | "path: name constraints over the leaf's names" (nc_email_excluded); limbo |
| 141 | rfc822Name constraints and email identities evaluated | BSSL Rfc822Names*; Go TestRFC2821Parsing; OSSL "Name Constraints email address not permitted"; limbo rfc5280::nc::nc-permits-email-* (skipped) | out of scope: decision 0046 (no client identities by email; row 140 refuses such SANs) | |
| 142 | DNS constraints applied to the subject common name of a leaf without a subjectAltName | BSSL CommonNameAndNameConstraints; OSSL "Name Constraints CN hostname not checked by default", "Name Constraints CNs permitted - no SAN extension"; webpki we_incorrectly_ignore_name_constraints_on_name_in_subject | out of scope: decision 0046 (the common name is never a host name, row 100, so a constraint over it protects nothing) | |
| 143 | Name-constraint work is bounded over the whole search | BSSL ManyNamesAndConstraints; OSSL "Too many names and constraints to check (1)"; webpki name_constraint_budget; limbo pathological::nc-dos-1, -2, -3 | covered | "path: max_name_comparisons bounds the name-constraint work"; limbo pathological::nc-dos-* |
| 144 | Every verification error maps to a TLS alert | s2n (error codes); BSSL TestVerifyErrorMapping | covered | "certificate: every error maps to a TLS alert" |
