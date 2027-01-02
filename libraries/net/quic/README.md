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

Untrusted input: every datagram (headers, frames, transport parameters, Retry and Version Negotiation), fuzzed by `quic_packet_fuzz`, and 1-RTT packets into an established connection by `quic_connection_fuzz` and, with memory on demand, `quic_on_demand_fuzz`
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
- `include/vtr/quic/connection.hpp`: `connection` (sans-I/O, either role), its `config`,
  `stats`, events and close information.
- `include/vtr/quic/connection_memory.hpp`: what a connection works in:
  `connection_storage`, all of it from the start, or `lean_connection_storage`, whose
  rings and handshake memory come from two pools as they are needed.
- `include/vtr/quic/larger_datagrams.hpp`, `src/larger_datagrams.cpp`: `larger_datagrams`,
  a connection's search for datagrams of 1,444 bytes where its path takes them.
- `include/vtr/quic/connection_user.hpp`: `connection_user`, what a protocol over QUIC
  keeps for a connection.
- `include/vtr/quic/endpoint.hpp`: `endpoint`, the server side of a port: routing by
  connection ID, Version Negotiation, Retry, stateless resets, the records
  (`closed_connection`) that answer for closed connections whose slots went to others, and
  whose turn it is.
- `include/vtr/quic/detail/seat.hpp`: what an endpoint keeps of a connection, inside the
  connection, and what the connection tells it.
- `include/vtr/quic/detail/stream_slot.hpp`: a stream's send and receive buffers and the
  states of its two directions.
- `include/vtr/quic/detail/id_table.hpp`: the endpoint's index of IDs and reset tokens.
- `include/vtr/quic/detail/backlog.hpp`: what came to the driver's socket while it worked.
- `include/vtr/quic/detail/together.hpp`: a server's datagrams on their way, several at
  once.
- `include/vtr/quic/adapter.hpp` (bodies in `detail/adapter_impl.hpp`): `driver`, which
  runs a client connection or a server endpoint over an `io::datagram_socket` and an
  `io::timer_service`; `wake(connection)` has one of a server's run outside its turn; a
  server handler with `sent(connection&)` is told after each turn's packets went to the
  socket, and one with `missed(connection&)` when it did not take one of them.
- `include/vtr/quic/testing/fake_tls.hpp`: testing support (hosted): `fake_tls`, a TLS 1.3
  handshake double with the same message flow and levels that can misbehave on request,
  and two scripted sessions.
- `include/vtr/quic/testing/harness.hpp`: testing support (hosted): `basic_harness`, a
  client and a server connection behind an endpoint on an in-memory link with seeded
  faults and a virtual clock (`settle` steps it without jumping to an idle timeout), and
  `transfer` for one-way stream transfers; used by these tests, the fuzz targets and
  `http3`'s.
- `include/vtr/quic/testing/pooled_storage.hpp`: testing support (hosted): one
  connection's storage with memory on demand, its pools beside it.
- `include/vtr/quic/testing/packets.hpp`: testing support (hosted): `seal_packet`, a
  protected packet built by hand with any frames, for a misbehaving peer holding the keys.
- `fuzz/connection_fuzz.cpp`: `quic_connection_fuzz`, 1-RTT packets sealed with the
  double's keys into an established client or server (key updates included), also into a
  server whose datagrams are larger ones (`larger_datagrams`).
- `fuzz/on_demand_fuzz.cpp`: `quic_on_demand_fuzz`, the same packets and writes for a
  connection with 0 to 4 rings and for one with fixed storage, which must stay alike, also
  with `larger_datagrams`.
- `src/connection.cpp`: connection setup, receiving (packets, frames, TLS) and the
  events.
- `src/streams.cpp`: a stream's slot, opening, writing, reading and ending a stream.
- `src/on_demand.cpp`: the rings and the handshake's buffer from pools, and back.
- `src/connection_ids.cpp`: the IDs issued by both sides, and their retirement.
- `src/paths.cpp`: the network paths, their validation, and a move to another address.
- `src/closing.cpp`: the closing and draining states, the idle timeout, the AEAD limits
  and the timers.
