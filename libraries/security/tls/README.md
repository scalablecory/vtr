# tls

Status: experimental (0.1.0). Not reviewed for production use. Decisions 0045, 0047.

TLS 1.3 (RFC 8446) client and server, sans-I/O and transport-agnostic: the caller moves
bytes, the library frames, protects, parses and answers them. Everything is chosen at
compile time by a static provider (decision 0045): its cipher suites, key-exchange groups
and signature schemes are types, so a composition links only the algorithms it names, a
server-only build links no client code and the reverse. Portable, freestanding, no
allocation, no exceptions: every refusal is a `std::expected` carrying the alert to send.
Secrets and randoms come from the provider's generator (crypto's HMAC-DRBG by default),
which the caller seeds from the platform entropy source; nothing has a default seed.

## API

- `vtr/tls/provider.hpp`: `provider<suite_list<...>, group_list<...>, scheme_list<...>,
  Random>`. Groups `x25519`, `secp256r1`, `secp384r1`; schemes `ecdsa_secp256r1_sha256`,
  `ecdsa_secp384r1_sha384`, `ed25519`, `rsa_pss_rsae_sha256/384/512`,
  `rsa_pkcs1_sha256/384/512` (the last only for certificates). `default_provider` lists
  everything; `default_groups`, `default_schemes` (no RSA) and `default_suites` are the
  pieces. Optional features, selected by wrapping the provider (nothing of them is
  compiled otherwise): `with_exporter<P>` (RFC 8446 7.5:
  `export_keying_material(label, context, out)` on either side once connected) and
  `with_record_size_limit<P, N>` (RFC 8449: offers or answers N, 64 to 2^14 + 1, enforces
  it, and seals to the peer's limit; `peer_record_size_limit()`), and `with_quic<P>` (the
  handshake for QUIC, RFC 9001, below).
- `vtr/tls/client.hpp`: `client<P, Authenticator>` with `client_config` (generator, clock,
  authenticator, server name, ALPN list, a `session` to resume, middlebox compatibility,
  whether to ask for tickets). `start(out)` writes the ClientHello. `ticket()` is the
  `session` from the last NewSessionTicket (the PSK, suite, lifetime, age_add, a hash of
  the server name it is bound to; its `ticket` bytes are the caller's copy): it is offered
  only to that name (4.6.1). `alpn()`, `resumed()`, `hello_retried()`. The
  file comment lists every check on the server's messages with its alert.
- `vtr/tls/server.hpp`: `server<P, Signer>` with `server_config` (generator, clock, chain,
  signing key, ALPN list, served names, ticket sealer, tickets per handshake, lifetime,
  PSK identities tried, the early-data skip budget). `alpn()`, `server_name()`,
  `resumed()`, `server_counters()`. The file comment lists every check on the client's
  messages with its alert.
- `vtr/tls/connection.hpp` (both sides): `receive(in, out) -> step` (bytes consumed,
  bytes written, one event: `handshake_done`, `data`, `ticket`, `peer_closed`,
  `peer_canceled`, `failed`), `write(data, out)` (application data, 2^14 bytes per
  record; sends a KeyUpdate first when the key is due), `update_key(ask_peer, out)`,
  `close(out)` (close_notify), `connected()`, `read_closed()`, `write_closed()`,
  `stats()`.
- `vtr/tls/ticket.hpp`: `ticket_keys<Aead>` seals and opens the server's tickets
  (AES-256-GCM by default, a current and a previous key, `rotate(rng)`); `ticket_ref`
  is the type-erased sealer the server takes; `ticket_state` is what a ticket carries.
- `vtr/tls/authenticate.hpp`: `x509_authenticator<Schemes>` (chain validation against
  trust anchors, the host name, the clock) and `x509_signature_verifier<Schemes>`; any
  type with the same `authenticate` member may replace it.
- The layers underneath, usable alone: `key_schedule.hpp` (RFC 8446 7: `early_secret`,
  `handshake_secret`, `master_secret`, `transcript`, `hkdf_expand_label`,
  `resumption_psk`, `next_traffic_secret`), `suites.hpp` (the three suites and
  `suite_list`), `record.hpp` (5: framing, `record_protection<Suite>`, `receive_rules`),
  `handshake.hpp` (4: `parse_*` and `write_*` for every message and extension in scope,
  `handshake_reader` for reassembly), `wire.hpp`, `alert.hpp`.

QUIC mode (`vtr/tls/quic.hpp`, decision 0075): with a provider wrapped in `with_quic<P>`
the same client and server run without records. `set_quic(handler, transport_parameters)`
then `start` (client) and `provide(level, bytes, scratch)` replace `receive`; each
handshake message goes to the `quic_handler` with its encryption level, each traffic
secret with its level and direction, the peer's quic_transport_parameters (0x39) as it
arrives, and a client's tickets. No middlebox compatibility mode (a server refuses a
ClientHello with a legacy_session_id: `protocol_violation()`), ALPN required
(no_application_protocol), transport parameters required (missing_extension), a KeyUpdate
is unexpected_message, bytes at a level TLS has left are PROTOCOL_VIOLATION (RFC 9001
4.1.3, 6, 8.1 to 8.4). `write`, `update_key`, `close` and `receive` do not exist in the
mode. Over TCP, a ClientHello carrying quic_transport_parameters is unsupported_extension
(8.2). QUIC's adapter is `vtr/quic/tls_adapter.hpp` in `quic`.

