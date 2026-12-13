# quic

Status: experimental (0.1.0). Decision 0063.

QUIC version 1 (RFC 9000, RFC 8999's invariants) with its packet protection (RFC 9001)
and loss recovery with NewReno (RFC 9002), for either role, sans-I/O over caller storage.
The TLS 1.3 handshake plugs in through a narrow interface (`vtr/quic/tls.hpp`);
`vtr/quic/tls_adapter.hpp` puts the TLS library's client and server behind it (decision
0075), and `quic_hq` runs HTTP/0.9 over QUIC against aioquic. It depends on `core`,
`crypto`, `tls` (`hkdf_expand_label`; the state machines only through the adapter's
headers), `random`, `time`, `buffer`, `pools`, `coro` and the
`async-io` concepts: no executor, `uring`, UDP stack or platform code. An application
that serves HTTP/1.1 or HTTP/2 links none of it (the footprint gates below).

- `vtr/quic/varint.hpp`, `packet.hpp`, `frame.hpp`, `transport_params.hpp`: the
  variable-length integer reader and writer; long and short headers (any version's
  invariant fields), packet number encoding and decoding, Version Negotiation, Retry with
  its integrity tag, stateless resets; every frame type with its encoding rules
  (FRAME_ENCODING_ERROR for each malformed form); transport parameters with every check
  of RFC 9000 18.2.
- `vtr/quic/protection.hpp`: `packet_key` (AES-128-GCM, AES-256-GCM, ChaCha20-Poly1305;
  key, IV and header protection key from a secret by "quic key", "quic iv", "quic hp";
  the next key phase by "quic ku"), the Initial secrets, header protection, the AEAD
  limits.
- `vtr/quic/tls.hpp`: what QUIC needs from TLS. `tls_session::start` and `provide` take
  CRYPTO bytes per encryption level; the session answers through `handshake_sink`
  (`write_handshake` per level, `set_write_secret` and `set_read_secret` per level and
  suite); the transport parameters travel as an opaque extension both ways. An alert
  becomes CRYPTO_ERROR (0x100 + alert); what RFC 9001 calls a PROTOCOL_VIOLATION
  (`tls_status::protocol_violation()`) closes with that.
- `vtr/quic/tls_adapter.hpp` (headers only, decision 0075): `tls_client_session<P,
  Authenticator>` and `tls_server_session<P, Signer>`, the TLS library's state machines
  in QUIC mode (`tls::with_quic`): CRYPTO data per level, secrets per level to packet
  protection, quic_transport_parameters (0x39), ALPN required, no middlebox
  compatibility mode, no TLS KeyUpdate, no 0-RTT. Each owns its reassembly storage, a
  scratch buffer for the largest message it writes and the peer's transport parameters,
  each a template parameter with a documented default (the header's comment; review
  P11T-5, P11T-7): `tls_client_session<P, A, Reassembly = 16384, Ticket = 1024, Scratch
  = Ticket + 1024, Params = 1024>`, `tls_server_session<P, Signer, Reassembly = 4096,
  Scratch = 8192, Params = 1024>`. Peer transport parameters over `Params` bytes fail the
  handshake with CRYPTO_ERROR internal_error. A client keeps the last ticket of up to
  `Ticket` bytes (`ticket()`, to resume with); a resumed session whose ClientHello does
  not fit `Scratch` is not offered and the handshake is a full one (P11T-2). The server's
  whole Handshake flight must fit the connection's `CryptoBuffer` (8192 by default) as
  well as one message `Scratch`. A server endpoint's tls_factory makes one per slot
  (`reset()` or re-construct for a slot used again).
- `vtr/quic/connection.hpp` (`src/connection.cpp` receives, `src/send.cpp` sends,
  handles ACK frames and recovers; the other sources are under "Files"): `connection` over `connection_storage<Streams, StreamBuffer, CryptoBuffer,
  SentPackets>`. `receive(datagram, from, local, now)`, `send(out, now)` (one datagram
  of coalesced packets, padded where RFC 9000 14.1 and 8.2 say), `next_timeout` and
  `on_timeout`, `poll_event`; streams with `open_stream`, `write(id, data,
  write_option)`, `read`, `reset_stream`, `stop_sending`; `close`, `migrate`,
  `update_keys`. Connection IDs are issued up to the peer's limit and an issue budget,
  retired on request; paths are validated with PATH_CHALLENGE; a server follows a client
  to a new address after validation; Retry, Version Negotiation, stateless reset, idle
  timeout and the closing and draining periods are handled.
- `vtr/quic/recovery.hpp`: the RTT estimator and NewReno, alone. The connection runs loss
  detection (packet and time thresholds), the PTO with the client's anti-deadlock probe,
  and persistent congestion over consecutive lost packets of one space.
