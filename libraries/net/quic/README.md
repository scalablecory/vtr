# quic

Status: experimental (0.1.0). Decision 0063.

Names: target `vtr::quic`, include `<vtr/quic/...>`, namespace `vtr::quic`.

How to use it, with tested examples: [USAGE.md](USAGE.md).

QUIC version 1 (RFC 9000, RFC 8999's invariants) with its packet protection (RFC 9001)
and loss recovery with NewReno (RFC 9002), for either role, sans-I/O over caller storage.
The TLS 1.3 handshake plugs in through a narrow interface (`vtr/quic/tls.hpp`);
`vtr/quic/tls_adapter.hpp` puts the TLS library's client and server behind it (decision
0075), and `quic_hq` runs HTTP/0.9 over QUIC against aioquic. It depends on `core`,
`crypto`, `tls` (`hkdf_expand_label`; the state machines only through the adapter's
headers), `random`, `time`, `buffer`, `pools`, `coro` and the
`async-io` concepts: no executor, `uring`, UDP stack or platform code. An application
that serves HTTP/1.1 or HTTP/2 links none of it (the footprint gates below).

- Every packet, header, frame and transport parameter rule of RFC 9000, with packet
  protection, header protection, key updates and the AEAD limits of RFC 9001.
- Streams with buffered writes, flush and FIN; flow control; connection ID issue and
  retirement; path validation and migration (the previous path validated after an
  apparent one); Retry, Version Negotiation, stateless reset, idle timeout and a
  keep-alive PING the application drives, closing and draining.
- Loss detection, the PTO and NewReno with persistent congestion (RFC 9002).
- A server endpoint routing datagrams to slots, with Retry tokens and rate-limited
  stateless resets, answering a refused client with CONNECTION_REFUSED; a driver on any
  `io::datagram_socket` and `io::timer_service`.
- The TLS library's state machines in QUIC mode behind the handshake interface.

