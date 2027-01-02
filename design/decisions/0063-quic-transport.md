# 0063: QUIC: sans-I/O transport, the TLS handshake interface, fixed pools and recovery

- Status: auto-accepted (decided by Claude under the owner's 2026-12-09 delegation; implemented before the owner could accept it, 2026-12-17)
- Date: 2026-12-11
- Phase: 11
- Governs: `libraries/net/quic/`, `tools/interop/fetch-ordinary.sh`,
  `tools/interop/aioquic-requirements.txt`

## Context
Phase 11 asks for `quic` (RFC 9000 transport, RFC 9001 TLS mapping, RFC 9002 recovery and
congestion control, RFC 8999 invariants, migration) and for write options on QUIC streams,
as the transport under HTTP/3. Phase 11 requires a decision record before each item.

The architectural rules apply: portable code with no allocation, exceptions or OS calls;
fixed, caller-chosen limits; secrets and identifiers from a caller's entropy source with
no defaults; untrusted input fuzzed; every composition with a simulated twin; strict
pay-for-use (an HTTP/1.1-only build must link no QUIC). The TLS 1.3 client and server
state machines are being written on another branch while this lands: `libraries/security/tls`
has the key schedule, the record layer and the handshake codec, but no handshake driver
yet. QUIC carries TLS handshake messages in CRYPTO frames instead of TLS records (RFC 9001
4), so it needs a narrow interface to a handshake, not the record layer.

## Alternatives
Library shape:
- **A. One component `quic` (`libraries/net/quic`, `vtr::quic`), depending on `crypto` and
  `tls` (for HKDF-Expand-Label only) and the `async-io` concepts.** Sans-I/O like `http2`:
  datagrams in (`connection::receive`), datagrams out (`connection::send`), a timer
  (`next_timeout`, `on_timeout`), stream reads and writes as calls. Compiled once
  (`src/`), over caller storage. A datagram adapter over `io::datagram_socket` and
  `io::timer_service` in a header.
- B. Separate `quic-crypto`, `quic-recovery` and `quic` components: the parts have no
  other user (HTTP/3 uses the connection); splitting costs targets and gains nothing yet.

The TLS boundary (RFC 9001 4.1's interface, in `vtr/quic/tls.hpp`):
- **A. Two small abstract interfaces with protected non-virtual destructors (no RTTI,
  no deleting destructor):** `tls_session` (the handshake: `start`, `provide(level,
  bytes)` for CRYPTO data received in order at a level, `set_transport_parameters`, the
  peer's transport parameters once known, completion) and `handshake_sink` (implemented
  by the connection: `write_handshake(level, bytes)`, `set_read_secret(level, suite,
  secret)`, `set_write_secret(...)`). Alerts come back as a value (CRYPTO_ERROR
  0x100 + alert). The connection stays one compiled object whatever TLS sits behind it,
  and a test double or a scripted handshake plugs in the same way.
- B. A template parameter on the connection (a concept): static dispatch, but the whole
  connection becomes header code instantiated per handshake type, and the tests would
  build a second copy of it for every double.
- C. Wait for the TLS state machines: blocks the transport on another branch.
The real adapter (TLS 1.3 client and server driven through `tls_session`, carrying
`quic_transport_parameters`, extension 0x39) lands when the TLS branch does; it is a plan
sub-item.

Storage and limits (of this, the numbers of stream slots and of sent-packet records hold
no longer: each record comes from a pool, as many as there are, `connection_storage`
counts rings alone, and a peer's credit grows with its use, [the
plan](../../plan/adhoc/phase-16-quic-streams.md)):
- **A. A non-template `connection` over `connection_storage<Streams, StreamBuffer,
  CryptoBuffer, SentPackets, ...>`:** fixed stream slots, each with a send ring and a
  receive reassembly ring of fixed size (the receive ring is the stream window, so data
  inside the advertised flow-control limit always fits), per-level CRYPTO rings,
  per-space rings of sent-packet records with their retransmittable frames inline,
  bounded range sets for received packet numbers and stream ranges. Every bound is a
  template argument or a config value; exceeding one is a defined, tested, counted
  outcome (below).
- B. Pools shared across connections: better memory use for many idle connections, but
  one connection could starve the others, and the bounds would be per endpoint, not per
  connection.

Bounded structures that can overflow, and what happens:
- Received packet-number ranges: the oldest range is dropped and packets below the
  retained floor are treated as duplicates (RFC 9000 13.2.3 allows discarding old state).
- Stream and CRYPTO receive ranges: a frame that would need another gap is dropped
  (counted), and the packet that carried it is not acknowledged, so the peer declares it
  lost and sends its frames again (every frame is safe to process twice). Acknowledging
  it would make the drop permanent: the sender frees acknowledged bytes and never resends
  them (review P11Q-1, 2026-12-12; this record said "the peer retransmits it" before).
- Stream acknowledged ranges: an acknowledgement that would need another range is turned
  into a retransmission (sending acknowledged bytes again is harmless; forgetting them
  would stall the stream).
- Lost ranges: merged with their neighbour (a superset is retransmitted).
- Sent-packet records full: new data waits, as for the congestion window (evicting
  records to send new data would feed itself at one instant); a probe is never blocked:
  it evicts the oldest in-flight record, whose frames are sent again.
- Stream slots: the peer's limits (MAX_STREAMS) never exceed the slots reserved for it;
  a local open fails when none is free.
- Frames per sent packet: the builder stops adding retransmittable frames when the record
  is full.

Identifiers and secrets:
- **A. `config.entropy` (`random::entropy_ref`, no default) for connection IDs, PATH_CHALLENGE
  data and Retry/reset randomness; `config.static_key` (a 32-byte span with static extent,
  no default) keys stateless reset tokens (HMAC-SHA256 of the connection ID, RFC 9000
  10.3.2) and Retry tokens.** A composition that forgets either does not compile.
- B. A DRBG inside the connection: more state per connection; the composition can wrap
  one in an entropy source if it wants.

Recovery and congestion control:
- **A. RFC 9002 as written (Appendix A's structure): RTT estimation, packet and time
  thresholds, PTO with backoff and the client's anti-deadlock probe, persistent
  congestion, NewReno.** CUBIC is not taken from `tcp`: its CUBIC is compiled into
  `tcp.cpp` behind `VTR_TCP_CUBIC` and the TCP connection's fields, not a separable
  controller; sharing it means first extracting a controller interface from `tcp`, which
  is TCP's change to make. Recorded as not offered.
- B. CUBIC written again inside `quic`: duplicates code that should be shared.

Packet sending:
- Each `send` builds one datagram, coalescing Initial, Handshake and 1-RTT packets.
  Long-header packets always use 4-byte packet numbers (so a client's Initial is RFC
  9001 A.2 byte for byte); short headers use the RFC 9000 A.2 length rule. Client
  datagrams carrying Initial packets, and server datagrams carrying ack-eliciting Initial
  packets, are padded to 1200 bytes inside the last packet. ACK-only packets are not
  congestion controlled; probes are not blocked by the window; everything a server sends
  before address validation counts against three times what it received.
- Stream data is written into the stream's send ring. `io::write_option::none` holds it
  until a full packet's worth is buffered; `flush` sends now; `flush_and_shutdown_write`
  sends now with FIN on the last STREAM frame. The builder fills each packet with as many
  STREAM frames, from as many streams, as fit, so buffered data leaves in as few packets
  as fit (phase 11's write-options item).

Server side:
- **A. A sans-I/O `endpoint` over a fixed array of connection slots:** it routes datagrams
  by destination connection ID (by a hash index: decision 0287), creates a connection for
  a valid client Initial (at least 1200 bytes, a first DCID of at least 8 bytes), answers
  unsupported versions with Version Negotiation, answers first Initials with Retry
  (address validation by token) when asked to or when free slots fall to
  `retry_reserve` (0: when none is free), lets a client with a valid token take the slot
  of a handshake whose address was never validated, and answers short-header packets
  for unknown IDs with a stateless reset smaller than the packet that triggered it, rate
  limited. Every connection has a handshake deadline (`config::handshake_timeout`, 10 s
  by default) well under the idle timeout. Together these keep a spoofed Initial from
  holding a slot (review P11Q-2, P11Q-33, 2026-12-12).

Not offered in this cut (each in the README's "Not supported"): 0-RTT, QUIC version 2,
ECN, DPLPMTUD (datagrams stay at `max_datagram_size`, 1200 by default), the server's
preferred address, NEW_TOKEN issuance, pacing (the burst is bounded by the window), the
unreliable datagram extension, ACK frequency, CUBIC.

## Decision
A in each case.

## Consequences
- An application that does not name `quic` links none of it; `http_hello_no_quic_footprint`
  and `http2_hello_no_quic_footprint` check the HTTP/1.1 and HTTP/2 examples. check-deps forbids `http` and `http2` from depending on
  `quic`, and `quic` from depending on the executor, `uring`, TCP, the native stack or
  HTTP.
- All three TLS 1.3 AEADs are compiled in (the suite is negotiated at run time).
- A connection's memory is fixed at compile time: tens of KiB with the defaults (the
  README gives the numbers).
- The TLS adapter landed with decision 0075 (`vtr/quic/tls_adapter.hpp`, the TLS
  library in QUIC mode); QUIC interoperates with aioquic (`quic_interop`).
- Revisit: when HTTP/3 needs stream adapters (`io::byte_stream` over a QUIC stream), when
  `tcp` exposes a separable CUBIC, or when an endpoint must hold thousands of connections.

## Evidence
- CI uses CPython 3.12 on Ubuntu 24.04 x86-64 with aioquic 1.9.3, matching the
  existing supported development environment. `tools/interop/aioquic-requirements.txt`
  locks all ten transitive packages to binary wheel SHA-256 identities verified against
  each version's primary PyPI JSON metadata on 2026-12-19. The installer recreates an
  isolated venv, requires wheel hashes, checks dependencies and prints the imported
  aioquic origin. These are development test inputs, never runtime dependencies.
- RFC 9000, 9001, 9002, 8999 (rfc-editor.org text, read 2026-12-11).
- `tcp.hpp`'s build switches (VTR_TCP_CUBIC) and `tcp.cpp`'s congestion code, read
  2026-12-11.
- RFC 9001 Appendix A, reproduced byte for byte by `quic_protection_test` and by the
  client's third Initial in `quic_connection_test`.