- `vtr/quic/endpoint.hpp`: the server side of a port. It routes datagrams to the slots by
  DCID, starts a connection for a valid client Initial (1200 bytes, a first DCID of 8
  bytes or more), answers Version Negotiation, Retry (`require_retry`, or when free slots
  fall to `retry_reserve`; HMAC tokens bound to the address, the IDs and the time), and
  stateless resets (smaller than their trigger, at least 21 bytes, rate limited).
- `vtr/quic/adapter.hpp`: `driver<Socket, Timers>` runs a client connection (`run`) or
  an endpoint (`serve`) on any `io::datagram_socket` and `io::timer_service`, calling the
  application's handler each turn; failures back off (1 ms doubling to 1 s).

Write options (phase 11): `write(id, data, write_option::none)` buffers; new bytes leave
once a packet's worth is buffered (`max_datagram_size - 64`). `flush` sends what is
buffered now; `flush_and_shutdown_write` also sets FIN on the last STREAM frame (a FIN-only
frame only when nothing is left to send). Buffered data leaves in as few packets as fit
(`quic_connection_test` "quic write options: ...": 5000 bytes leave in five 1200-byte
packets).

Untrusted input: every datagram (headers, frames, transport parameters, Retry and Version Negotiation), fuzzed by `quic_packet_fuzz`
Footprint gate: `quic_footprint`, `http_hello_no_quic_footprint`, `http2_hello_no_quic_footprint`

## Files

- `include/vtr/quic/types.hpp`: the shared vocabulary: versions, `transport_error`,
  encryption levels, `cipher_suite`, `role`, `connection_id`, `path_address` and the
  `stream_id` helpers.
- `include/vtr/quic/varint.hpp`: variable-length integers and the bounded `reader` and
  `writer` every codec uses (a writer remembers that it ran out).
- `include/vtr/quic/ranges.hpp`: `range_set`, a fixed-capacity set of disjoint ranges
  with the three overflow choices (refuse, merge, drop the lowest).
- `include/vtr/quic/packet.hpp`: header parsing up to the protected packet number, packet
  number encoding and recovery, and Version Negotiation, Retry and stateless reset
  packets.
- `include/vtr/quic/frame.hpp`: `frame` and `parse_frame` for every version 1 frame type,
  and one writer per type.
- `include/vtr/quic/transport_params.hpp`: `transport_parameters` and their encoding and
  validation.
- `include/vtr/quic/protection.hpp`: `packet_key` (AEAD and header protection), the
  Initial secrets, the Retry tag, `expand_label` and the AEAD usage limits.
- `include/vtr/quic/recovery.hpp`: `rtt_estimator`, the loss detection constants and the
  `new_reno` congestion controller.
- `include/vtr/quic/tls.hpp`: `tls_session` and `handshake_sink`, the interface between a
  connection and a TLS 1.3 handshake.
- `include/vtr/quic/tls_adapter.hpp`: `tls_client_session` and `tls_server_session`, the
  `tls` library's handshake in QUIC mode behind `tls_session`.
- `include/vtr/quic/connection.hpp`: `connection` (sans-I/O, either role, over
  `connection_storage`), its `config`, `stats`, events and close information, and the
  stream send and receive buffers.
- `include/vtr/quic/endpoint.hpp`: `endpoint`, the server side of a port: routing by
  connection ID, Version Negotiation, Retry and stateless resets.
- `include/vtr/quic/adapter.hpp`: `driver`, which runs a client connection or a server
  endpoint over an `io::datagram_socket` and an `io::timer_service`.
- `src/connection.cpp`: connection setup, receiving (packets, frames, TLS), streams,
  closing and timers.
- `src/send.cpp`: building datagrams (coalescing, padding, amplification and congestion
  limits), acknowledgements, loss detection, the probe timeout and key updates.
- `src/buffers.cpp`: `send_buffer` and `recv_buffer`, the stream and CRYPTO rings.
- `src/endpoint.cpp`: the endpoint's routing, Version Negotiation, Retry and stateless
  resets.
- `src/packet.cpp`, `src/frame.cpp`, `src/transport_params.cpp`: the codecs.
- `src/protection.cpp`: key derivation, AEAD, header protection, Initial secrets and the
  Retry tag.
- `src/recovery.cpp`: RTT estimation and NewReno.

## Ownership, cancellation, allocation
- No heap, no exceptions, no RTTI. Every table is fixed (`connection_storage`, the limits
  in `connection.hpp`); what does not fit is refused or counted in `stats`, never grown.
