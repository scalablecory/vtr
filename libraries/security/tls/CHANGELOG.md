# Changelog: tls

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- New: `move_messages` of a connection, and `handshake_reader::move_to`: another storage
  for messages that come in several records, while no part of one is held
  (`mid_message`). `keeps_messages` says whether the storage has held anything.
Usage guide unchanged: `tls-stream`'s `resting_pages` calls it, a program doesn't.

- `write_client_hello` writes a ClientHello with no `supported_versions` and an empty or
  short extensions block as it read it, instead of failing on the 8-byte minimum that TLS
  1.3 sets for a hello carrying `supported_versions` (`handshake.cpp`).
- A usage guide, `USAGE.md`, over the examples, whose output is checked now: both sides in
  memory (`handshake.cpp`), the record layer alone (`records.cpp`) and a refusal
  (`client_only.cpp`, which now also shows that a failed connection fails again and
  writes nothing). The examples print an alert by its name (`alert_name`), not its
  number. Graded an informed demo. The README has its `Names:` line and the common
  headings.

- QUIC mode: a KeyUpdate is unexpected_message (CRYPTO_ERROR 0x010a, RFC 9001 6) at every
  level, also when it follows the message that moves TLS to the next level or arrives at
  a level TLS has left, where other bytes stay PROTOCOL_VIOLATION (4.1.3);
  `handshake_reader::unread_type()` names what `check_boundary()` refuses.

- `with_quic_option<P>` (decision 0217): one server type for both transports, a
  connection QUIC's once `set_quic()` gives it a handler (`over_quic()`), a stream's
  otherwise; `has_quic_option` and `quic_capable` name it. A program serving TLS over TCP
  and QUIC links the server's state machine once. Providers without it compile as before.
- `connection.hpp`'s larger `core` bodies moved, unchanged, into
  `detail/connection_impl.hpp`.
- `client.hpp` and `server.hpp` keep the declarations and their contracts; the member
  functions' bodies moved, unchanged, into `detail/client_impl.hpp` and
  `detail/server_impl.hpp`, which they include. No change in behaviour or API.
- The alert as a decision 0096 error domain (`alert_domain`, `to_errc`, `raise_alert` in
  `alert.hpp`): a refused certificate, signature, MAC, PSK or access is
  `authentication_failure`, internal_error and the warnings `connection_failure`, every
  other alert `protocol_failure`, each with the alert as the detail. The library itself
  still returns its refusals as values; `tls-stream` raises them.
- The client's record of the extensions it sent is an `extension_types` list holding any
  type, up to `max_extensions` (as many as `parse_client_hello` takes); a ClientHello it
  could not record whole would fail the handshake with internal_error. It was a 64-bit
  mask that dropped types of 64 and above, so a server's answer to one would have been
  refused as unsolicited.
- Other implementations' tests (`surveys/rfc8446.md`, 2026-12-13): its last 7 gaps
  closed with tests named "(survey N)": a HelloRetryRequest cookie near 2^16 bytes, a
  Certificate, a CertificateRequest and a suite of another hash in a resumed client
  handshake (the peer rig now resumes), an unsolicited server_name acknowledgement,
  close_notify during the handshake (documented: `peer_closed`, the handshake never
  completes) and ticket reuse (left to the caller, documented and tested). No behaviour
  changed.
- Experimental, not reviewed for production use (decisions 0045, 0047). The first slice
  of TLS 1.3 (RFC 8446), without the handshake state machines: the key schedule (7.1 to
  7.3, 4.6.1) over any `crypto::hash`; the record layer (5) over the three suites as
  types and a static `suite_list`; the handshake message codec (4) with the extensions in
  scope, and handshake reassembly.