- `src/send.cpp`: building datagrams (coalescing, padding, amplification and congestion
  limits), acknowledgements, loss detection, the probe timeout and key updates.
- `src/shared_packets.cpp`: what `io::more` holds back on several streams, for who sends
  for all of them (`connection::share_packets`, `holds`, `release_held`).
- `src/records.cpp`: the sent-packet records, the ACK-only packets' send times kept for
  RTT samples, and a lost packet's frames queued again.
- `src/buffers.cpp`: `send_buffer` and `recv_buffer`, the stream and CRYPTO rings.
- `src/endpoint.cpp`: the endpoint's routing, Version Negotiation, Retry, stateless resets
  and turns; `src/endpoint_slots.cpp`: slots that come and go while it serves;
  `src/endpoint_check.cpp`: `consistent()`, for tests; `src/id_table.cpp`: the index.
- `src/packet.cpp`, `src/frame.cpp`, `src/transport_params.cpp`: the codecs.
- `src/protection.cpp`: key derivation, AEAD, header protection, Initial secrets and the
  Retry tag.
- `src/recovery.cpp`: RTT estimation and NewReno.

## Ownership, cancellation, allocation
- No exceptions, no RTTI. A connection's tables are fixed (`connection_storage`, the
  limits in `connection.hpp`); what does not fit is refused or counted in `stats`, never
  grown.
- A server's endpoint has one block of memory, the index of its connections' IDs, from
  `alloc::default_pool`. It doubles when it is half full and gives memory back as
  connections end.
- **Without memory the program ends** (decision 0295): when the heap has nothing more for
  the index, a handshake, a ring, the backlog or a frame. A datagram pool that doesn't
  grow is a limit that the program chose: the driver asks it first, and a send waits.
- An endpoint and the connections in its slots may end in either order, and another
  endpoint over the same slots takes the connections over. It needs records of closed
  connections (`closed_connection`) of its own while the first one lives.
- `receive` decrypts in place: the datagram's bytes are overwritten. `send` writes into
  the caller's buffer. Stream data is copied into the stream's send ring and held until
  acknowledged; received data waits in the stream's receive ring (its flow-control
  window) until read.
- The driver owns its leases for the duration of each operation and reuses them only
  after the operation's terminal completion; a canceled receive (the timer, `wake()`, or
  `stop`) returns its buffer before the next wait.