Examples: `examples/handshake.cpp` (a client and server in memory: handshake, a ticket,
data both ways, close_notify both ways), `examples/server_only.cpp` and
`examples/client_only.cpp` (one side each; the footprint gates check what they link),
`examples/records.cpp` (the record layer alone).

Transport: the state machines are sans-I/O; a caller loops on `receive` over the bytes
its stream delivered and sends what each step wrote. The tests drive them over memory,
`tls_interop_peer` over blocking sockets. `tls-stream`
([../tls-stream](../tls-stream/README.md)) runs them over any `io::byte_stream` and is a
byte stream itself (HTTPS is the HTTP library over it).

Untrusted input: records (`tls_record_fuzz`), handshake messages (`tls_handshake_fuzz`)
and whole conversations against the client and the server (`tls_connection_fuzz`: eight
modes, client or server under test, with and without a HelloRetryRequest and a
resumption; the fuzzer rewrites the peer's records before they are delivered).

Footprint gate: `tls_footprint`, `tls_footprint_no_rsa`, `tls_footprint_server_only`, `tls_footprint_client_only`
Compliance matrices (`research/protocols/compliance/`): `rfc8446.md`, `rfc7301.md`, `rfc8449.md`,
`rfc9001.md`.

The first checks the record layer alone; `tls_footprint_no_rsa` that the handshake
example links no RSA, P-384, Ed25519 or ChaCha20; `tls_footprint_server_only` no client,
x509 chain verification or RSA; `tls_footprint_client_only` no server, ticket sealing,
signing or RSA.

## Files

- `include/vtr/tls/alert.hpp`: `alert`, `alert_level` and `result`, the library's error
  type (every refusal carries the alert it sends).
- `include/vtr/tls/wire.hpp`: `reader` and `writer` for the presentation language's
  integers and length-prefixed vectors; a failure latches.
- `include/vtr/tls/suites.hpp`: the three cipher suites as types and `suite_list`.
- `include/vtr/tls/provider.hpp`: the static provider: key-exchange groups, signature
  schemes (including the x509 signature mapping), `random_generator`, `provider`, and the
  wrappers that add features (`with_exporter`, `with_record_size_limit`, `with_quic`).
- `include/vtr/tls/record.hpp`: the record layer: `frame_record`, `open_plaintext` and
  `record_protection` (seal and open in place).
- `include/vtr/tls/handshake.hpp`: the handshake messages and extensions, zero-copy
  parsers, serializers and message reassembly.
- `include/vtr/tls/key_schedule.hpp`: the key schedule as three stage types,
  `hkdf_expand_label`, `traffic_keys`, `transcript`, Finished, resumption PSKs and the
  exporter.
- `include/vtr/tls/connection.hpp`: what client and server share: the step interface,
  record input and output, the transcript, secrets, application data, KeyUpdate and
  closure.
- `include/vtr/tls/client.hpp`: `client` and `client_config`, the client state machine.
- `include/vtr/tls/server.hpp`: `server`, `server_config` and `tls_signer`, the server
  state machine.
- `include/vtr/tls/ticket.hpp`: stateless session tickets: `ticket_state` and its codec,
  `ticket_sealer` and the rotating `ticket_keys`.
- `include/vtr/tls/authenticate.hpp`: `x509_signature_verifier` and
  `x509_authenticator`, which validate a server's chain with x509.
- `include/vtr/tls/quic.hpp`: `quic_handler` and `quic_level`, the handshake without the
  record layer for QUIC (`with_quic`).
- `src/handshake.cpp`: the handshake message and extension parsers, with each
  extension's allowed contexts.
- `src/record.cpp`: record framing and plaintext records.

## Ownership, cancellation, allocation

Nothing allocates or blocks. The caller owns every buffer: received bytes stay in its
input buffer, where records are opened in place; `step::data` (application data, a
ticket's bytes) is a view into that buffer or the reassembly storage, valid until the
next call. `out` must hold what one step writes (`2 * max_record` holds a server flight
with a 16 KiB chain). The reassembly storage given to the constructor bounds the largest
message split across records (a ClientHello on the server, the Certificate on the
client). A `session` holds a PSK (wiped when it dies), the hash of its server name and a
view of ticket bytes the caller copied; the caller uses each once (C.4). Secrets are
move-only and wiped on destruction and move. Once the handshake completes, both sides
have wiped their handshake traffic secrets and master secret, and the client its (EC)DHE
private key (the server's dies with the ServerHello); what remains are the traffic keys,
the resumption and exporter secrets (tested by inspecting the objects:
`tls_connection_test`, "the client wipes ...", "the server wipes ..."). Sizes on x86-64
with the default provider:
see `tls_footprint`. No coroutines, no cancellation state: dropping an endpoint drops the
connection (send `close` first for a clean close).

## Limits and frames

- Records: 2^14 bytes of plaintext, 2^14 + 256 of ciphertext (`max_record` = 16,645
  bytes); handshake messages over 2^14 are split across records when sent.
- A key seals at most `Suite::max_records` records: floor(2^24.5) for AES-GCM (5.5); a
  KeyUpdate is sent before the next write once half is used. Sequence numbers stop at
  2^64 - 2.
- 32 extensions per block, 16 key shares per ClientHello, 4 PSK identities tried, 8
  certificates per chain (the authenticator's bound; more is certificate_unknown),
  tickets of at most 512 bytes, 64 KiB of rejected early data skipped.
- Tickets: lifetime at most 7 days (the server clamps; the client refuses more), at most
  2^32 tickets per ticket key (then `seal` refuses until `rotate`).

## Known hazards

- Not independently reviewed: no production claim (decision 0045).
- A 1-RTT ticket can be replayed within its lifetime: the replayed ClientHello gets a
  ServerHello, but the replayer cannot finish the handshake (no 0-RTT is accepted, so no
  data is processed). There is no single-use list.
- A client may offer one session more than once (C.4 is a SHOULD left to the caller,
  which holds the sessions): the client offers `config.resume` as given, each time, so
  a passive observer can link the connections that carry it. Each connection hands back
  fresh tickets (`event::ticket`, `client::ticket()`); a caller that uses each ticket
  once replaces the session it offered with a fresh one (tested: `tls_connection_test`,
  "the client offers the session it is given; using a ticket once is the caller's").
- close_notify during the handshake (RFC 8446 6.1) is reported as `peer_closed`, not
  `failed`; `connected()` stays false and the handshake never completes. A caller that
  waits for `handshake_done` must stop on `peer_closed` too (`tls::stream`'s
  `handshake()` returns `connection_reset`).
- A HelloRetryRequest larger than the reassembly storage is refused
  (illegal_parameter, decision 0047): the default 16 KiB holds cookies of about 16 KB.
  With larger storage and output room, a cookie of up to about 65,000 bytes is echoed
  in a second ClientHello split across records; the largest one a HelloRetryRequest can
  carry does not fit a ClientHello's extensions, and the client fails with
  internal_error.
- The padding of a received record is stripped by scanning from the end (5.4's known
  channel); the record length bounds it.
- `step::data` dangles once the caller compacts its input buffer: use it first.

## Not supported

0-RTT data (rejected and skipped), client certificates (a CertificateRequest is answered
with an empty Certificate), post-handshake authentication, PSKs other than this server's
tickets, psk_ke, max_fragment_length, padding on send (RFC 8446 5.4 makes it optional;
no SHOULD asks for it), several key shares or credentials, TLS 1.2 and earlier,
compression.

## Verification

- `tls_trace_test` (9 cases): the RFC 8448 simple, HelloRetryRequest, compatibility-mode
  and resumed traces played against our server and our client: every message and record
  either side writes is compared byte for byte with the trace (a test-only provider hook
  sends the trace's hellos, which carry extensions we do not implement); the resumed
  trace's server rejects 0-RTT and skips the early data; a ticket that does not open
  falls back to a full handshake. The client cases verify the trace's RSA-PSS
  signature with OpenSSL's libcrypto when it is installed (SKIP otherwise).
- `tls_connection_test` (37): client against server in memory: every suite with every
  group (27 combinations), P-384 and Ed25519 credentials, an RSA-signed chain, suite
  preference, ALPN, SNI with names, wildcards and IP literals, resumption (several
  tickets, a lifetime clamp, psk_ke only, the identity bound, tampered, changed, replayed
  and expired tickets, key rotation, another hash's suite with and without a retry, a
  session offered only to its server name and resumed only under its ALPN protocol),
  exporters (both sides agree; label, context and length change the output; refused
  before and during the handshake), KeyUpdate both ways and when due, byte-at-a-time
  delivery, a flipped bit, buffers and storage too small, failing generators and signers.
- `tls_quic_test` (13): QUIC mode, client against server through a recording
  `quic_handler`: each message at its level (no records, no compatibility mode), the same
  secrets on both sides per level and suite, the transport parameters both ways, bytes
  delivered one at a time, ALPN required both ways, transport parameters missing either
  way, a legacy_session_id (PROTOCOL_VIOLATION), a KeyUpdate, bytes at a later level, at
  a level left behind and left unread at a key change, a refusing handler, a
  HelloRetryRequest at Initial, resumption, and a TCP server refusing the extension.
- `tls_peer_test` (44): a hand-played peer (`tests/rogue.hpp`) that sends each wrong
  order, extension, value, signature or Finished the RFC names, against both sides;
  each case checks the alert and that nothing more is sent. record_size_limit on both
  sides: offered only with the feature, below 64 refused, the limit clamped, oversized
  records refused with record_overflow, our records and handshake messages split to the
  peer's limit, answered only when offered.
- `tls_ticket_test` (9): the ticket state's encoding and refusals (version 2, the
  binding); ticket keys' nonces, AAD, every changed byte, rotation, a failing generator,
  and the 2^32 tickets-per-key limit through a test hook
  (`ticket_keys_test_access`).
- `tls_key_schedule_test`, `tls_record_test`, `tls_handshake_test`: the layers
  underneath against all five RFC 8448 traces and Python hashlib (see the CHANGELOG of
  0.1.0 for their coverage).
- `tls_interop` (33 checks; exit 77 without `openssl`): `tls_interop_peer` against
  OpenSSL 3's `s_server` and `s_client`: every suite with every group each way, a
  HelloRetryRequest each way, P-256, P-384, Ed25519 and RSA certificates, ALPN, SNI
  (unrecognized_name), resumption each way, KeyUpdate both ways, a wrong host name
  (bad_certificate), the exporter's output equal to OpenSSL's each way.
- `tls_fuzz_seed_test`, `tls_connection_fuzz_replay`: the connection corpus is what the
  fuzzer's seed generator writes, and replays to the end of each conversation.
- Mutations of the state machines (`tools/mutate.py`, 85 in all; 83 killed): every
  check in the client's and server's alert tables (downgrade sentinels, versions and
  legacy_version, session ID echo, suites, unsolicited extensions in each message, key
  share group and point, each HelloRetryRequest rule, ALPN and SNI both sides with case,
  CertificateRequest and Certificate contexts and entry extensions, the chain bound,
  CertificateVerify scheme and signature, both Finished, the empty Certificate answer,
  ticket lifetime limits and the clamp, the post-handshake message rules, compat
  change_cipher_spec on both sides, the binder's truncation, the obfuscated age, the
  PSK dropped after a retry to another hash), the server's resumption policy (psk_dhe_ke,
  the identity bound, the ticket's hash, expiry, the binder, tickets only when asked, one
  nonce per ticket), the connection core (ignoring input after close_notify, data before
  keys, close_notify and user_canceled, the KeyUpdate answer, read-key update and record
  boundary, the key-change boundary, KeyUpdate when due, splitting large messages, the
  alert on failure, no write after close) and the ticket keys (previous key, counter
  nonce, AAD, failed rotation, state version and size); and in the example, the provider
  with RSA schemes (killed by `tls_footprint_no_rsa`). Survivors: the client's own
  check for an empty Certificate (x509 refuses an empty chain with the same
  decode_error, so it is equivalent with `x509_authenticator`), and the server's check of
  a failed signature (without it the empty result is read, undefined behaviour that the
  writer's length bound happens to refuse with the same internal_error). Equivalent and
  not run: the client's early_data clause in EncryptedExtensions (early_data is never
  sent, so the unsolicited-extension check refuses it too). Specs:
  `build/tls_sm_mutations*.json` in the session; rerun with `tools/mutate.py --spec`.
- Mutations of the survey's last seven (2026-12-13; 7, all killed): no
  wait_finished after an accepted PSK (rows 82, 83), no hash check of the resumed suite
  (163), no unsolicited-extension check (107), no cookie echo (45), close_notify as a
  failure in the core and success in `tls::stream`'s handshake (145), and no session
  offered (170).
- Mutations of amendment 2 (24; 23 killed): the client's binding check, its trailing-dot
  and ALPN-free binding, the server's binding refusal (name and ALPN) and its binding
  input, case folding; the exporter's connected check, kept secret, context and label
  limit; record_size_limit's lower bound, enforcement and its off-by-one, the clamp, the
  content and handshake split, the answer only when offered, enforcement on each side;
  the reader's boundary fix (twice); the 2^32 limit's off-by-one. Survivor, equivalent:
  `tls_exporter`'s own 255 × Hash.length check (`hkdf_expand_label` refuses the same
  length). Specs: `build/tls_rfc_mutations*.json`.
- Benchmarks (`tls_bench`): seal and seal+open of a 16 KiB record with each suite. Not
  yet measured (the development machine is shared); the handshake is not yet measured
  either.
- Requirement matrix: `research/protocols/compliance/rfc8446.md`.
