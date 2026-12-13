# RFC 8446: behaviours other implementations test

The behaviour checklist for `tls` that `plan/rules.md` "External test evidence" (rule 1)
asks for. It lists the TLS 1.3 behaviours the test suites of five established
implementations check, deduplicated, with the test of ours that covers each. It sits
beside the requirement matrix `rfc8446.md`; where a row restates a matrix row, the test
named is the same. 2026-12-13.

Sources read, at these commits:

- BoringSSL `google/boringssl` main `a6b31b98e6b8b0760021cfbfc6a4518965346ee8`: the BoGo
  runner (`ssl/test/runner/basic_tests.go`, `tls13_tests.go`, `extension_tests.go`,
  `key_update_tests.go`, `resumption_tests.go`, `change_cipher_spec_tests.go`,
  `curve_tests.go`, `version_tests.go`, `state_machine_tests.go`,
  `signature_algorithm_tests.go`, `cipher_suite_tests.go`, `export_tests.go`,
  `certificate_tests.go`). Rows name BoGo tests.
- rustls `rustls/rustls` main `96b105bced9febea2b8cf08c729e3c2fb0e019d9`:
  `rustls-test/tests/api/{api,io,kx,resume}.rs`, `rustls/src/{client,server}/test.rs`,
  `bogo/config.json.in` (its expected BoGo failures).
- OpenSSL `openssl/openssl` master `84f4b459b43fd870f304a3b5b678da50790f372d`:
  the TLSProxy recipes `test/recipes/70-test_{sslrecords,tls13hrr,tls13psk,key_share,
  sslversions,tls13alerts,tls13cookie,sslextension,sslsigalgs,tls13kexmodes}.t`,
  `test/recordlentest.c`, `test/tls13ccstest.c`, `test/sslapitest.c` (TLS 1.3 parts).
- s2n-tls `aws/s2n-tls` main `0fc5c501efaa99055fcb31367a13009934f3474e`:
  `tests/unit/s2n_tls13_*`, `s2n_client_hello*`, `s2n_server_hello*`, `s2n_*psk*`,
  `s2n_key_update_test.c`, `s2n_change_cipher_spec_test.c`, `s2n_record_size_test.c`,
  `s2n_shutdown_test.c`, `s2n_alerts_test.c`, `s2n_extension_list_parse_test.c`,
  `s2n_cookie_test.c`.
- Go `golang/go` master `8b66a5f5102d116d51deb9fcf0619e908ec192ac`: `src/crypto/tls/`
  `handshake_server_test.go`, `handshake_client_test.go`, `handshake_test.go`,
  `conn_test.go`, `tls_test.go`, `bogo_config.json`.

Only test names, comments and expected outcomes were read, to take each test's idea. No
test code or vectors were copied (rule 4).

Left out: TLS 1.2 and DTLS tests, API ergonomics, and features `tls` does not offer at all
(certificate compression, OCSP and SCT, ECH, raw public keys, delegated credentials,
post-quantum groups, channel ID, renegotiation). The rows that are out of scope by
decision 0045 are kept, so the boundary is visible. Several behaviours have no row in the
five projects' suites because none of them implements the feature: record_size_limit
(RFC 8449) is listed from the RFC, with the nearest tests named.

Status: `covered` names the test case that checks the behaviour (`tls_*` ctest cases
unless another component is named; `tls_interop` checks by their printed name); `out of
scope` gives the decision 0045 reason; `gap` is in scope with no test found (some gaps
are also unimplemented, which the row says).

Counts: 195 rows; 156 covered, 7 out of scope, 32 gap. "Seen in" names the projects whose
tests check the behaviour; where none does, it names the RFC and says so.

## ClientHello parsing and validation (server)

