# tls tests

The evidence behind the Verification summary in `../README.md`. The mutations run so far
are listed in prose under "Mutations not in mutations.json" below: their specs were
written to the build directory of the session that ran them and are not in the tree.

## tls_trace_test

9 cases: the RFC 8448 simple, HelloRetryRequest, compatibility-mode and resumed traces
played against our server and our client: every message and record either side writes
is compared byte for byte with the trace (a test-only provider hook sends the trace's
hellos, which carry extensions we do not implement); the resumed trace's server rejects
0-RTT and skips the early data; a ticket that does not open falls back to a full
handshake. The client cases verify the trace's RSA-PSS signature with OpenSSL's libcrypto
when it is installed (SKIP otherwise).

## tls_connection_test

40 cases, client against server in memory: every suite with every group (27 combinations),
P-384 and Ed25519 credentials, an RSA-signed chain, suite preference, ALPN, SNI with
names, wildcards and IP literals, resumption (several tickets, a lifetime clamp, psk_ke
only, the identity bound, tampered, changed, replayed and expired tickets, key rotation,
another hash's suite with and without a retry, a session offered only to its server name
and resumed only under its ALPN protocol), exporters (both sides agree; label, context and
length change the output; refused before and during the handshake), KeyUpdate both ways
and when due, byte-at-a-time delivery, a part of a message held, a flipped bit, buffers
and storage too small, failing generators and signers.

## tls_quic_test

24 cases, QUIC mode, client against server through a recording `quic_handler`: each
message at its level (no records, no compatibility mode), the same secrets on both sides
per level and suite, the transport parameters both ways, bytes delivered one at a time,
ALPN required both ways, no alert record written on a refusal, transport parameters
missing either way, a legacy_session_id (PROTOCOL_VIOLATION), a KeyUpdate after the
handshake and at Initial and Handshake (unexpected_message, never PROTOCOL_VIOLATION, even
left unread at a key change or at a level left behind), bytes at a
later level, at a level left behind and left unread at a key change, a refusing handler, a
HelloRetryRequest at Initial, resumption, a TCP server refusing the extension, and the
wrappers that do not combine (`with_quic_option` among them).

## tls_connection_option_test, tls_quic_option_test

The same two files built with `VTR_TLS_QUIC_OPTION`: every server is over
`with_quic_option<P>` (decision 0217). tls_connection_option_test's 39 cases run it as a
stream server (never given `set_quic()`); tls_quic_option_test's 27 run it as QUIC's (the
24 above, the TCP case on the same type), and three more: `over_quic()` only after
`set_quic()`; a stream connection refusing `provide()` without failing, and ignoring a
`set_quic()` after its first record; a QUIC connection refusing `receive`, `write`,
`update_key` and `close`.

## tls_peer_test

44 cases: a hand-played peer (`tests/rogue.hpp`) that sends each wrong order, extension,
value, signature or Finished the RFC names, against both sides; each case checks the
alert and that nothing more is sent. record_size_limit on both sides: offered only with
the feature, below 64 refused, the limit clamped, oversized records refused with
record_overflow, our records and handshake messages split to the peer's limit, answered
only when offered.

## tls_ticket_test

9 cases: the ticket state's encoding and refusals (version 2, the binding); ticket keys'
nonces, AAD, every changed byte, rotation, a failing generator, and the 2^32
tickets-per-key limit through a test hook (`ticket_keys_test_access`).

## tls_key_schedule_test, tls_record_test, tls_handshake_test

The layers underneath against all five RFC 8448 traces and Python hashlib (the CHANGELOG
of 0.1.0 lists their coverage).

## tls_interop

33 checks; exit 77 without `openssl`. `tls_interop_peer` against OpenSSL 3's `s_server`
and `s_client`: every suite with every group each way, a HelloRetryRequest each way,
P-256, P-384, Ed25519 and RSA certificates, ALPN, SNI (unrecognized_name), resumption
each way, KeyUpdate both ways, a wrong host name (bad_certificate), the exporter's output
equal to OpenSSL's each way.

## tls_fuzz_seed_test, tls_connection_fuzz_replay

The connection corpus is what the fuzzer's seed generator writes, and replays to the end
of each conversation.

## The guide's examples

`tls_handshake_example_runs`, `tls_example_runs`, `tls_client_only_example_runs` and
`tls_server_only_example_runs` compare each example's output with its `.out` file: the
events of a whole conversation in memory, a record sealed and opened, and a refusal by
alert name on each side.

## Mutations not in mutations.json

Each was run with `tools/mutate.py`; the specs are not in the tree, so these need
rewriting as `mutations.json` entries before they can be rerun.

- The state machines (85; 83 killed): every check in the client's and server's alert
  tables (downgrade sentinels, versions and legacy_version, session ID echo, suites,
  unsolicited extensions in each message, key share group and point, each
  HelloRetryRequest rule, ALPN and SNI both sides with case, CertificateRequest and
  Certificate contexts and entry extensions, the chain bound, CertificateVerify scheme
  and signature, both Finished, the empty Certificate answer, ticket lifetime limits and
  the clamp, the post-handshake message rules, compat change_cipher_spec on both sides,
  the binder's truncation, the obfuscated age, the PSK dropped after a retry to another
  hash), the server's resumption policy (psk_dhe_ke, the identity bound, the ticket's
  hash, expiry, the binder, tickets only when asked, one nonce per ticket), the
  connection core (ignoring input after close_notify, data before keys, close_notify and
  user_canceled, the KeyUpdate answer, read-key update and record boundary, the
  key-change boundary, KeyUpdate when due, splitting large messages, the alert on
  failure, no write after close) and the ticket keys (previous key, counter nonce, AAD,
  failed rotation, state version and size); and in the example, the provider with RSA
  schemes (killed by `tls_footprint_no_rsa`).
- The compliance survey's last seven (7, all killed): no wait_finished after an accepted
  PSK (`rfc8446.md` rows 82, 83), no hash check of the resumed suite (163), no
  unsolicited-extension check (107), no cookie echo (45), close_notify as a failure in
  the core and success in `tls::stream`'s handshake (145), and no session offered (170).
- The resumption binding, exporter and record_size_limit work (24; 23 killed): the
  client's binding check, its trailing-dot and ALPN-free binding, the server's binding
  refusal (name and ALPN) and its binding input, case folding; the exporter's connected
  check, kept secret, context and label limit; record_size_limit's lower bound,
  enforcement and its off-by-one, the clamp, the content and handshake split, the answer
  only when offered, enforcement on each side; the reader's boundary fix (twice); the
  2^32 limit's off-by-one.

## Equivalent mutants

- The client's own check for an empty Certificate: x509 refuses an empty chain with the
  same decode_error, so it is equivalent with `x509_authenticator`.
- The server's check of a failed signature: without it the empty result is read,
  undefined behaviour that the writer's length bound happens to refuse with the same
  internal_error.
- Not run, equivalent: the client's early_data clause in EncryptedExtensions (early_data
  is never sent, so the unsolicited-extension check refuses it too).
- `tls_exporter`'s own 255 × Hash.length check: `hkdf_expand_label` refuses the same
  length.