- Over a socket whose sends cost less together (`io::together_datagram_socket`:
  io_uring's) `serve` has up to 16 datagrams on their way, of one connection or of
  several, so one system call takes them all with the receive behind them. Each is made
  only when its buffer is there, and a server with nothing to send holds none for it.
  While they hold the pool's last buffers it receives nothing: what comes waits at the
  socket until one has ended. A connection's turn is over when the last of its datagrams
  has its answer; then its handler is told (`sent`, `missed`) and it may have another.
  `stop` takes back what is on its way, and `serve` returns when the last send has ended;
  `sends_pending()` tells a handler that stops its server whether there is one, and
  `all_sent()` is told when the last of all was of a connection that has gone. When
  `serve`'s frame is destroyed earlier, each buffer stays with the socket until the system
  is done with it. What a socket throws from a send is caught at the send (`catch (...)`,
  a conversion boundary) and leaves `serve`.
- On a stream alone, `io::more` is its writer's promise to go on: a tail that fills no
  packet stays until a `write`, a flush or the end. A server for many streams calls
  `share_packets()` instead: what they hold shares packets, goes as soon as it fills one,
  rides in any other that goes, and goes at `release_held()`. Its handler's
  `gathers(connection&)` says, after a turn, whether the connection waits for what the
  ready tasks write; they run once (`io::gives_rounds`), and then it has its next turn.
  Nobody else waits for that: who is ready has its turn first, and what has come is read
  first.
- When a write finds its send buffer full, the end of what the buffer took fills no
  packet, and its writer has more. It waits for what is written next, also when that write
  was a flush, while acknowledgments are due that bring room. Bytes before it whose flush
  was taken whole do not wait, and take it with them. It goes at once when the writer
  flushes again or ends the stream, when it heard of room and wrote nothing, and where the
  peer's window leaves no room to fill the packet. It waits only where 16 full packets of
  the stream stand before it, 2 after `share_packets()`: in a shorter buffer it goes at
  once, since over a long path its bytes would be missed.
- A driver whose socket hands out what waits keeps that in blocks of 32 KiB from the page
  heap: none until it first has worked for 0.1 ms without a look, then at most 257, and
  two when it is done with a crowd. What finds no datagram buffer stays, and is tried
  again after a millisecond.
- An empty datagram pool that doesn't grow is answered at once (decision 0124), never
  waited out: a send stays with its connection, a datagram that arrives is received into
  the driver's one reserve buffer and dropped, and a send the socket refuses with
  `no_buffer_space` is dropped (loss recovery sends it again); each is counted in
  `driver_stats::no_buffer`. The driver then suspends on the next receive. A connection
  that found no buffer keeps its turn: it is tried again when a datagram finds one, at a
  `wake()`, or after 1 ms, doubling to 16 ms. So does one whose socket says that its
  network card has no room (`room_to_send()`, as `net::udp_socket` has it): it is asked
  before a datagram is made, so none is lost there. The reserve is taken by the first wait
  that finds a buffer and held until the driver goes.
- A datagram that the socket fails to send for another reason (no route, a refusal that
  ICMP reports) is lost, as on the way, and counted in `driver_stats::socket_errors`: its
  connection's timers send it again, and no other connection waits. After a failed receive
  the next begins 1 ms later, doubling to 1 s (to 16 ms when the socket had no room),
  while turns, timers and sending go on. What ICMP reports of an earlier datagram costs a
  receive no wait the first time and 1 ms when it comes twice in a row, since anybody can
  forge it.
- Entropy (connection IDs, PATH_CHALLENGE data, stateless reset bytes) and the static
  key (reset tokens, Retry tokens) come from the config and have no defaults.

## Limits and frames
- A connection's memory is its `connection_storage`, fixed when it is made: the default
  (16 streams of 16 KiB each way, 8 KiB TLS flights, 128 sent-packet records of 280 bytes
  and as many ACK-only send times of 16) is 626 KiB on x86-64,
  `connection_storage<4, 4096>` 138 KiB; the `connection` itself is 26 KiB,
  a `tls_client_session` 25 KiB and a `tls_server_session` 17 KiB (linux-gcc).
- The driver's coroutine frames, measured in `quic_first` (`tools/frames/frames.py`):
  `run` 712 bytes on linux-gcc and 408 on linux-clang, `serve` 4168 and 3336 over
  io_uring, of which the 16 places for sends on their way are 1344 (1472 over IPv6). Each
  is one frame, taken by the call. Once it runs, the driver asks for no memory but the
  backlog's and, over such a socket, a frame for each place at its first use (296 bytes at
  most), which it keeps.
  They come from the driver's `Frames` resource (`vtr::default_frames` by default, the
  allocators' bucketed pool).
- An endpoint's work for a datagram, a due timer, a `wake(connection)` or a new client
  does not grow with its connections, but for the logarithm in the timer queue;
  `driver::wake()` without a connection runs them all. Its index has 16 to 32 bytes for
  each ID while it grows, and up to 64 after most connections have gone. A server looks at
  its socket after at most 64 turns (`driver::turns_between_looks`), after two when a
  datagram was there. The datagram's connection has the first of them; connections that
  were woken and those whose timers are due then go by turns, each kind in its order.
- Datagrams are `config::max_datagram_size` (1,200 bytes by default). A connection whose
  memory has a `larger_datagrams` (`connection_memory::larger`) asks its path for 1,444
  with one probe, after 16 full datagrams and only when there is more to send. Three lost
  probes, or three times that larger ones stopped arriving, and it waits ten minutes. Over
  a path that takes one in three of the larger ones a file of 2 MB fell back 1.65 times on
  average, 3 at most, and took 1,647 ms instead of 1,170 (simulated, 100 seeds). Its
  socket must never cut a datagram into fragments (`io::whole_datagram_socket`), or the
  probe proves nothing. Nothing of it is on by itself.
