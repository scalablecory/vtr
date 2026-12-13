# 0075: The TLS state machines in QUIC mode, and QUIC's TLS adapter

- Status: proposed (decided by Claude under the owner's 2026-12-09 delegation; a record Claude writes stays proposed until the owner accepts it)
- Date: 2026-12-12
- Phase: 11
- Governs: `libraries/net/quic/`, `libraries/security/tls/`

## Context
Decision 0063 put a narrow interface between `quic::connection` and a TLS 1.3 handshake
(`vtr/quic/tls.hpp`: `tls_session` and `handshake_sink`) and left the real adapter for
when the TLS state machines landed. They have (decisions 0045, 0047): `tls::client` and
`tls::server` share `detail::core`, which frames, seals and opens records. RFC 9001 needs
the same handshake without records: messages handed over per encryption level (4.1.3),
the traffic secrets exported instead of record keys (4.1.4, 5.1), the
quic_transport_parameters extension (8.2), ALPN required (8.1), no middlebox
compatibility mode (8.4), no KeyUpdate (6), no EndOfEarlyData (8.3), and the alerts
reported to QUIC instead of sent (4.8). The record-based TLS must not pay for any of it
(pay-for-use), and the TLS library must not depend on `quic` (quic depends on tls).

## Alternatives
- **A. A compile-time mode of the existing state machines, selected by the provider
  (`tls::with_quic<P>`, like `with_exporter` and `with_record_size_limit`).** `core` gets
  a `quic_handler` (an interface in `vtr/tls/quic.hpp`, owned by TLS, implemented by the
  adapter): `emit` hands each message to it at the write level instead of framing a
  record, `set_read_key`/`set_write_key` hand it the secret and advance the level,
  `provide(level, bytes)` replaces `receive`. The QUIC state lives in a
  `[[no_unique_address]]` member that is empty without the mode; `receive`, `write`,
  `update_key` and `close` do not exist in QUIC mode (constraints), and every QUIC branch
  is `if constexpr`. One handshake implementation, one set of checks.
- B. A second handshake driver for QUIC over the codec (`handshake.hpp`): a parallel copy
  of every negotiation rule and alert, which would drift from the record-based one.
- C. A record shim: run the record-based machines and strip records on the way out, add
  fake records on the way in. It would still derive and use record keys, could not tell
  levels apart without parsing, and would send change_cipher_spec and alerts.

The adapter (in `quic`):
- **A. `vtr/quic/tls_adapter.hpp`, headers only: `tls_client_session<P, A>` and
  `tls_server_session<P, Signer>` implement `quic::tls_session` over the TLS machines,
  owning the reassembly storage, a scratch buffer for the largest message written and a
  copy of the peer's transport parameters.** A composition that names neither links
  none of it (the transport stays one compiled object, decision 0063).
- B. Compiled into `quic`'s sources: would force a provider and signer choice on every
  QUIC user.

PROTOCOL_VIOLATION: RFC 9001 names it (not an alert) for handshake bytes at a level TLS
has left (4.1.3) and for a ClientHello with a legacy_session_id (8.4). `quic::tls_status`
gains a `violation` flag and `error()` (CRYPTO_ERROR 0x100 + alert, or
PROTOCOL_VIOLATION); the TLS machines report it through `protocol_violation()`.

## Decision
A in both cases. Also, as RFC 9001 8.2 requires of an implementation that knows the
extension, a record-based server refuses a ClientHello carrying quic_transport_parameters
with unsupported_extension (one extension lookup in the record-based server).

## Consequences
- QUIC handshakes are authenticated by certificates (the x509 authenticator) and resume
  with the TLS library's tickets (bound to the server name and ALPN protocol as over TCP).
- 0-RTT stays not offered: the client never sends early_data, the server never accepts it.
- The QUIC-mode handshake shares every negotiation check with the record-based one; its
  own rules are tested in `tls_quic_test` and end to end in `quic_tls_test`.
- Revisit: when 0-RTT is wanted (the ticket's max_early_data_size of 0xffffffff, the
  transport parameters remembered with the ticket, RFC 9001 4.6), or when another QUIC
  version needs different labels.

## Amendment 1 (2026-12-12, review P11T)
The fresh-session review (`plan/reviews/2026-12-12-p11-tls-quic-h2.md`) found the
following; the decision stands, with these changes:
- PROTOCOL_VIOLATION also for a post-handshake CertificateRequest (RFC 9001 4.4) and a
  NewSessionTicket whose early_data is not 0xffffffff (4.6.1); 0xffffffff is accepted (no
  0-RTT is sent with it). The connection also refuses CRYPTO data that extends past the
  end of a level TLS has left when it never reaches TLS (a gap, 4.1.3): `on_crypto` checks
  once the next level's read keys are in.
- `with_record_size_limit` and `with_quic` refuse each other in either order, and `core`
  refuses a provider that sets both by hand.
- The adapter's storage is configurable, with documented defaults:
  `tls_client_session<P, A, Reassembly, Ticket, Scratch = Ticket + 1024, Params>` and
  `tls_server_session<P, Signer, Reassembly, Scratch = 8192, Params>`. A client whose
  ClientHello with a kept ticket does not fit its scratch offers no ticket and does a full
  handshake (`tls::client::start`, both modes): a ticket's size is the server's choice,
  and a server must not be able to stop the client from reconnecting. The server's
  Scratch default follows the connection's default CryptoBuffer (8192), the real bound of
  the server's whole Handshake flight.
- The server hands QUIC the transport parameters of the ClientHello it answers with a
  ServerHello (the second after a HelloRetryRequest), once: the connection applies what
  the transcript goes on with.
- The server wipes the resumption master secret once its tickets are out (the QUIC
  machine lives as long as the connection).

## Evidence
- RFC 9001 4.1, 4.4, 4.6.1, 4.8, 5.1, 6, 8.1 to 8.4 (rfc-editor.org text, read 2026-12-12).
- `libraries/security/tls/include/vtr/tls/connection.hpp`, `client.hpp`, `server.hpp`, read
  2026-12-12.