API (each header's comments are the reference): `vtr/quic/connection.hpp`
(`connection`, `connection_storage`), `vtr/quic/endpoint.hpp`, `vtr/quic/adapter.hpp`
(`driver`), `vtr/quic/tls.hpp` (`tls_session`, `handshake_sink`),
`vtr/quic/tls_adapter.hpp` (`tls_client_session`, `tls_server_session`, their storage
parameters and defaults), `vtr/quic/recovery.hpp`, `vtr/quic/protection.hpp`
(`packet_key`), and the codecs `vtr/quic/varint.hpp`, `packet.hpp`, `frame.hpp`,
`transport_params.hpp`.

Untrusted input: every datagram (headers, frames, transport parameters, Retry and Version Negotiation), fuzzed by `quic_packet_fuzz`, and 1-RTT packets into an established connection by `quic_connection_fuzz`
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
  connection ID, Version Negotiation, Retry, stateless resets, and the records
  (`closed_connection`) that answer for closed connections whose slots went to others.
- `include/vtr/quic/adapter.hpp`: `driver`, which runs a client connection or a server
  endpoint over an `io::datagram_socket` and an `io::timer_service`; a server handler with
  `sent(connection&)` is told after each turn's packets went to the socket.
- `include/vtr/quic/testing/fake_tls.hpp`: testing support (hosted): `fake_tls`, a TLS 1.3
  handshake double with the same message flow and levels that can misbehave on request,
  and two scripted sessions.
- `include/vtr/quic/testing/harness.hpp`: testing support (hosted): `basic_harness`, a
  client and a server connection behind an endpoint on an in-memory link with seeded
  faults and a virtual clock (`settle` steps it without jumping to an idle timeout), and
  `transfer` for one-way stream transfers; used by these tests, the fuzz targets and
  `http3`'s.
- `include/vtr/quic/testing/packets.hpp`: testing support (hosted): `seal_packet`, a
  protected packet built by hand with any frames, for a misbehaving peer holding the keys.
- `fuzz/connection_fuzz.cpp`: `quic_connection_fuzz`, 1-RTT packets sealed with the
  double's keys into an established client or server (key updates included).
- `src/connection.cpp`: connection setup, receiving (packets, frames, TLS) and streams.
- `src/connection_ids.cpp`: the IDs issued by both sides, and their retirement.
- `src/closing.cpp`: the closing and draining states, the idle timeout, the AEAD limits
  and the timers.
- `src/send.cpp`: building datagrams (coalescing, padding, amplification and congestion
  limits), acknowledgements, loss detection, the probe timeout and key updates.
- `src/records.cpp`: the sent-packet records, the ACK-only packets' send times kept for
  RTT samples, and a lost packet's frames queued again.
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
- An empty datagram pool is answered at once (decision 0124), never waited out: a send
  stays with its connection (loss recovery sends it again), a datagram that arrives is
  received into the driver's one reserve buffer and dropped, and a send the socket refuses
  with `no_buffer_space` is dropped; each is counted in `driver_stats::no_buffer`. The
  driver then suspends on the next receive, not on a timer. The reserve is taken by the
  first wait that finds a buffer and held until the driver goes. A failed receive or send
  waits 1 ms, doubling to 1 s, before the next attempt.
- Entropy (connection IDs, PATH_CHALLENGE data, stateless reset bytes) and the static
  key (reset tokens, Retry tokens) come from the config and have no defaults.

## Limits and frames
- A connection's memory is its `connection_storage`, fixed when it is made: the default
  (16 streams of 16 KiB each way, 8 KiB TLS flights, 128 sent-packet records of 280 bytes
  and as many ACK-only send times of 16) is 626 KiB on x86-64,
  `connection_storage<4, 4096>` 138 KiB; the `connection` itself is 26 KiB,
  a `tls_client_session` 25 KiB and a `tls_server_session` 17 KiB (linux-gcc).
- The driver's coroutine frames, measured in `quic_first` (`tools/frames/frames.py`):
  `run` 208 bytes with `wait` 728, `send_all` 240 and `send_one` 480 on linux-gcc, 872 in
  all on linux-clang, which folds them in; `serve` 1952 on linux-gcc, 2728 on linux-clang.
  They come from the driver's `Frames` resource (`vtr::default_frames` by default, the
  allocators' bucketed pool).
- `max_frames_per_packet` (10) retransmittable frames recorded per packet;
  `max_local_cids` (8) and `max_peer_cids` (8) connection IDs; `received_ranges` (16)
  packet number ranges per space (the lowest is forgotten, and older packets count as
  duplicates); `buffer_ranges` (8) byte ranges per stream direction: an out-of-order
  fragment past that is dropped and the packet that carried it is not acknowledged, so the
  peer declares it lost and sends it again.
- `max_pending_retires` (16) of the peer's connection IDs retired and not yet
  acknowledged (RFC 9000 5.1.2 asks for twice `active_connection_id_limit`); a peer
  that makes us retire more is CONNECTION_ID_LIMIT_ERROR, a lost retirement never is.
- A stream has at most its send ring on its way in a round trip, the peer's delay of its
  ACKs included. The ring is `StreamBuffer`; with `config::send_rings` a stream that has
  had one ring acknowledged and is held back by it borrows a larger one until it ends.
- When every sent-packet record of a space is live, new data waits as for the congestion
  window; a PTO probe then evicts the oldest record, whose frames are sent again.
- The TLS flight of each level must fit `CryptoBuffer` (a certificate chain at the
  Handshake level); a larger one fails the handshake with internal_error.
- Our stream limits (`max_streams_bidi + max_streams_uni`) must fit the storage's stream
  slots; `connect` and `accept` refuse a config that does not.
- `max_udp_payload_size` (advertised, RFC 9000 18.2) is `max_datagram_size` up to 65527,
  or 0 for `max_datagram_size`; `connect` and `accept` refuse another. It is the largest
  datagram the caller's receive buffers hold whole: a peer may send up to it. A server
  endpoint that `driver::serve` runs advertises its datagram pool's buffer size
  (`endpoint::limit_receive`: under a configured value, within `max_datagram_size` and
  65527); a client sets it itself.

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
- **Slots of closed connections.** With records (`closed_connection`, the endpoint's third
  argument), a new client takes the slot of a closing or draining connection (RFC 9000
  10.2.1 lets it keep only the IDs and the close packet): the record answers the old
  peer's datagrams with the same CONNECTION_CLOSE until the closing period ends. Without a
  free record such a connection keeps its slot until its period ends. An established
  connection its peer abandoned holds its slot until the idle timeout.
- **Unrouted short headers go to the connection at their address.** A 1-RTT datagram no
  connection ID routes is offered to the connection talking to its source address, so a
  server sees its client's stateless reset (RFC 9000 10.3.1): a second scan of the slots,
  and the bytes count toward that connection's received total.
- **RTT samples from the newest ACK-only packets only.** The send times of ACK-only
  packets are kept, as many per level as its sent-packet records, so an ACK naming one as
  its largest gives the sample RFC 9002 5.1 takes; but one named after more ACK-only
  packets than that were sent behind it (a receiver acknowledging at a high rate over a
  long path) is no longer kept: no sample, counted in `missed_rtt_samples`. Fewer samples,
  never a wrong one.
- **A refused Initial is answered.** Every refusal (no slot, or a TLS session refused)
  costs one unpadded Initial with CONNECTION_REFUSED (RFC 9000 5.2.2), smaller than the
  Initial that caused it, so it amplifies nothing.

## Not supported
0-RTT, NEW_TOKEN issuance (a client ignores the frame), use of preferred_address (it is
validated), ECN, DPLPMTUD (datagrams are `max_datagram_size`, 1200 by default), QUIC
version 2, the datagram and ACK frequency extensions, pacing, CUBIC (tcp's is compiled
into tcp and cannot be shared, decision 0063), buffering of packets that arrive before
their keys (they are dropped; the peer's retransmission recovers them), client
certificates (the TLS library answers a CertificateRequest with an empty Certificate).
Three MAYs of RFC 9000 and 9002 are left out: skipping packet numbers to catch an
optimistic ACK (RFC 9000 21.4; an ACK of a packet never sent is still caught, as
PROTOCOL_VIOLATION), undoing a loss that a late ACK shows spurious (RFC 9002 7: the
window stays reduced), and an occasional PING from a side that only acknowledges (RFC
9000 13.2.4, "could": its received ranges are bounded by the range set, so its state does
not grow). A keep-alive is the application's: `connection::ping()`, called from its own
timer, more often than the idle period (RFC 9000 10.1.2); there is no keep-alive option.

## Verification
- RFC 9001 Appendix A's vectors byte for byte (`quic_protection_test`); every codec rule
  (`quic_codec_test`); RFC 9002's arithmetic (`quic_recovery_test`).
- `quic_connection_test` (42 cases): handshakes, transfers, twelve lossy and corrupting
  link seeds, flow control, key updates, migration, Retry, closing.
  `quic_misbehaviour_test` (41): each nameable peer misbehaviour closes with RFC 9000's
  error. `quic_endpoint_test` (18): routing, slots, stateless reset, Retry tokens,
  CONNECTION_REFUSED. `quic_endpoint_churn_test`: 40 random lives of 14 clients for 6
  slots, each datagram compared with a model that walks over all connections.
- One behaviour a case: `quic_streams_test` (23, stream and flow-control frames, lost
  control frames, a stream's sending end and every stream's acknowledged),
  `quic_handshake_test` (22, keys per level, Retry, Version Negotiation, key updates,
  resets, the anti-deadlock probe, no 1-RTT PTO before confirmation), `quic_paths_test`
  (8, validation, migration, NO_VIABLE_PATH), `quic_timing_test` (17, ACK timing, RTT
  samples (an ACK-only largest's too), losses, the PTO, idle and keep-alive, closing, a
  close's period from the driver's next turn) on the virtual clock.
- The simulated twin (`quic_adapter_test`), QUIC over the TLS library (`quic_tls_test`),
  aioquic in both directions (`quic_interop`), h3spec's QUIC group (`quic_h3spec`,
  decision 0220), the interop runner against quic-go and ngtcp2 (decision 0221).
- Fuzz targets `quic_packet_fuzz` (22 seeds) and `quic_connection_fuzz` (6); matrices
  `rfc9000.md`, `rfc9001.md`, `rfc9002.md`. The usage guide's examples run in ctest.
- Per-test evidence is in `tests/README.md`; the mutation specs, each killed, in
  `tests/mutations.json`. `partial: adversarial review not run`.

## Benchmarks
`benchmarks/quic_bench.cpp`: sealing and opening a 1200-byte packet under AES-128-GCM and
ChaCha20-Poly1305 (AEAD and header protection), parsing an ACK and a STREAM frame, and a
client's first datagram. Not yet measured: the machine is shared with other builds.