- `max_frames_per_packet` (10) retransmittable frames recorded per packet;
  `max_local_cids` (8) and `max_peer_cids` (8) connection IDs; `received_ranges` (16)
  packet number ranges per space (the lowest is forgotten, and older packets count as
  duplicates); `buffer_ranges` (8) byte ranges per stream direction, the last of them for
  bytes that come in order: an out-of-order fragment past the other 7 is dropped and the
  packet that carried it is not acknowledged, so the peer declares it lost and sends it
  again. For a peer that drops some in this way, each probe timeout after the first
  sends each stream's first missing bytes and no others.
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
- When a peer's stream has ended, it may open another once a MAX_STREAMS tells it so. That
  goes at once when the peer has less than half of its streams left to open, by the
  streams that we have seen, or says that it is blocked (STREAMS_BLOCKED). Otherwise it
  goes with the next packet that the peer acknowledges anyway; after a second also with an
  ACK alone, the answer to a PING for example; and after ten seconds in a packet of its
  own, though the peer is silent. RFC 9000 4.6 forbids to wait for STREAMS_BLOCKED: a peer
  can have opened streams that it has sent nothing on. A full congestion window holds it
  back like data, and a lost one is sent again. A connection that falls idle with less
  than all of its streams told sends one such packet, which starts its idle timeout anew.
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
- **A server's connection sends in its own turn.** `serve` runs the handler and the send
  loop of a connection when a datagram went to it or its timer is due. Who writes to
  another connection, or closes it, calls `wake(connection)`: without it the bytes wait
  for that connection's next datagram or timer.
- **All slots are there from the start.** Their number is a server's limit, and their
  memory is taken whether they are or not. With `connection_storage` that is all memory;
  with `lean_connection_storage` the rings and the handshakes' buffers are not in it.
- **Dry pools end connections.** With `lean_connection_storage` bytes for which there is
  no ring are left out, and their packet comes again. The connection whose ring has gone
  longest without progress then gives way: after `config::ring_timeout` (10 s) it is
  closed with INTERNAL_ERROR, also when it is this side's program that does not read, or a
  user who paused a long download: the web host's 30 s for that count only while there are
  rings. A
  client's one byte on a stream holds a whole ring until it is read, so a program that
  wants a limit sets one on the pools (`alloc::limited`).
  The larger rings of `config::send_rings` count too. When their pool and the `rings` pool
  have one limit together, two of them stay with their own pool, so it can take the end of
  up to three connections until another one gets a ring.
- **A client that sends a byte in order every few seconds keeps its rings.** It makes
  progress. Many such clients can hold every ring of a limited pool, and others wait until
  their own idle timeout.
- **Slots under spoofed Initials.** A handshake holds its slot until `handshake_timeout`
  (10 s by default); when slots run out (`retry_reserve`), or the memory for one more
  handshake or TLS session, first Initials get a Retry and a validated client takes the
  slot of an unvalidated handshake that is half a second old (`endpoint::unproven_for`),
  or ends as many of them as a limit of the `tls_factory` takes (`make_room`), and none
  when that would not be enough. A
  younger one may be an honest client's, whose second datagram is on its way: then the
  validated client gets no answer (`endpoint_stats::put_off`) and sends its Initial again
  about a second later. So an honest client whose proof takes longer than half a second (a
  slow way, a lost datagram) can lose its place at a full server; it is told so by a
  CONNECTION_CLOSE (CONNECTION_REFUSED), or by a stateless reset when that is lost, and
  has to connect anew. What closes before the proof, as an Initial with a CONNECTION_CLOSE
  does, gives its slot to the next client at once: for it there is no closing period when
  the slot is wanted (10.2 has a SHOULD for three PTOs), and no record. A flood of spoofed
  Initials therefore costs Retry packets (each smaller than its trigger), not slots; a
  flood of validated clients still fills them, also from one address: there is no limit
  for each.