- `receive` decrypts in place: the datagram's bytes are overwritten. `send` writes into
  the caller's buffer. Stream data is copied into the stream's send ring and held until
  acknowledged; received data waits in the stream's receive ring (its flow-control
  window) until read.
- The driver owns its leases for the duration of each operation and reuses them only
  after the operation's terminal completion; a canceled receive (the timer, `wake()`, or
  `stop`) returns its buffer before the next wait.
- Entropy (connection IDs, PATH_CHALLENGE data, stateless reset bytes) and the static
  key (reset tokens, Retry tokens) come from the config and have no defaults.

## Limits
- `max_frames_per_packet` (10) retransmittable frames recorded per packet; `max_local_cids`
  (8) and `max_peer_cids` (8) connection IDs; `received_ranges` (16) packet number ranges
  per space (the lowest is forgotten, and older packets count as duplicates);
  `buffer_ranges` (8) byte ranges per stream direction: an out-of-order fragment past
  that is dropped and the packet that carried it is not acknowledged, so the peer
  declares it lost and sends it again.
- `max_pending_retires` (16) of the peer's connection IDs retired and not yet
  acknowledged (RFC 9000 5.1.2 asks for twice `active_connection_id_limit`); a peer
  that makes us retire more is CONNECTION_ID_LIMIT_ERROR, a lost retirement never is.
- When every sent-packet record of a space is live, new data waits as for the congestion
  window; a PTO probe then evicts the oldest record, whose frames are sent again.
- The TLS flight of each level must fit `CryptoBuffer` (a certificate chain at the
  Handshake level); a larger one fails the handshake with internal_error.
- Our stream limits (`max_streams_bidi + max_streams_uni`) must fit the storage's stream
  slots; `connect` and `accept` refuse a config that does not.

## Not supported
0-RTT, NEW_TOKEN issuance (a client ignores the frame), use of preferred_address (it is
validated), ECN, DPLPMTUD (datagrams are `max_datagram_size`, 1200 by default), QUIC
version 2, the datagram and ACK frequency extensions, pacing, CUBIC (tcp's is compiled
into tcp and cannot be shared, decision 0063), buffering of packets that arrive before
their keys (they are dropped; the peer's retransmission recovers them), client
certificates (the TLS library answers a CertificateRequest with an empty Certificate).

## Known hazards
- **The TLS library is not independently reviewed** (its README): QUIC's handshake is as
  strong as it. A connection built on a `tls_session` other than the adapter (a test
  double) authenticates nothing.
- **The driver uses one socket.** Client migration to a second local socket is the
  connection's API (`migrate`) and is tested sans-I/O; the driver does not wire a second
  socket.
- **Routing is a linear search** of the endpoint's slots: fine for tens of connections.
  The driver's `serve` then runs the handler and send loop of the connection the
  datagram went to (and of those whose timer is due), not of every slot; a handler that
  writes to another connection calls `wake()` so that one sends too.
- **Slots under spoofed Initials.** A handshake holds its slot until
  `handshake_timeout` (10 s by default); when slots run out (`retry_reserve`), first
  Initials get a Retry and a validated client takes the slot of an unvalidated handshake.
  A flood of spoofed Initials therefore costs Retry packets (each smaller than its
  trigger), not slots; a flood of validated clients still fills them.

## Verification
- `quic_protection_test`: RFC 9001 Appendix A byte for byte: the Initial secrets, keys,
  IVs and hp keys (A.1); the client's and the server's Initial packets protected and
  opened again (A.2, A.3); the Retry tag (A.4); the ChaCha20-Poly1305 short header packet
  and the key update secret (A.5); AES-256-GCM, tampering, header protection bounds.
- `quic_codec_test`: RFC 9000 A.1's integers, A.2 and A.3's packet numbers, every header
  type and truncation, every frame written and parsed back, 20 malformed frames, every
  transport parameter rule. `quic_recovery_test`: RFC 9002's RTT and NewReno arithmetic.
- `quic_connection_test`: the connection's own third Initial (after two PTOs) is RFC 9001
  A.2's packet byte for byte, and a server opens A.2's packet and hands the exact
  ClientHello to TLS; handshakes; 100 KB transfers each way; the write options; twelve
  fixed seeds of a link with 10% loss, 5% duplication, 20% reordering and 3% corruption,
  and one with 30% loss; small flow-control windows; stream limits; RESET_STREAM and
  STOP_SENDING; key updates by either side and by interval; migration; idle timeout;
  closing; stateless reset; Version Negotiation (and one not echoing our IDs); Retry (and
  one whose SCID is our DCID); the 3x amplification limit; three cipher suites;
  STREAMS_BLOCKED once per limit; the idle timeout's three-PTO floor; the server's
  padding of ack-eliciting Initials; the confidentiality limit forcing key updates;
  failed path validation on either side (9.3.2), a server with disable_active_migration,
  NAT rebinding against intentional migration (9.5); a lost RETIRE_CONNECTION_ID; a
  long outage detected as persistent congestion. 33 cases.
- `quic_misbehaviour_test`: 38 cases (the integrity limit among them): each nameable peer
  misbehaviour (flow control at both levels, stream limits, stream states, final sizes,
  ACKs of unsent packets, frames only a server sends, CID retirement and issue abuse, a
  repeated NEW_CONNECTION_ID for an ID we retired, unknown and truncated frames,
  reserved bits, empty packets, CRYPTO overflow, STREAM in an Initial, a coalesced packet
  with another DCID, TLS alerts, a bad Finished, a session complete without 1-RTT
  secrets, missing and invalid transport parameters, a second key update before our
  ACK) closes with the error RFC 9000 names, and the frame type; old-phase packets open
  with the previous key; only authenticated datagrams earn amplification credit;
  resource exhaustion (retirement loops against the issue budget, PATH_CHALLENGE floods,
  reassembly ranges, whose dropped fragments come again from a real sender, packet
  number gaps, a full sent-packet ring, slots) leaves the connection working.
- `quic_endpoint_test`: routing, slots, short Initials and short first DCIDs, Version
  Negotiation, stateless reset size and rate, a reset loop that shrinks to nothing,
  Retry tokens, Retry under slot pressure, a spoofed Initial that cannot hold the only
  slot, the handshake deadline.
- `quic_adapter_test` (the simulated twin): a client and an endpoint on the simulator's
  datagram sockets and the executor's timers, a clean link and four seeds of jitter, 8%
  loss and 5% duplication; a datagram runs only its own connection's handler; and the
  same with the TLS library's handshake (`quic_hq`'s composition: certificates, ALPN
  hq-interop), clean and lossy.
