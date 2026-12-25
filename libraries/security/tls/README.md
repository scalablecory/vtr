# tls

Status: experimental (0.1.0). Not reviewed for production use. Decisions 0045, 0047.

Names: target `vtr::tls`, include `<vtr/tls/...>`, namespace `vtr::tls`.

TLS 1.3 (RFC 8446) client and server, sans-I/O and transport-agnostic: the caller moves
bytes, the library frames, protects, parses and answers them. Everything is chosen at
compile time by a static provider (decision 0045): its cipher suites, key-exchange groups
and signature schemes are types, so a composition links only the algorithms it names, a
server-only build links no client code and the reverse. Portable, freestanding, no
allocation, no exceptions: every refusal is a `std::expected` carrying the alert to send.
Secrets and randoms come from the provider's generator (crypto's HMAC-DRBG by default),
which the caller seeds from the platform entropy source; nothing has a default seed.
[USAGE.md](USAGE.md) shows it in use.

Each header opens with its contract; `## Files` says which holds what. The entry points:

- `vtr/tls/provider.hpp`: `provider<...>` names the suites, groups and signature
  schemes compiled in (`default_provider` lists everything); the optional features are
  wrappers that compile nothing unless chosen: `with_exporter<P>` (RFC 8446 7.5),
  `with_record_size_limit<P, N>` (RFC 8449), `with_quic<P>` (RFC 9001, below) and
  `with_quic_option<P>` (a server of both transports, below).
- `vtr/tls/client.hpp`: `client<P, Authenticator>` and `client_config`;
  `vtr/tls/server.hpp`: `server<P, Signer>` and `server_config`. Each file comment lists
  every check on the peer's messages with its alert.
- `vtr/tls/connection.hpp`: what both sides share: `receive`, `write`, `update_key`,
  `close`, and the events a step reports.
- `vtr/tls/ticket.hpp` (`ticket_keys<Aead>`, the server's ticket sealer) and
  `vtr/tls/authenticate.hpp` (`x509_authenticator<Schemes>`, replaceable by any type
  with the same `authenticate` member).
- The layers underneath, usable alone: `key_schedule.hpp`, `suites.hpp`, `record.hpp`,
  `handshake.hpp`, `wire.hpp`, `alert.hpp`.

QUIC mode (`vtr/tls/quic.hpp`, decision 0075): with a provider wrapped in `with_quic<P>`
the same client and server run without records. `set_quic(handler, transport_parameters)`
then `start` (client) and `provide(level, bytes, scratch)` replace `receive`; each
handshake message goes to the `quic_handler` with its encryption level, each traffic
secret with its level and direction, the peer's quic_transport_parameters (0x39) as it
arrives, and a client's tickets. No middlebox compatibility mode (a server refuses a
ClientHello with a legacy_session_id: `protocol_violation()`), ALPN required
(no_application_protocol), transport parameters required (missing_extension), a KeyUpdate
is unexpected_message at every level, other bytes at a level TLS has left are
PROTOCOL_VIOLATION (RFC 9001
4.1.3, 6, 8.1 to 8.4). `write`, `update_key`, `close` and `receive` do not exist in the
mode. Over TCP, a ClientHello carrying quic_transport_parameters is unsupported_extension
(8.2). QUIC's adapter is `vtr/quic/tls_adapter.hpp` in `quic`.

Both transports in one server type (decision 0217): over `with_quic_option<P>` a server
connection is QUIC's once `set_quic()` gives it a handler before its first input
(`over_quic()`), a stream's otherwise, so a program that serves TLS over TCP and QUIC
links one copy of the state machine. Each QUIC difference above is then a branch on the
handler; on a QUIC connection `receive` fails and `write`, `update_key` and `close` refuse
(internal_error), on a stream connection `provide` refuses, and a `set_quic()` after a
record arrived is ignored. A client does not take it.