- **Slots of closed connections.** With records (`closed_connection`, the endpoint's third
  argument), a new client takes the slot of a closing or draining connection (RFC 9000
  10.2.1 lets it keep only the IDs and the close packet): the record answers the old
  peer's datagrams with the same CONNECTION_CLOSE until the closing period ends. The
  connection that began to close first goes first, though another may end sooner. Without
  a free record such a connection keeps its slot until its period ends. An established
  connection its peer abandoned holds its slot until the idle timeout.
- **A client's stateless reset is recognised by its token alone.** A 1-RTT datagram no
  connection ID routes, whose last 16 bytes are the reset token of an ID in use, ends the
  connection at its source address (RFC 9000 10.3.1). When a client gives one token for
  more than eight of its connections, which 10.3 forbids, eight are found by it and the
  others end by the idle timeout.
- **RTT samples from the newest ACK-only packets only.** The send times of ACK-only
  packets are kept, as many per level as its sent-packet records, so an ACK naming one as
  its largest gives the sample RFC 9002 5.1 takes; but one named after more ACK-only
  packets than that were sent behind it (a receiver acknowledging at a high rate over a
  long path) is no longer kept: no sample, counted in `missed_rtt_samples`. Fewer samples,
  never a wrong one.
- **A refused Initial is answered.** Every refusal (no slot, no TLS session, or a
  handshake past a limit that the program set on its memory, for a client that has proved
  its address) costs one unpadded Initial with CONNECTION_REFUSED (RFC 9000 5.2.2),
  smaller than the Initial that caused it, so it amplifies nothing. So at a server that is
  full of connected clients a new one learns at once, after a Retry, that there is no
  place. Only when a handshake younger than half a second holds a place that may soon be
  free does it hear nothing; it asks again by itself after about a second, and is then
  taken or refused.
- **A burst larger than 8 MiB is cut.** While a server works, its socket holds what comes,
  and the system drops the rest without a word. Over a socket that hands out what waits
  (`io::waiting_datagram_socket`: Linux's, and the simulator's) the driver takes it out
  whenever it has worked for 0.1 ms without a look, and serves it in its order. It holds 8
  MiB at most, about 100,000 small datagrams; what comes then stays in the system's
  buffer, which drops the newest (Linux counts them as `drops` in `/proc/net/udp6`).
  Nothing wakes an idle server for it. One handler that runs long is not interrupted, so
  what comes during it must fit into the system's buffer. A goodbye that is lost leaves a
  connection in its slot until the idle timeout. Timers go on while datagrams wait there:
  a probe can go out, or an idle connection end, though the client's packet has come
  already.
- **A stranger between a dead address and the client can keep it.** An address that missed
  a challenge's deadline is given up once the client leaves it, unless the client
  acknowledges what was sent there since. Who receives at that address and passes it on to
  the client brings about that acknowledgment, as they could an answer to the challenge
  (the forwarding of RFC 9000 9.3.3): the server then keeps the address as its way back.

## Not supported
0-RTT, NEW_TOKEN issuance (a client ignores the frame), use of preferred_address (it is
validated), ECN, a search for the path's exact size (one larger size is tried), QUIC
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
- `quic_connection_test` (43 cases): handshakes, transfers, twelve lossy and corrupting
  link seeds, flow control, key updates, migration, Retry, closing.
  `quic_misbehaviour_test` (43): each nameable peer misbehaviour closes with RFC 9000's
  error. `quic_endpoint_test` (25): routing, slots, stateless reset, Retry tokens,
  CONNECTION_REFUSED. `quic_endpoint_slots_test` (16): slots added and taken back from
  inside the `tls_factory`, who gives way, closed or not, before its address is proven,
  and an endpoint that takes no clients. `quic_endpoint_churn_test`: 16 random lives of 14
  clients for 6 slots, each datagram compared with a model that walks over all
  connections. `quic_endpoint_names_test` (9) and `quic_id_table_test` (4): the index.
  `quic_turns_test` (27): who has a turn at a server of up to 400
  connections, also when sends or receives fail, and again over a socket whose sends cost
  less together (`quic_turns_together_test`). `quic_together_test` (19): how sends that
  are on their way at once end. `quic_larger_datagrams_test` (19): the probe, what its
  loss means, and paths that take less than they did, one way only or some of the time;
  `quic_small_link_test` (2): both sides over io_uring's sockets, whose link takes it or
  not. `quic_rounds_test` (5): connections that wait for a round of the ready tasks beside
  others, over each kind of socket. `quic_backlog_test` (8): what the driver keeps of a
  burst. `quic_shared_packets_test` (19): small writes of several streams in packets that
  they fill together, and the tail of a full send buffer.