- `quic_tls_test`: QUIC over the TLS library (tls_adapter.hpp) in the in-memory harness:
  a certificate-authenticated handshake and 100 KB each way, each of the three suites, a
  HelloRetryRequest, six lossy seeds, Retry (retry_source_connection_id authenticated),
  resumption with a ticket from a CRYPTO frame at 1-RTT; no ALPN protocol in common
  (CRYPTO_ERROR 0x178 on both sides), an unknown CA and a wrong name (the client's
  alert), a session's protocol violation (PROTOCOL_VIOLATION, not CRYPTO_ERROR).
- `quic_interop` (exit 77 without aioquic or openssl): aioquic 1.9.3's client against
  `quic_hq serve` (two requests, 50 KB, and an h3-only client refused with 0x178), and
  `quic_hq get` against aioquic's server (a greeting and 70 KB). aioquic is found in
  `$VTR_AIOQUIC_PYTHON` or `~/.local/opt/aioquic-*/bin/python` (a venv installed from
  PyPI wheels whose SHA-256 matched PyPI's published digests).
- Matrices: `rfc9000.md`, `rfc9001.md`, `rfc9002.md` in
  `research/protocols/compliance/`. Examples: `quic_initial` (a first flight, no
  network), `quic_hq` (HTTP/0.9 over QUIC with real TLS on io_uring; `--self-test` runs
  in ctest).
- Fuzz target `quic_packet_fuzz` (headers, frames, transport parameters, the endpoint, a
  client's Initial-level frame processing, raw datagrams), 22 seeds in `fuzz/corpus`.
- Mutations (`tools/mutate.py --spec tests/mutations.json`): 56 of 56 killed (each
  entry names the behaviour and the test that catches it; 23 from the review's fixes, 2
  for the TLS adapter's PROTOCOL_VIOLATION; the TLS side's QUIC mode has its own 15 in
  `libraries/security/tls/tests/quic_mutations.json`). Not in the spec: the eviction's
  own requeue of the evicted record's frames (`slot_for_record`) is, today, an equivalent
  mutant: records are evicted only by PTO probes, and the PTO has just requeued the same
  oldest record. It stays as a guard for any future evicting sender.
- The harness fails a run that floods (256 datagrams from one side at one instant) or
  stops virtual time, so a send loop is a failed check, not a hang.
- Compliance: `research/protocols/compliance/rfc9000.md` (68 rows; the partial ones name
  their gaps). Interop with another implementation waits for real TLS.
- `partial: adversarial review not run`.

## Benchmarks
`benchmarks/quic_bench.cpp`: sealing and opening a 1200-byte packet under AES-128-GCM and
ChaCha20-Poly1305 (AEAD and header protection), parsing an ACK and a STREAM frame, and a
client's first datagram. Not yet measured: the machine is shared with other builds.