| # | Behaviour | Seen in | Status | Our test |
|---|---|---|---|---|
| 1 | a ClientHello split across records, or delivered a byte at a time, is reassembled | BoGo FragmentedClientVersion; rustls `large_client_hello`; s2n `s2n_client_hello_recv_test` (one byte at a time) | covered | "connection: records delivered a byte at a time" |
| 2 | a ClientHello sharing its record with the next handshake message is unexpected_message | rustls `server_connection_rejects_record_containing_subsequent_messages`; Go `TestDoubleClientHelloHRR` | covered | "server: a client Certificate, EndOfEarlyData or second ClientHello is unexpected_message" |
| 3 | anything but a ClientHello first (another handshake message, application data) is unexpected_message | BoGo AppDataBeforeHandshake, AppDataBeforeHandshake-Empty | covered | "server: a client Certificate, EndOfEarlyData or second ClientHello is unexpected_message"; "application_data without keys is refused unless early data is skipped" |
| 4 | bytes that are not a TLS record (an HTTP request) are refused at the record header | BoGo HttpGET, HttpPOST, Garbage | covered | "frame_record refuses unknown content types" |
| 5 | legacy_session_id of 0 to 32 bytes accepted, 33 decode_error | BoGo Server-TooLongSessionID-TLS13, Server-ShortSessionID-TLS13, EmptySessionID-TLS13 | covered | "ClientHello: session id 0..32, suites 2..2^16-2 even, compression 1..255" |
| 6 | an empty or odd-length cipher_suites is decode_error | s2n `s2n_client_hello_test` | covered | "ClientHello: session id 0..32, suites 2..2^16-2 even, compression 1..255" |
| 7 | legacy_compression_methods other than the single null method is illegal_parameter | BoGo NoNullCompression-TLS13, ExtraCompressionMethods-TLS13, TLS13-InvalidCompressionMethod; rustls `null_compression_required` | covered | "server: compression other than the null method is illegal_parameter" |
| 8 | a truncated ClientHello, trailing bytes, or an extension running past its block is decode_error | BoGo TrailingMessageData-TLS13-ClientHello; s2n `s2n_extension_list_parse_test` | covered | "ClientHello: extensions block 8..2^16-1, absent, truncated, trailing bytes" |
| 9 | a duplicated extension, known or unknown, is illegal_parameter | BoGo DuplicateExtensionServer-TLS13; OpenSSL 70-test_sslextension "Duplicate ClientHello extension"; s2n `s2n_extension_list_parse_test` | covered | "duplicate extensions are refused with illegal_parameter" |
| 10 | pre_shared_key not the last extension is illegal_parameter | BoGo Resume-Server-PSKBinderFirstExtension; OpenSSL 70-test_tls13psk "PSK not last" | covered | "pre_shared_key must be the last ClientHello extension" |
| 11 | unknown extensions, suites, groups and schemes are ignored | BoGo GREASE-Client-TLS13, AllExtensions-Client-Permute; OpenSSL 70-test_sslsigalgs "Unrecognized sigalg in ClientHello" | covered | "rfc8448 simple: the server's flight, ticket and records byte for byte" (the trace's hello lists groups, schemes and an extension the server lacks) |
| 12 | a key_share entry for an unknown (GREASE) group, listed in supported_groups, is skipped and the handshake completes | BoGo GREASE-Client-TLS13 | gap | |
| 13 | long lists (many groups, schemes, versions) are accepted up to their wire maximum | OpenSSL 70-test_key_share "Large number of supported groups"; 70-test_sslsigalgs "Large number of sigalgs" | covered | "supported_versions, supported_groups, signature_algorithms list lengths" |
| 14 | empty supported_groups, signature_algorithms or supported_versions lists are decode_error | OpenSSL 70-test_sslsigalgs "Empty TLSv1.3 sigalgs"; 70-test_sslversions "Empty supported versions" | covered | "supported_versions, supported_groups, signature_algorithms list lengths" |
| 15 | no supported_groups, or no key_share, is missing_extension | BoGo NoSupportedCurves-TLS13, MissingKeyShare-Server-TLS13; OpenSSL 70-test_key_share "Missing key_shares extension" | covered | "server: missing extensions (9.2)" |
| 16 | no signature_algorithms and no PSK is missing_extension | OpenSSL 70-test_sslsigalgs "No TLSv1.3 sigalgs" | covered | "server: missing extensions (9.2)" |

## Version negotiation

| # | Behaviour | Seen in | Status | Our test |
|---|---|---|---|---|
| 17 | server: a hello without supported_versions is protocol_version (a 1.3-only server) | BoGo VersionNegotiation-Server-*; OpenSSL 70-test_sslversions "No supported versions extension" | covered | "server: version rules" |
| 18 | server: supported_versions without 0x0304 is protocol_version | BoGo NoSupportedVersions; OpenSSL 70-test_sslversions "TLS1.1 and TLS1.0 in supported versions extension only" | covered | "server: version rules" |
| 19 | server: legacy_version is ignored when supported_versions is present | BoGo IgnoreLegacyVersion-TLS13; OpenSSL 70-test_sslversions "Legacy version is SSLv3 with supported versions" | covered | "server: version rules" |
| 20 | server: unknown versions (0x0305, GREASE) in supported_versions are ignored, in any order | BoGo VersionTolerance-TLS13, IgnoreClientVersionOrder; OpenSSL 70-test_sslversions "TLS1.4 in supported versions extension", "Reverse order versions" | gap | |
| 21 | client: a ServerHello without supported_versions is protocol_version | s2n `s2n_server_hello_test`; Go `TestDowngradeCanary` | covered | "client: a ServerHello without supported_versions is TLS 1.2: protocol_version" |
| 22 | client: the TLS 1.2 and 1.1 downgrade sentinels are illegal_parameter | BoGo Downgrade-*; Go `TestDowngradeCanary`; s2n `s2n_server_hello_test` (downgrade detection) | covered | "client: the downgrade sentinels are refused with illegal_parameter" |
| 23 | client: a selected_version other than 0x0304 is illegal_parameter | BoGo ServerBogusVersion; s2n `s2n_server_supported_versions_extension_test` | covered | "client: supported_versions other than TLS 1.3 is illegal_parameter" |
| 24 | client: a ServerHello or HelloRetryRequest whose legacy_version is not 0x0303 is illegal_parameter | rustls `test_client_rejects_server_hello_with_tls13_legacy_version`, `test_client_rejects_hrr_with_wrong_legacy_version`; s2n `s2n_client_hello_retry_test` | covered | "client: a ServerHello or HelloRetryRequest whose legacy_version is not 0x0303 is illegal_parameter (4.1.3)" |
| 25 | client: the ServerHello after a HelloRetryRequest without supported_versions, or naming another version, is refused | BoGo SecondServerHelloNoVersion-TLS13, SecondServerHelloWrongVersion-TLS13, HelloRetryRequestVersionMismatch-TLS13 | gap | |
| 26 | TLS 1.2 negotiation, session-ID resumption, fallback SCSV | BoGo ResumeTLS12SessionID-TLS13, FallbackSCSV-VersionMatch-TLS13; rustls `test_client_tls12_no_resume_after_server_downgrade` | out of scope: TLS 1.2 and older | |

## Key share, groups and HelloRetryRequest

| # | Behaviour | Seen in | Status | Our test |
|---|---|---|---|---|
| 27 | each group (X25519, P-256, P-384) with each suite completes | BoGo CurveTest-*; Go `TestHandshakeServerX25519`, `TestHandshakeServerP256`; rustls `exercise_all_key_exchange_methods` | covered | "connection: AES-128-GCM with each group"; "connection: AES-256-GCM with each group"; "connection: ChaCha20-Poly1305 with each group" |
| 28 | the server uses a share the client sent rather than retry for a group it prefers | Go `TestHandshakeServerKeySharePreference`; BoGo CurveTest-Server-EqualPreference-TLS13; OpenSSL `tls13groupselection_test.c` | covered | "connection: a client whose first share is P-256 or P-384 needs no retry" |
| 29 | no share for a common group: a HelloRetryRequest for it, then the second hello completes | BoGo SendHelloRetryRequest-TLS13; Go `TestHandshakeServerHelloRetryRequest`; OpenSSL 70-test_key_share "Success after HRR" | covered | "connection: AES-128-GCM with each group" (P-256 and P-384 by retry); `tls_interop` "vtr server sends a HelloRetryRequest (s_client shares ffdhe2048)" |
| 30 | no group in common is handshake_failure | rustls `test_server_rejects_clients_without_any_kx_group_overlap`; OpenSSL 70-test_key_share "No acceptable key_shares" | covered | "server: nothing in common is handshake_failure" |
| 31 | server: a share for a group not in supported_groups is illegal_parameter | OpenSSL 70-test_key_share "Acceptable key_share not in supported_groups" | covered | "server: a share for a group not in supported_groups, or a bad point, is illegal_parameter" |
| 32 | server: two shares for one group, or more shares than the bound, are illegal_parameter | BoGo DuplicateKeyShares-TLS13; OpenSSL 70-test_key_share "Large number of key shares" | covered | "key_share: shares 0.., key_exchange 1.., one per group, at most 16" |
| 33 | invalid shares are illegal_parameter: X25519 low order (all-zero secret), P-256 off the curve, wrong length, compressed | BoGo CurveTest-Invalid-LowOrderX25519Point, -NotOnCurve, -TruncateKeyShare, -PadKeyShare, -Compressed; s2n `s2n_client_key_share_extension_test` | covered | "server: a share for a group not in supported_groups, or a bad point, is illegal_parameter"; "client: no key_share is missing_extension; another group or a bad point is illegal_parameter"; `crypto` "crypto x25519: agree refuses the all-zero output and wrong sizes", "crypto ecdh: Wycheproof P-256 and P-384 ecpoint sets, 64-bit limbs" |
| 34 | an X25519 public value with the high bit set is accepted (masked, RFC 7748) | BoGo CurveTest-SetX25519HighBit | covered | `crypto` "crypto x25519: Wycheproof, both limb widths" |
| 35 | trailing bytes in a key_share, or a group id cut short, are decode_error | BoGo TrailingKeyShareData-TLS13; OpenSSL 70-test_key_share "Group id too short", "Group id too short in ServerHello" | covered | "key_share: shares 0.., key_exchange 1.., one per group, at most 16" |
| 36 | client: a ServerHello without key_share is missing_extension | BoGo MissingKeyShare-Client-TLS13; OpenSSL 70-test_key_share "Missing key_share in ServerHello gives missing_extension alert" | covered | "client: no key_share is missing_extension; another group or a bad point is illegal_parameter" |
| 37 | client: a ServerHello share for a group it did not share is illegal_parameter | BoGo UnsupportedCurve-ServerHello-TLS13; OpenSSL 70-test_key_share "Non offered key_share"; rustls `test_client_rejects_server_hello_for_unoffered_key_share` | covered | "client: no key_share is missing_extension; another group or a bad point is illegal_parameter" |
| 38 | client: a HelloRetryRequest for a group already shared is illegal_parameter | BoGo HelloRetryRequest-DuplicateCurve-TLS13; OpenSSL 70-test_key_share "Server asks for group already provided"; rustls `test_client_rejects_hrr_for_any_offered_key_share` | covered | "client: HelloRetryRequest rules (4.1.4)" |
| 39 | client: a HelloRetryRequest for a group not offered or unknown is illegal_parameter | BoGo UnknownCurve-HelloRetryRequest-TLS13, DisabledCurve-HelloRetryRequest-TLS13; OpenSSL 70-test_tls13hrr "Invalid group with HRR" | covered | "client: HelloRetryRequest rules (4.1.4)" |
| 40 | client: a HelloRetryRequest that would change nothing is illegal_parameter | BoGo HelloRetryRequest-Empty-TLS13, UnnecessaryHelloRetryRequest-TLS13 | covered | "client: HelloRetryRequest rules (4.1.4)" |
| 41 | client: a HelloRetryRequest with an extension not offered (the cookie excepted) is unsupported_extension | BoGo HelloRetryRequest-Unknown-TLS13 | covered | "client: HelloRetryRequest rules (4.1.4)" |
| 42 | client: a second HelloRetryRequest is unexpected_message | BoGo SecondHelloRetryRequest-TLS13; OpenSSL 70-test_tls13hrr "Server duplicated HRR" | covered | "client: a cookie-only HelloRetryRequest is answered with the cookie and the same share; a second one is unexpected_message" |
| 43 | client: the cookie is echoed, with the same random and share | BoGo HelloRetryRequest-Cookie-TLS13; OpenSSL 70-test_tls13cookie "Cookie seen"; s2n `s2n_cookie_test` | covered | "client: a cookie-only HelloRetryRequest is answered with the cookie and the same share; a second one is unexpected_message" |
| 44 | client: an empty cookie is decode_error | BoGo HelloRetryRequest-EmptyCookie-TLS13; OpenSSL 70-test_tls13cookie "Empty cookie rejected" | covered | "psk_key_exchange_modes 1..255, cookie 1..2^16-1, early_data in a ticket" |
| 45 | client: a cookie near 2^16 bytes is echoed; the second hello, over 2^14 bytes, is split across records (or the client refuses the size cleanly) | rustls `test_client_echoes_hrr_cookie_at_size_limit`, `test_client_rejects_hrr_cookie_over_size_limit` | gap | |
| 46 | client: after a HelloRetryRequest the ServerHello keeps its suite and group | BoGo HelloRetryRequest-CipherChange-TLS13, HelloRetryRequestCurveMismatch-TLS13; OpenSSL 70-test_tls13hrr "Server ciphersuite changes" | covered | "client: after a HelloRetryRequest, the ServerHello keeps its suite and group" |
| 47 | client: a HelloRetryRequest whose legacy_session_id_echo is not the client's is illegal_parameter | rustls `test_client_rejects_hrr_with_varied_session_id` | gap | |
| 48 | client: a HelloRetryRequest naming a suite not offered is illegal_parameter | rustls `test_client_rejects_hrr_selecting_tls12_cipher_suite` | gap | |
| 49 | client: the second hello differs from the first only as 4.1.2 allows | s2n `s2n_client_hello_retry_test`; Go `TestHandshakeClientHelloRetryRequest` | covered | "rfc8448 hrr: the client's second hello and Finished byte for byte" |
| 50 | the transcript replaces the first ClientHello with message_hash | s2n `s2n_server_hello_retry_test` (transcript recreation) | covered | "message_hash replaces the first ClientHello in the transcript"; "rfc8448 hrr: the server's HelloRetryRequest, flight and alert byte for byte" |
| 51 | server: the second hello must carry exactly one share, for the requested group, and still offer the suite (illegal_parameter) | BoGo SecondClientHelloMissingKeyShare-TLS13, SecondClientHelloWrongCurve-TLS13; rustls `second_client_hello_cannot_change_cipher_suite`; OpenSSL 70-test_tls13hrr "Client ciphersuite changes" | covered | "server: after its HelloRetryRequest, the second hello must answer it" |
| 52 | server: a second hello that changes other fields (random, session ID, ALPN, SNI, versions) is refused (optional: 4.1.2 binds the client) | rustls `second_client_hello_cannot_change_alpn`; s2n `s2n_client_hello_retry_test` ("Change server name", "Change session id", "Change client random") | gap | (not implemented: only suite and share are checked) |
| 53 | server: after its HelloRetryRequest, anything but a ClientHello is unexpected_message | s2n `s2n_tls13_handshake_state_machine_test` | covered | "server: after its HelloRetryRequest, the second hello must answer it" |
| 54 | server: the HelloRetryRequest is followed by the compatibility change_cipher_spec when the client sent a session ID | OpenSSL `tls13ccstest.c` (HRR handshakes) | covered | "server: after its HelloRetryRequest, the second hello must answer it" |
| 55 | server: one change_cipher_spec only, not a second after the ServerHello that follows a retry | OpenSSL `tls13ccstest.c`; s2n `s2n_tls13_handshake_state_machine_test` (MIDDLEBOX_COMPAT forms) | gap | |

## Cipher suites

| # | Behaviour | Seen in | Status | Our test |
|---|---|---|---|---|
| 56 | the server's preference order wins | BoGo TLS13-CipherPreference-Server-*; Go `TestCipherSuitePreference`, `TestAESCipherReorderingTLS13`; rustls `negotiated_ciphersuite_server` | covered | "connection: the server's suite preference wins" |
| 57 | no suite in common is handshake_failure | BoGo NoSharedCipher-TLS13, TLS13-Server-NoSharedCipher | covered | "server: nothing in common is handshake_failure" |
| 58 | client: a ServerHello suite it did not offer is illegal_parameter | BoGo ServerHelloBogusCipher-TLS13, UnknownCipher-TLS13; Go `TestServerSelectingUnconfiguredCipherSuite`; s2n `s2n_server_hello_test` (invalid cipher) | covered | "client: a cipher suite not offered is illegal_parameter" |
| 59 | client: the hello offers only TLS 1.3 suites, no SCSV | Go `TestTLS13OnlyClientHelloCipherSuite`; rustls `test_no_renegotiation_scsv_on_tls_1_3` | covered | "rfc8448 simple: the client's hello, Finished, ticket and records byte for byte" |
| 60 | each suite interoperates with a real peer | Go `TestHandshakeClientAES256GCMSHA384`, `TestHandshakeClientCHACHA20SHA256` | covered | `tls_interop` "vtr client, s_server %s %s" |

## Signature algorithms and CertificateVerify

| # | Behaviour | Seen in | Status | Our test |
|---|---|---|---|---|
| 61 | the server signs with ECDSA P-256, P-384 or Ed25519, as its key and the client's list allow | BoGo Basic-Server-ECDHE-ECDSA, Basic-Server-Ed25519; Go `TestHandshakeServerEd25519` | covered | "connection: ECDSA P-384 with an intermediate, and Ed25519"; `tls_interop` "vtr server signs with %s (%s)" |
| 62 | the server signing with RSA (PSS) | BoGo Basic-Server-RSA; Go `TestHandshakeServerRSAPSS` | out of scope: RSA signing is not provided (decision 0045) | |
| 63 | server: the client's signature_algorithms lacks the key's scheme: handshake_failure | BoGo NoCommonAlgorithms-TLS13; OpenSSL 70-test_sslsigalgs "No matching TLSv1.3 sigalgs" | covered | "server: nothing in common is handshake_failure"; `tls_interop` "vtr server with a %s key refuses RSA-only signature_algorithms" |
| 64 | client: a CertificateVerify scheme it did not offer (SHA-1, unknown) is illegal_parameter | BoGo ServerAuth-Enforced-TLS13, Verify-ServerAuth-SignatureType-TLS13; rustls `test_client_does_not_offer_sha1` | covered | "client: CertificateVerify rules" |
| 65 | client: RSASSA-PKCS1 v1.5 in a CertificateVerify is illegal_parameter | BoGo ServerAuth-NoFallback-TLS13 | covered | "client: CertificateVerify rules" |
| 66 | client: a scheme that does not fit the certificate's key type is refused | OpenSSL 70-test_sslsigalgs "Mismatch between CertVerify sigalg and public key OID"; BoGo CheckLeafCurve-TLS13 | covered | "client: CertificateVerify rules" (Ed25519 over a P-256 key) |
| 67 | client: an ECDSA scheme for the other curve (ecdsa_secp384r1_sha384 with a P-256 key) is refused | BoGo ECDSACurveMismatch-Verify-TLS13 | gap | |
| 68 | client: a bad signature, or one over another transcript, is decrypt_error | Go `TestInvalidHandshakeSignature`; s2n `s2n_tls13_cert_verify_test` | covered | "client: CertificateVerify rules" |
| 69 | client: a CertificateVerify made with the client's context string ("TLS 1.3, client CertificateVerify") is decrypt_error | s2n `s2n_tls13_cert_verify_test` | gap | |
| 70 | client: a Certificate followed by Finished, skipping CertificateVerify, is unexpected_message | BoGo ServerSkipCertificateVerify-TLS13 | gap | |
| 71 | client: RSA-PSS (rsae) signatures from a real server verify | Go `TestHandshakeClientRSATLS13`; BoGo RSA-PSS-Default-Verify | covered | `tls_interop` "vtr client verifies s_server's %s" |
| 72 | client: a provider without RSA refuses an RSA-signed chain and does not offer RSA | BoGo VerifyPreferences-Enforced | covered | "client: a provider without RSA refuses an RSA-signed chain" |

## Certificates on the client side

| # | Behaviour | Seen in | Status | Our test |
|---|---|---|---|---|
| 73 | an empty Certificate from the server is decode_error | BoGo EmptyCertificateList-TLS13 | covered | "client: Certificate rules" |
| 74 | a non-empty certificate_request_context in the server's Certificate is illegal_parameter | BoGo RequestContextInHandshake-TLS13 | covered | "client: Certificate rules" |
| 75 | entry extensions not requested (status_request, SCT, unknown) are unsupported_extension | BoGo SendUnsolicitedOCSPOnCertificate-TLS13, SendUnsolicitedSCTOnCertificate-TLS13, SendUnknownExtensionOnCertificate-TLS13 | covered | "client: Certificate rules" |
| 76 | duplicate or misplaced entry extensions are illegal_parameter | BoGo SendDuplicateExtensionsOnCerts-TLS13 | covered | "Certificate: context 0..255, list 0.., cert_data 1.., entry extensions" |
| 77 | a certificate that is not DER (garbage bytes) is refused with bad_certificate or decode_error | BoGo GarbageCertificate-Client-TLS13 | gap | |
| 78 | an expired, wrong-host or untrusted certificate is refused with the matching alert | BoGo CertificateVerificationFail; Go `TestVerifyHostname` | covered | "client: an expired, wrong-host or untrusted certificate is refused"; `tls_interop` "vtr client refuses a certificate for another name" |
| 79 | a chain longer than the authenticator takes is certificate_unknown | decision 0046's bound (none of the five) | covered | "client: Certificate rules" |
| 80 | a chain with an intermediate verifies | BoGo SendReceiveIntermediate-Client-TLS13 | covered | "connection: ECDSA P-384 with an intermediate, and Ed25519" |
| 81 | without a reference name the authenticator refuses unless told otherwise | Go `TestVerifyHostname` | covered | "connection: the authenticator needs a host name unless told otherwise" |
| 82 | a Certificate in a resumed (PSK) handshake is unexpected_message | BoGo CertificateInResumption-TLS13 | gap | |
| 83 | a CertificateRequest in a resumed (PSK) handshake is unexpected_message (4.3.2) | BoGo CertificateRequestInResumption-TLS13 | gap | |
| 84 | a CertificateRequest is answered with an empty Certificate | BoGo ClientAuth-NoCertificate-Client-TLS13; OpenSSL `test_empty_client_certificate` | covered | "client: a CertificateRequest is answered with an empty Certificate" |
| 85 | a CertificateRequest with a context, or without signature_algorithms, is refused | BoGo RequestContextInHandshake-TLS13, MissingSignatureAlgorithmsInCertificateRequest-TLS13 | covered | "client: CertificateRequest rules" |
| 86 | unknown extensions in a CertificateRequest are ignored | BoGo UnknownExtensionInCertificateRequest-TLS13 | gap | |
| 87 | the client sends a certificate and CertificateVerify | BoGo ClientAuth-ECDSA-Client-TLS13, ClientAuth-RSA-Client-TLS13 | out of scope: client certificates | |
| 88 | the server requests and verifies a client certificate | BoGo ClientAuth-Server-TLS13, RequireAnyClientCertificate-TLS13 | out of scope: client certificates | |
| 89 | post-handshake authentication | OpenSSL `test_pha_key_update`, `test_pha_empty_client_certificate` | out of scope: post-handshake authentication | |

## EncryptedExtensions, ALPN and SNI

| # | Behaviour | Seen in | Status | Our test |
|---|---|---|---|---|
| 90 | an empty EncryptedExtensions is accepted; a malformed one is decode_error | BoGo EmptyEncryptedExtensions-TLS13 | covered | "EncryptedExtensions: empty block accepted, short block refused" |
| 91 | an extension in EncryptedExtensions the client did not offer (unknown, ALPN, early_data) is unsupported_extension | BoGo UnofferedExtension-Client-TLS13, UnknownExtension-Client-TLS13; OpenSSL `test_tls13_unknown_extension` | covered | "client: EncryptedExtensions it did not ask for" |
| 92 | a recognized extension in the wrong message (key_share or supported_versions in EncryptedExtensions, cookie in a ServerHello) is illegal_parameter | BoGo EncryptedExtensionsWithKeyShare-TLS13, UnexpectedUnencryptedExtension-Client-TLS13; rustls `test_client_rejects_recognized_misplaced_extension_in_tls13_server_hello` | covered | "a recognized extension outside its messages is refused" |
| 93 | a ServerHello extension not offered, or unknown, is unsupported_extension | BoGo UnknownUnencryptedExtension-Client-TLS13; OpenSSL 70-test_sslextension "Unknown ServerHello extension (TLSv1.3)" | covered | "client: extensions it did not send are unsupported_extension" |
| 94 | supported_groups in EncryptedExtensions is accepted and not acted on (4.2.7) | BoGo SupportedCurves-EncryptedExtensions-TLS13 | gap | (rfc8446.md row 30 cites "client: EncryptedExtensions it did not ask for", which does not send it) |
| 95 | an EncryptedExtensions sent in plaintext is refused | BoGo UnencryptedEncryptedExtensions | covered | "with keys: unprotected handshake and alert refused, ccs only in the window"; "client: messages out of order are unexpected_message" |
| 96 | ALPN: the server picks by its own preference | Go `TestHandshakeServerALPN`; BoGo ALPNServer-Preferred-TLS13 | covered | "server: ALPN: its preference among the client's; none in common is no_application_protocol"; "connection: ALPN agrees on the server's preference; none in common fails both" |
| 97 | ALPN: none in common is no_application_protocol | BoGo ALPNServer-Reject-TLS13; Go `TestHandshakeServerALPNNoMatch` | covered | "server: ALPN: its preference among the client's; none in common is no_application_protocol" |
| 98 | ALPN: a server with no protocols configured ignores the client's list and completes | Go `TestHandshakeServerALPNNotConfigured`; BoGo ALPNServer-Decline-TLS13 | gap | |
| 99 | ALPN: a client that offers none gets none from a configured server | BoGo Server-ALPNMissing-TLS13 | covered | "connection: ALPN agrees on the server's preference; none in common fails both" |
| 100 | ALPN client: a protocol it did not offer is refused | Go `TestServerSelectingUnconfiguredApplicationProtocol`; rustls `server_selects_unoffered_alpn_checked`; BoGo ALPNClient-RejectUnknown-TLS13 | covered | "client: ALPN: a protocol not offered is illegal_parameter; one offered is kept" |
| 101 | ALPN client: an answer with an empty name or more than one name is decode_error | BoGo ALPNClient-EmptyProtocolName-TLS13, ALPNServer-EmptyProtocolName-TLS13 | covered | "alpn: list 2.., names 1..255; the server's has exactly one" |
| 102 | ALPN client: empty names and names over 255 bytes are not sent | RFC 7301 3.1 (none of the five tests the sending side) | covered | "connection: an ALPN name that cannot be sent (empty, over 255 bytes) fails start" |
| 103 | SNI server: an unknown name is unrecognized_name; names compare without case; a matched name is acknowledged | OpenSSL `servername_test.c`, `test_sni_tls13`; rustls `server_exposes_offered_sni_smashed_to_lowercase`; BoGo ServerNameExtensionServer-TLS13 | covered | "server: SNI: an unknown name is unrecognized_name; a known one, in any case, is acknowledged" |
| 104 | SNI server: with no names configured, any name is accepted and not acknowledged | BoGo ServerNameExtensionServer-NoACK-TLS13 | covered | "server: SNI: an unknown name is unrecognized_name; a known one, in any case, is acknowledged" |
| 105 | SNI parse: empty name, NUL, a non-host_name type, two names, trailing data are refused | BoGo ExtensionTrailingData-ServerName-Server-TLS13; rustls `server_invalid_sni_policy` | covered | "server_name: one host_name, non-empty, no NUL" |
| 106 | SNI client: an acknowledgement with data is decode_error | BoGo ExtensionTrailingData-ServerName-Client-TLS13 | covered | "client: EncryptedExtensions it did not ask for" |
| 107 | SNI client: an acknowledgement when no name was sent (IP literal) is unsupported_extension | BoGo UnsolicitedServerNameAck-TLS13; OpenSSL 70-test_sslextension "Unsolicited server name extension (TLSv1.3)" | gap | |
| 108 | SNI client: an IP literal is not sent as a name | Go `TestHostnameInSNI` | covered | "connection: SNI: the server's names, a wildcard certificate, an IP literal" |

## Finished and handshake order

| # | Behaviour | Seen in | Status | Our test |
|---|---|---|---|---|
| 109 | a server Finished that does not verify is decrypt_error | BoGo BadFinished-Client-TLS13 | covered | "client: a server Finished that does not verify is decrypt_error" |
| 110 | a client Finished that does not verify is decrypt_error | BoGo BadFinished-Server-TLS13 | covered | "server: a client Finished that does not verify is decrypt_error" |
| 111 | a Finished, CertificateVerify, KeyUpdate or EndOfEarlyData of the wrong length is decode_error | BoGo TrailingMessageData-TLS13-ServerCertificateVerify, -EncryptedExtensions | covered | "CertificateVerify, Finished, KeyUpdate, EndOfEarlyData lengths" |
| 112 | a message after the ServerHello or a Finished in the same record (before the key change) is unexpected_message | BoGo TrailingDataWithFinished-TLS13; Go `TestServerHelloTrailingMessage`; OpenSSL 70-test_sslrecords "Record not on boundary in TLS1.3 (ServerHello)", "(Finished)" | covered | "client: a message that does not end at a key change is unexpected_message (5.1)" |
| 113 | client: messages out of order (Certificate before EncryptedExtensions, Finished without Certificate, CertificateVerify first, two Certificates, a NewSessionTicket or a second ServerHello during the handshake) are unexpected_message | s2n `s2n_tls13_handshake_state_machine_test`; BoGo state machine tests | covered | "client: messages out of order are unexpected_message" |
| 114 | server: a client Certificate, EndOfEarlyData, second ClientHello or KeyUpdate before its Finished is unexpected_message | BoGo EarlyData-UnexpectedHandshake-Server-TLS13, Server-NonEmptyEndOfEarlyData-TLS13 | covered | "server: a client Certificate, EndOfEarlyData or second ClientHello is unexpected_message" |
| 115 | after the handshake, the client takes only NewSessionTicket and KeyUpdate and the server only KeyUpdate; renegotiation attempts are unexpected_message | rustls `test_illegal_server_renegotiation_attempt_after_tls13_handshake`, `test_illegal_client_renegotiation_attempt_after_tls13_handshake` | covered | "client: after the handshake, a CertificateRequest or a ClientHello-type message is unexpected_message"; "server: after the handshake only KeyUpdate is accepted from the client" |

## Record layer

| # | Behaviour | Seen in | Status | Our test |
|---|---|---|---|---|
| 116 | an unknown outer content type is unexpected_message | BoGo SendInvalidRecordType; OpenSSL 70-test_sslrecords "Unrecognised record type in TLS1.3"; s2n `s2n_tls13_record_header_tamper_test` | covered | "frame_record refuses unknown content types" |
| 117 | once keys are in use, an unprotected handshake or alert record is unexpected_message | BoGo TLS13-WrongOuterRecord-; OpenSSL 70-test_sslrecords "Wrong outer record type in TLS1.3" | covered | "with keys: unprotected handshake and alert refused, ccs only in the window" |
| 118 | legacy_record_version is ignored on receipt (a protected header is authenticated as the AAD) | BoGo LooseInitialRecordVersion, GarbageInitialRecordVersion; OpenSSL 70-test_sslrecords "Changed record version in TLS1.3"; Go `TestRecordBadVersionTLS13` (Go refuses) | covered | "legacy_record_version is ignored on receipt and written as asked"; "every flipped bit of a protected record is refused with bad_record_mac" |
| 119 | plaintext over 2^14, ciphertext over 2^14 + 256, or an inner plaintext over 2^14 + 1 is record_overflow | OpenSSL `recordlentest.c`; s2n `s2n_record_size_test`, `s2n_tls13_parse_record_type_test`; BoGo LargePlaintext-TLS13-Padded-*, LargeCiphertext | covered | "frame_record length limits: 2^14 plaintext, 2^14+256 ciphertext"; "inner plaintext: all zeros, oversize, and each content type" |
| 120 | full-size records (2^14) are sent and received | BoGo LargePlaintext; s2n `s2n_record_size_test` | covered | "round trips with each suite, every size class and padding"; "plaintext handshake: empty refused, 2^14 accepted, more refused" |
| 121 | received padding is stripped, up to the maximum | BoGo TLS13-RecordPadding-; OpenSSL `test_tls13_record_padding`; s2n `s2n_tls13_parse_record_type_test` | covered | "maximum padding: an empty content padded to 2^14 + 1 inner bytes"; `tls_interop` "vtr server reads s_client's padded records", "vtr client reads s_server's padded records" |
| 122 | an inner plaintext of only zeros (no content type) is unexpected_message | BoGo TLS13-OnlyPadding- | covered | "inner plaintext: all zeros, oversize, and each content type" |
| 123 | a ciphertext shorter than the tag is bad_record_mac; a tag over nothing has no type | BoGo TLS13-EmptyRecords-; s2n `s2n_tls13_zero_length_payload_test` | covered | "a ciphertext shorter than a tag and a type byte is refused" |
| 124 | an empty application_data record is accepted | BoGo SendEmptyRecords-Pass; rustls deframer test data (empty application data) | covered | "a ciphertext shorter than a tag and a type byte is refused" |
| 125 | an empty handshake record, and an alert record that is not exactly one two-byte alert (split, doubled), are refused | BoGo FragmentAlert, DoubleAlert, SendSplitAlert-Sync; rustls `server_rejects_empty_post_handshake_alert_fragment`, `test_tls13_too_short_early_plaintext_alert`; OpenSSL 70-test_sslrecords "Fragmented alert records test" | covered | "plaintext handshake: empty refused, 2^14 accepted, more refused"; "plaintext alert must be exactly two bytes"; "inner plaintext: all zeros, oversize, and each content type" |
| 126 | a protected change_cipher_spec, or an unknown inner type, is unexpected_message | rustls `test_client_rejects_protected_change_cipher_spec`; s2n `s2n_tls13_record_header_tamper_test` | covered | "inner plaintext: all zeros, oversize, and each content type" |
| 127 | several handshake messages in one record, and one message over many records, are read | BoGo PackedEncryptedHandshake-TLS13; rustls `tls13_packed_handshake` | covered | "reassembly: four messages in one record are returned in place"; "reassembly: the flight split into two records at every point"; `tls_interop` "vtr client reassembles s_server's flight from 512-byte records" |
| 128 | an alert or application data record between the fragments of a handshake message is unexpected_message | OpenSSL 70-test_sslrecords "Data between KeyUpdate" | gap | (`handshake_reader::check_boundary` is unit-tested in "reassembly: boundary checks and push before draining"; no state-machine test sends the interleaved record) |
| 129 | a changed bit anywhere in a protected record is bad_record_mac | s2n `s2n_tls13_record_aead_test`, `s2n_tls13_record_header_tamper_test` | covered | "every flipped bit of a protected record is refused with bad_record_mac"; "connection: a bit flipped in a protected record is bad_record_mac" |
| 130 | a replayed or reordered record is bad_record_mac | s2n `s2n_tls13_record_aead_test` | covered | "a record at the wrong sequence number (replayed or reordered) is refused" |
| 131 | application data under the handshake keys, before the peer's Finished, is refused | BoGo AppDataBeforeTLS13KeyChange | covered | "client: messages out of order are unexpected_message" |
| 132 | a key is updated before its AEAD limit; the sequence number never wraps | s2n `s2n_key_update_test` ("Key update is triggered by encryption limits") | covered | "aes-gcm keys stop at 2^24.5 records; key_update_due at half"; "sequence numbers stop before wrapping: 2^64 - 2 is the last record"; "connection: a KeyUpdate is sent by itself when key_update_due()" |

## change_cipher_spec (middlebox compatibility)

| # | Behaviour | Seen in | Status | Our test |
|---|---|---|---|---|
| 133 | change_cipher_spec 0x01 inside the window is dropped; another value or length is unexpected_message | BoGo SkipChangeCipherSpec-Client-TLS13, SkipChangeCipherSpec-Server-TLS13, BadChangeCipherSpec-1, -2; s2n `s2n_change_cipher_spec_test` | covered | "change_cipher_spec: 0x01 dropped inside the window, refused otherwise" |
| 134 | change_cipher_spec before the first ClientHello (server) or after the peer's Finished (either side) is unexpected_message | BoGo EarlyChangeCipherSpec-server-1, -2, SendPostHandshakeChangeCipherSpec-TLS13, StrayChangeCipherSpec | gap | (the record rule is unit-tested with `ccs_allowed`; no test checks that the state machines close the window) |
| 135 | compatibility mode on and off at either end interoperates: the client's session ID and change_cipher_spec, the server's echo and change_cipher_spec | OpenSSL `tls13ccstest.c`; BoGo EchoTLS13CompatibilitySessionID, TLS13SessionID-TLS13 | covered | "rfc8448 compat: the client's session ID and change_cipher_spec"; "rfc8448 compat: the server's change_cipher_spec after its ServerHello"; "rfc8448 simple: the server's flight, ticket and records byte for byte" |

## Alerts

| # | Behaviour | Seen in | Status | Our test |
|---|---|---|---|---|
| 136 | a fatal alert from the peer ends the connection as the peer's, with no answer | s2n `s2n_alerts_test`; rustls `server_complete_io_for_handshake_ending_with_alert` | covered | "client: alerts: fatal from the peer, user_canceled, close_notify"; "server: alerts from the client end the handshake without an answer" |
| 137 | a warning-level alert other than close_notify and user_canceled is an error | BoGo SendWarningAlerts-TLS13 | covered | "client: alerts: fatal from the peer, user_canceled, close_notify" |
| 138 | user_canceled is reported and the connection goes on | BoGo SendUserCanceledAlerts-TLS13 | covered | "client: alerts: fatal from the peer, user_canceled, close_notify" |
| 139 | an unknown alert description is an error alert (6.2), whatever its level | BoGo SendBogusAlertType | gap | |
| 140 | a client's unprotected alert refusing the ServerHello is the peer's at the server, until the first protected record opens | rustls `test_tls13_valid_early_plaintext_alert`, `test_tls13_late_plaintext_alert`; OpenSSL 70-test_tls13alerts "Client sends an unencrypted alert" | covered | "connection: a client's plaintext alert after a refused ServerHello is the peer's alert at the server"; "an unprotected alert under a read key: the peer's until its first record opens" |
| 141 | a detected error is sent to the peer as an alert before closing | BoGo ShimSendAlert; OpenSSL `test_send_fatal_alert` | covered | "client: the downgrade sentinels are refused with illegal_parameter" (the alert on the wire); "connection: a bit flipped in a protected record is bad_record_mac" |
| 142 | after a failure, receive keeps reporting it and nothing more is written | rustls `client_error_is_sticky`, `server_error_is_sticky`, `write_reports_sticky_error`; s2n `s2n_tls13_record_header_tamper_test` ("connection remains in an error state") | gap | |

## close_notify and truncation

| # | Behaviour | Seen in | Status | Our test |
|---|---|---|---|---|
| 143 | after a received close_notify, later records (a second close_notify included) are ignored | rustls `test_data_after_close_notify_is_ignored`, `test_subsequent_close_notify_ignored` | covered | "client: alerts: fatal from the peer, user_canceled, close_notify" |
| 144 | half-close: after the client's close_notify the server still sends; the closed side cannot write | s2n `s2n_shutdown_test` ("Half-close"); rustls `client_close_notify` | covered | "connection: a full handshake, data both ways, close_notify both ways" |
| 145 | close_notify sent or received during the handshake | rustls `test_close_notify_sent_prior_to_handshake_complete`, `test_complete_io_errors_if_close_notify_received_too_early` | gap | |
| 146 | the transport's EOF without close_notify is a truncation, not an end of data | BoGo Unclean-Shutdown; rustls `client_closes_uncleanly`, `server_closes_uncleanly` | covered | `tls_stream` "tls stream: the transport's EOF without close_notify is a truncation (6.1)" |
| 147 | a KeyUpdate asking for an update, received after we sent close_notify, is not answered | BoGo Shutdown-Shim-KeyUpdate | gap | |

## KeyUpdate

| # | Behaviour | Seen in | Status | Our test |
|---|---|---|---|---|
| 148 | KeyUpdate each way; update_requested is answered before more data; the old key no longer opens | BoGo KeyUpdate-ToClient, -ToServer, -FromClient, -FromServer, -Requested, -Requested-UnfinishedWrite; OpenSSL `test_key_update`, `test_key_update_peer_in_write` | covered | "connection: KeyUpdate each way; update_requested is answered"; "server: after the handshake only KeyUpdate is accepted from the client"; "key update: both sides move to the next secret; old-key records fail"; `tls_interop` "KeyUpdate both ways with s_client", "s_server KeyUpdate with update_requested: the vtr client answers it" |
| 149 | request_update other than 0 or 1 is illegal_parameter; a KeyUpdate during the handshake is unexpected_message; one not last in its record is unexpected_message | BoGo KeyUpdate-InvalidRequestMode; OpenSSL 70-test_sslrecords "Record not on boundary in TLS1.3 (KeyUpdate)"; s2n `s2n_key_update_test` | covered | "client: KeyUpdate rules: not during the handshake, alone at the end of its record, a known value" |
| 150 | a flood of KeyUpdates (requested or not) is bounded, and requests are not answered one for one without limit | BoGo TooManyKeyUpdates; Go `TestKeyUpdateSpamPostHandshakeTLS13`, `TestMultipleKeyUpdate`; s2n `s2n_key_update_test` ("Receiving a KeyUpdate cannot reset key_update_pending") | gap | (not implemented: each request is answered, with no count) |

## Tickets, resumption and binders

| # | Behaviour | Seen in | Status | Our test |
|---|---|---|---|---|
| 151 | a ticket resumes with psk_dhe_ke, without the certificate; the resumed connection issues a ticket that resumes too | BoGo Resume-Client, Resume-Server; Go `TestResumption`; rustls `tls13_stateless_resumption` | covered | "connection: a ticket resumes the session (psk_dhe_ke), skipping the certificate"; `tls_interop` "vtr server resumes s_client's session", "vtr client resumes with s_server's ticket" |
| 152 | resumption after a HelloRetryRequest, both roles | OpenSSL 70-test_tls13kexmodes "Resume with dhe kex mode and HRR"; `test_hrr_psk_no_ch2_add` | covered | `tls_interop` "vtr server resumes s_client's session after a HelloRetryRequest", "vtr client resumes with s_server's ticket after a HelloRetryRequest" |
| 153 | tickets are sent only after the client's Finished and only when psk_dhe_ke was offered | BoGo TLS13-ExpectNoSessionTicketOnBadKEMode-Server | covered | "connection: without a ticket key, or with tickets not requested, no ticket is sent" |
| 154 | psk_ke only: a full handshake, never a PSK without (EC)DHE | OpenSSL 70-test_tls13kexmodes "Resume with non-dhe kex mode", "Resume with both kex modes, preference for non-dhe" | covered | "connection: the server resumes only with psk_dhe_ke, within its identity bound" |
| 155 | pre_shared_key without psk_key_exchange_modes is missing_extension; an empty modes list is decode_error | OpenSSL 70-test_tls13kexmodes "Resume with no kex modes", "Resume with empty kex modes"; BoGo TLS13-SendNoKEMModesWithPSK-Server | covered | "server: missing extensions (9.2)"; "psk_key_exchange_modes 1..255, cookie 1..2^16-1, early_data in a ticket" |
| 156 | a binder that does not verify is decrypt_error | BoGo Resume-Server-InvalidPSKBinder; s2n `s2n_client_psk_extension_test` ("Binder for chosen identity is invalid") | covered | "connection: a ticket with the PSK changed fails the binder: decrypt_error" |
| 157 | binders fewer or more than identities, or of the wrong length, are refused | BoGo Resume-Server-NoPSKBinder, -ExtraPSKBinder, -ExtraIdentityNoBinder, -BinderWrongLength; s2n `s2n_client_psk_extension_test` | covered | "pre_shared_key: identities 7.., identity 1.., binders 33.., binder 32..255"; "verify_data check refuses a changed byte and a wrong length" |
| 158 | identities the server cannot use are skipped, up to a bound | BoGo ExtraPSKIdentity-TLS13; OpenSSL 70-test_tls13psk "Too many PSKs"; s2n `s2n_client_psk_extension_test` ("Fail if too many invalid resumption psks") | covered | "connection: the server resumes only with psk_dhe_ke, within its identity bound" |
| 159 | a tampered or unknown ticket falls back to a full handshake | BoGo CorruptTicket-TLS13; OpenSSL 70-test_tls13psk "Bad PSK with no handshake fallback" | covered | "connection: a tampered ticket falls back to a full handshake"; "rfc8448 resumed: a ticket that does not open falls back to a full handshake" |
| 160 | an expired ticket: the client does not offer it, the server refuses it | rustls `tls13_server_rejects_expired_stateful_session`, `server_rejects_ticket_older_than_max_lifetime` | covered | "connection: an expired ticket: the client does not offer it, the server refuses it" |
| 161 | server: a ticket is resumed only with a suite of the same hash | BoGo Resume-Server-DeclineBadCipher-TLS13, Resume-Server-UnofferedCipher-TLS13; OpenSSL 70-test_tls13psk "PSK hash does not match" | covered | "connection: a session from another hash's suite is not resumed" |
| 162 | client: after a retry to a suite of another hash, the PSK is dropped from the second hello | s2n `s2n_client_psk_extension_test` ("Do NOT send if the PSK does NOT match the cipher suite") | covered | "connection: a session from another hash's suite is not resumed" |
| 163 | client: a ServerHello accepting the PSK with a suite of another hash is illegal_parameter | BoGo Resume-Client-PRFMismatch-TLS13, Resume-Client-CipherMismatch-TLS13 | gap | |
| 164 | client: a selected identity it did not offer, or pre_shared_key when it offered none, is refused | BoGo InvalidPSKIdentity-TLS13, AlwaysSelectPSKIdentity-TLS13; s2n `s2n_server_psk_extension_test` | covered | "client: a selected PSK identity it did not offer is illegal_parameter (4.2.11)"; "client: extensions it did not send are unsupported_extension" |
| 165 | a session is resumed only under the server name and ALPN protocol it was issued for | BoGo CredentialSessionIDContext-PSK-Mismatch-TLS13, EarlyData-ALPNMismatch-Server-TLS13 | covered | "connection: a session is offered only to the server name it was issued under (4.6.1)"; "connection: the server resumes a ticket only under the ALPN protocol it was issued for" |
| 166 | ticket_lifetime over 7 days: clamped by the server, refused by the client; 0 discarded | BoGo TLS13-HonorServerSessionTicketLifetime; rustls `tls13_client_discards_zero_lifetime_ticket`, `tls13_stateful_session_cannot_live_more_than_seven_days` | covered | "connection: a ticket lifetime over 7 days is sent as 7 days (4.6.1)"; "client: tickets: over 7 days is illegal_parameter, zero is discarded, several in one record each make an event" |
| 167 | several tickets per connection, each with its own nonce, PSK and ticket_age_add | OpenSSL `test_extra_tickets`, `test_tickets` | covered | "connection: several tickets per handshake, each different" |
| 168 | a NewSessionTicket with an empty ticket is decode_error; unknown extensions and early_data in it are accepted | BoGo SendEmptySessionTicket-TLS13, CustomTicketExtension-TLS13, TLS13-ExpectTicketEarlyDataSupport | covered | "NewSessionTicket: nonce 0..255, ticket 1..2^16-1, extensions 0..2^16-2" |
| 169 | obfuscated_ticket_age is the age plus ticket_age_add | BoGo TLS13-TestValidTicketAge-Client | covered | "rfc8448 resumed: the client's PSK offer and binder, then its refusal of 0-RTT" |
| 170 | a client uses each ticket once | rustls `test_tls13_client_resumption_does_not_reuse_tickets` | gap | (left to the caller, which holds the sessions; rfc8446.md row 87 is partial) |
| 171 | a replayed 1-RTT resumption hello gets an answer no one can finish | RFC 8446 8 (none of the five; rfc8446.md row 81) | covered | "connection: a replayed resumption ClientHello gets an answer no one can finish" |
| 172 | the ticket key rotates; the previous key still opens | BoGo TicketCallback-Renew-TLS13 | covered | "connection: key rotation keeps one previous key" |
| 173 | external PSKs | OpenSSL `test_tls13_psk`; s2n `s2n_psk_test`, `s2n_self_talk_psk_test` | out of scope: external PSKs other than the server's own tickets | |

## Early data (rejection only)

| # | Behaviour | Seen in | Status | Our test |
|---|---|---|---|---|
| 174 | the server rejects 0-RTT and skips the client's early data within a budget; past it the connection fails | BoGo SkipEarlyData-TLS13, SkipEarlyData-TooMuchData-TLS13; rustls `rejected_early_data_is_skipped` | covered | "server: rejected early data is skipped within its budget, refused past it" |
| 175 | without early_data in the hello, an undecryptable record is bad_record_mac | BoGo SkipEarlyData-OmitEarlyDataExtension-TLS13 | covered | "server: rejected early data is skipped within its budget, refused past it" |
| 176 | after a HelloRetryRequest, the client's early data (application_data with no key) is skipped within the budget, then the second hello completes | BoGo SkipEarlyData-HRR-TLS13, SkipEarlyData-HRR-TooMuchData-TLS13; OpenSSL `test_early_data_skip_hrr`, `test_early_data_skip_hrr_fail` | gap | (the record rule is unit-tested in "application_data without keys is refused unless early data is skipped"; the server path is not) |
| 177 | a second hello that still offers early_data is refused | BoGo SkipEarlyData-SecondClientHelloEarlyData-TLS13 | gap | (not implemented: the second hello's early_data is ignored) |
| 178 | EndOfEarlyData when early data was not accepted is unexpected_message | BoGo EarlyData-SkipEndOfEarlyData-TLS13 | covered | "server: a client Certificate, EndOfEarlyData or second ClientHello is unexpected_message" |
| 179 | early_data in EncryptedExtensions, not offered, is unsupported_extension | BoGo ServerAcceptsEarlyDataOnHRR-Client-TLS13 | covered | "client: EncryptedExtensions it did not ask for" |
| 180 | sending or accepting 0-RTT, EndOfEarlyData, the early exporter, ticket age skew | BoGo EarlyData-Client-TLS13, EarlyData-Server-TLS13, TLS13-TicketAgeSkew-*, ExportKeyingMaterial early tests; OpenSSL `test_early_data_*`; rustls `early_data_*` | out of scope: 0-RTT | |

## Limits

| # | Behaviour | Seen in | Status | Our test |
|---|---|---|---|---|
| 181 | a handshake message larger than the storage is refused as soon as its header is read | Go `TestEarlyLargeCertMsg`, `TestLargeCertMsg`; BoGo LargeMessage, LargeMessage-Reject | covered | "reassembly: a message larger than the storage is refused"; "connection: storage too small for a Certificate split across records" |
| 182 | the number of extensions is bounded | decision 0047's bound (none of the five) | covered | "extension count: 32 accepted, 33 refused" |
| 183 | a flood of empty records is bounded | BoGo SendEmptyRecords, AlternateEmptyRecordsAndWarningAlerts; OpenSSL 70-test_sslrecords "Too many in context empty records test" | gap | (not implemented: empty application_data records are accepted without a count) |
| 184 | a flood of user_canceled alerts is bounded | BoGo SendUserCanceledAlerts-TooMany-TLS13; Go `TestWarningAlertFlood` | gap | (not implemented) |
| 185 | a flood of change_cipher_spec records inside the window is bounded | BoGo TooManyChangeCipherSpec-Client-TLS13, TooManyChangeCipherSpec-Server-TLS13 | gap | (not implemented) |
| 186 | output buffers too small fail cleanly or seal what fits and resume | rustls `stream_write_respects_output_limit`; s2n `s2n_key_update_test` ("send buffer just large enough for KeyUpdate record") | covered | "connection: an output buffer too small for the hello is internal_error"; "connection: an output buffer too small for the server's flight fails cleanly"; "connection: a write into a small buffer seals what fits, and resumes" |

## Exporter (7.5)

| # | Behaviour | Seen in | Status | Our test |
|---|---|---|---|---|
| 187 | both sides export the same value; it depends on label, context and length; a resumed connection has its own | BoGo ExportKeyingMaterial-, -Small-; OpenSSL `test_export_key_mat`; Go `TestHandshakeClientExportKeyingMaterial` | covered | "connection: exporters (7.5) agree and depend on the label, context and length"; "exporter (7.5) from the simple trace's exporter master secret, against hashlib" |
| 188 | no export before the handshake completes | BoGo NoEarlyKeyingMaterial-Client-InEarlyData- | covered | "connection: exporters (7.5) agree and depend on the label, context and length" |
| 189 | an output over 255 hash lengths is refused | rustls `test_tls13_exporter_maximum_output_length` | covered | "connection: exporters (7.5) agree and depend on the label, context and length" |
| 190 | the value equals a real peer's | OpenSSL `test_export_key_mat` | covered | `tls_interop` "vtr server exporter (RFC 8446 7.5) equals s_client's", "vtr client exporter (RFC 8446 7.5) equals s_server's" |

## record_size_limit (RFC 8449)

None of the five suites tests record_size_limit; the nearest are BoGo MaxSendFragment-TLS13,
rustls `handshakes_complete_and_data_flows_with_gratuitous_max_fragment_sizes` and s2n
`s2n_record_size_test`, which size records on the sending side.

| # | Behaviour | Seen in | Status | Our test |
|---|---|---|---|---|
| 191 | offered with the provider's value, and only with the feature; a server without it ignores the client's | RFC 8449 4 | covered | "client: record_size_limit is offered, checked, enforced and honoured (RFC 8449)"; "server: record_size_limit is answered, enforced and honoured (RFC 8449)" |
| 192 | a value under 64 is illegal_parameter; one over 2^14 + 1 is taken as 2^14 + 1; unsolicited in EncryptedExtensions is unsupported_extension | RFC 8449 4 | covered | "client: record_size_limit is offered, checked, enforced and honoured (RFC 8449)"; "server: record_size_limit is answered, enforced and honoured (RFC 8449)" |
| 193 | a protected record past our limit is record_overflow, either side | RFC 8449 4 | covered | "client: record_size_limit is offered, checked, enforced and honoured (RFC 8449)"; "server: record_size_limit is answered, enforced and honoured (RFC 8449)" |
| 194 | every protected record we send (flight, Finished, data) is within the peer's limit; a Finished split by it still ends at the key change | RFC 8449 4; BoGo MaxSendFragment-TLS13 | covered | "client: record_size_limit is offered, checked, enforced and honoured (RFC 8449)"; "server: record_size_limit is answered, enforced and honoured (RFC 8449)" |
| 195 | rejected early data larger than our limit is skipped; a record that opens is held to it | RFC 8449 4, RFC 8446 4.2.10 | covered | "server: rejected early data larger than its record_size_limit is skipped (RFC 8446 4.2.10, RFC 8449 4)" |