- `quic_on_demand_test` (25): what a connection with memory on demand holds and until
  when, and its pools without a buffer. `quic_short_of_rings_test` (7): what counts of a
  packet for whose bytes there is no ring, and that nothing of it counts twice.
  `quic_shared_rings_test` (20): who gives way, and 20 clients at a few rings. Seven of
  these suites also run over such connections (`quic_connection_on_demand_test` and the
  like).
- One behaviour a case: `quic_streams_test` (32, stream and flow-control frames, when
  MAX_STREAMS goes, lost control frames, a stream's sending end and every stream's
  acknowledged), `quic_handshake_test` (22, keys per level, Retry, Version Negotiation,
  key updates, resets, the anti-deadlock probe, no 1-RTT PTO before confirmation),
  `quic_paths_test` (37, validation, migration, an address that comes back,
  NO_VIABLE_PATH), `quic_timing_test` (21, ACK timing, RTT samples (an ACK-only largest's
  too), losses, the PTO, idle and keep-alive, closing, a close's period from the driver's
  next turn) on the virtual clock.
- The simulated twin (`quic_adapter_test`), QUIC over the TLS library (`quic_tls_test`),
  aioquic in both directions (`quic_interop`), h3spec's QUIC group (`quic_h3spec`,
  decision 0220), the interop runner against quic-go and ngtcp2 (decision 0221).
- Fuzz targets `quic_packet_fuzz`, `quic_connection_fuzz` and `quic_on_demand_fuzz`;
  matrices `rfc9000.md`, `rfc9001.md`, `rfc9002.md`. The usage guide's examples run in
  ctest.
- Per-test evidence is in `tests/README.md`; the mutation specs, each killed, in
  `tests/mutations.json`. `partial: adversarial review not run`.

## Benchmarks
`benchmarks/quic_bench.cpp`: sealing and opening a 1200-byte packet under AES-128-GCM and
ChaCha20-Poly1305 (AEAD and header protection), parsing an ACK and a STREAM frame, and a
client's first datagram. Not yet measured: the machine is shared with other builds.

`benchmarks/quic_many_bench.cpp`: one step of a server's `serve` that holds so many
established connections, each picked at random, in nanoseconds. It is the cost of one
operation on one core, over a socket that is a function and a clock that the benchmark
moves: no network, no TLS and no streams, so it is not what a server with so many clients
does. "PING" is a received 1-RTT packet, every second one with the ACK that is sent; "new
client" a first Initial that is answered with a Retry.

| connections | PING | `wake(connection)` | unknown ID | new client |
|---|---|---|---|---|
| 10 | 622 | 69 | 253 | 10,771 |
| 1,000 | 750 | 192 | 294 | 11,091 |
| 10,000 | 1,404 | 506 | 381 | 10,904 |
| 50,000 | 1,395 | 742 | 565 | 10,841 |

AMD Ryzen 9 5950X, WSL2, Clang 20 (`linux-clang`), 2026-12-28, not pinned, without the
machine lock and beside other builds (load average 8.9), so the rows from 10,000 on, which
no longer fit the caches, are noisy. What it opens or seals itself is part of each PING
and unknown ID, 150 ns. `tools/check.py build -p linux-clang quic_many_bench`, then
`build/linux-clang/vtr/quic/quic_many_bench`, which takes 2 GB of memory.