Examples, the guide's: `examples/handshake.cpp` (a client and server in memory:
handshake, a ticket, data both ways, close_notify both ways), `examples/client_only.cpp`
(a client refused by a server's alert), `examples/records.cpp` (the record layer alone);
and `examples/server_only.cpp` (the server's side alone). The footprint gates check what
the one-sided ones link.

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
  type (every refusal carries the alert it sends); `alert_domain`, `to_errc` and
  `raise_alert`, how a driver that throws (decision 0096: `tls-stream`) raises a
  connection's alert as a vtr failure with the alert as its detail.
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
- `include/vtr/tls/detail/connection_impl.hpp`: the bodies of that shared core's larger
  member functions.
- `include/vtr/tls/client.hpp`: `client` and `client_config`, the client state machine,
  declared with their contracts.
- `include/vtr/tls/detail/client_impl.hpp`: the bodies of `client`'s member functions.
- `include/vtr/tls/server.hpp`: `server`, `server_config` and `tls_signer`, the server
  state machine, declared with their contracts.
- `include/vtr/tls/detail/server_impl.hpp`: the bodies of `server`'s member functions.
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

- RFC 8448's traces byte for byte against both sides (`tls_trace_test`); client against
  server in memory over every suite and group, resumption, exporters and KeyUpdate
  (`tls_connection_test`); QUIC mode (`tls_quic_test`); both again with every server over
  `with_quic_option` (`tls_connection_option_test`, `tls_quic_option_test`).
- A hand-played peer sending each wrong message the RFC names, against both sides
  (`tls_peer_test`); ticket sealing (`tls_ticket_test`); the layers underneath against
  RFC 8448 (`tls_key_schedule_test`, `tls_record_test`, `tls_handshake_test`).
- Interoperation with OpenSSL 3 both ways (`tls_interop`).
- Fuzzed records, handshake messages and conversations, with the corpus checked by
  `tls_fuzz_seed_test`.
- Requirement matrix: `research/protocols/compliance/rfc8446.md`.

Per-test evidence is in `tests/README.md`, with the mutations run so far and the
equivalent mutants; `tests/mutations.json` holds the specs of the extension record's.

## Benchmarks

`tls_bench`: seal and seal+open of a 16 KiB record with each suite. 2026-12-16, Intel
Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), linux-clang (clang 20,
optimized), under the measurement lock on a quiet machine (1-minute load 0.77 to 1.08,
no other work), `tools/bench/collect.py --runs 5 tls_bench`, fastest median of five:

| Suite | seal (µs) | seal and open (µs) |
|---|---|---|
| AES-128-GCM (portable) | 1,151 | 2,301 |
| AES-256-GCM (portable) | 1,492 | 2,982 |
| ChaCha20-Poly1305 | 69.1 | 138.0 |

The portable AES is about 17 times slower than ChaCha20-Poly1305 here.

The suites with the CPU's AES instructions, and the handshakes. 2026-12-23, AMD Ryzen 9
5950X (32 hardware threads, not pinned) under WSL2, another machine than the one above;
linux-clang (clang 20, optimized), under the measurement lock on a quiet machine (1-minute
load 0.46 to 1.02, the benchmark's own), `tools/bench/collect.py --runs 5`, fastest median
of five. Browser processes were alive on the Windows side, outside WSL's load average:
differences under about 3% are not shown.

| Suite | seal (µs) | seal and open (µs) |
|---|---|---|
| AES-128-GCM (CPU) | 3.41 | 6.81 |
| AES-256-GCM (CPU) | 3.92 | 7.82 |
| AES-128-GCM (portable) | 658 | 1,320 |
| AES-256-GCM (portable) | 876 | 1,754 |
| ChaCha20-Poly1305 | 35.1 | 70.1 |

| Handshake, one side's work | µs |
|---|---|
| full, server (signs with ECDSA P-256) | 532 |
| full, client | 1,106 |
| resumed, server | 320 |
| resumed, client | 298 |

The handshakes before and after P-256 signing got a table of the generator and SHA-2 and
the wipes got cheaper (crypto's README). The same day, machine, compiler and caveat, with
`--ab`; 1-minute load 0.92 to 1.21:

| Handshake, one side's work | Before (µs) | After (µs) |
|---|---|---|
| full, server (signs with ECDSA P-256) | 550 | 410 |
| full, client | 1,143 | 1,139 |
| resumed, server | 330 | 325 |
| resumed, client | 308 | 303 |

Only the first row shows a difference.