- The client and server state machines (decision 0047 amendment 1), sans-I/O over a
  static provider: negotiation with HelloRetryRequest and the cookie, middlebox
  compatibility, X25519/P-256/P-384, ECDSA and Ed25519 signing, certificate
  verification through x509 (RSA only when the provider names it), SNI, ALPN,
  resumption with sealed, rotated tickets (`ticket_keys`), KeyUpdate (sent when a key is
  due, answered when requested), close_notify and alerts. 0-RTT is rejected and client
  certificates are answered with an empty Certificate. Tested against the RFC 8448
  traces byte for byte, client against server in memory, a hand-played misbehaving peer,
  a fuzz target over whole conversations and OpenSSL 3; footprint gates for no-RSA,
  server-only and client-only builds.
- Decision 0047 amendment 2: a session is bound to the server name it was issued under
  (the client offers it only to that name) and, on the server, to the ALPN protocol too
  (RFC 8446 4.6.1); the ticket state is version 2. Exporters (7.5,
  `export_keying_material`, with `with_exporter<P>`) and record_size_limit (RFC 8449,
  with `with_record_size_limit<P, N>`), each free when not selected. A key-changing
  handshake message reassembled from several records no longer fails the key-change
  boundary check. The 2^32 tickets-per-key limit is tested through a test hook.
- QUIC mode (decision 0075, RFC 9001): `with_quic<P>` runs the same state machines
  without records for QUIC (`quic_handler`, `set_quic`, `provide`): messages and secrets
  per encryption level, quic_transport_parameters (0x39) both ways, ALPN required, no
  middlebox compatibility mode, KeyUpdate refused, PROTOCOL_VIOLATION reported
  (`protocol_violation()`). A record-based server refuses quic_transport_parameters with
  unsupported_extension (8.2). A client refuses to start with an ALPN name it cannot send
  (empty or over 255 bytes, RFC 7301 3.1). `tls_quic_test`; matrix `rfc7301.md`.
- Fixes from the TLS/QUIC review (`plan/reviews/2026-12-12-p11-tls-quic-h2.md`): in QUIC
  mode a post-handshake CertificateRequest (RFC 9001 4.4) and a NewSessionTicket whose
  early_data is not 0xffffffff (4.6.1) are PROTOCOL_VIOLATION (P11T-1, P11T-3);
  `with_record_size_limit` refuses a QUIC provider and `core` one that sets both (P11T-4);
  a client whose ClientHello with its session's ticket does not fit `start`'s buffer
  offers no ticket and does a full handshake (`resumption_dropped()`, P11T-2); after a
  HelloRetryRequest the QUIC server gives the handler the second ClientHello's transport
  parameters, once (P11T-6); the server wipes the resumption master secret once its
  tickets are out (P11T-11).
- `crypto` key types without a `generate` for the provider's generator get their
  private key from its bytes (`group::generate`).
- Fixes from the phase 10 TLS review (`plan/reviews/2026-12-11-p10-tls.md`): the client
  wipes its master secret and its (EC)DHE private key once used, as the server does, and
  every wipe has a test (P10T-2, P10T-5); a server with record_size_limit skips rejected
  early data over its limit instead of failing (P10T-3); a server reports a client's
  unprotected alert refusing the ServerHello as the client's
  (`receive_rules::plain_alert_allowed`, P10T-4).
- Fixes found by tlsfuzzer and the surveys of other implementations' tests (decision
  0089): a legacy_version of SSL 3.0 or lower is protocol_version (D.5); an empty alert
  is unexpected_message; a ClientHello's unrecognized extensions past `max_extensions`
  and its shares for groups the server lacks are skipped, not refused, though every
  share must be for a group in supported_groups; a TLS 1.2 hello whose extensions block
  is under 8 bytes is protocol_version; the second ClientHello after a HelloRetryRequest
  must repeat the first but for key_share, cookie, pre_shared_key and padding, and may
  not offer early_data (4.1.2); KeyUpdate requests received while silent get one answer
  (4.6.3); more than `max_idle_records` (32) records in a row that carry nothing are
  unexpected_message.
