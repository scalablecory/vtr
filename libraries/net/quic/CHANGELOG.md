# Changelog: quic

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- Changed: a stream that is open only because the peer used a higher one (RFC 9000 3.2)
  has no record, no `stream_opened` and no write until a frame names it, and a peer gets
  credit for the streams that it used alone. Added: `works_for()`, for a server whose work
  for a stream goes on after the stream's end: the peer gets no other one for it until
  then. Fixed: a PATH_RESPONSE waits for the congestion window, and a PATH_CHALLENGE past
  it leaves no record; a peer that sent challenges, or changed between two addresses, and
  acknowledged nothing was sent 1,200 bytes and cost a record for each of its packets. A
  stream's record goes back also when a STOP_SENDING or a second RESET_STREAM of it is
  lost after its end, and a client at its limit hears of more as soon as it has
  acknowledged our resets.
  Usage guide unchanged: none of its programs is affected.
- Added: `tell_acknowledged()`, after which `event_kind::acknowledged` names each stream
  of which more has arrived, and `stats::stream_frames`.
- Changed: a connection has any number of streams at once, each with its record from a
  pool while it is open, and a packet's record while it is on its way.
  `lean_connection_storage` is gone: a composition gives the two pools
  (`connection_pools::memory()`),
  `connection_storage<Streams, StreamBuffer, CryptoBuffer>` has no number of packets any
  more, and `config::max_streams_bidi` is a limit only where a program sets one (it was
  8). Gone with what they answered: `config::ring_timeout`, `stream_error::no_memory`,
  `stats::evicted_records`, and the hazards "Dry pools end connections" and "A client that
  sends a byte in order every few seconds keeps its rings". New hazard: "A byte that
  nobody reads holds a whole ring". An `event_kind::writable` comes from acknowledgments
  alone.
- Changed: without memory the program ends (decision 0295). A client, a spare ID or a
  place for a send that finds none is no longer refused, kept for later or done without. A
  datagram pool that doesn't grow is asked before it is empty, and is waited for as
  before.
Usage guide unchanged: its pools grow.
- Changed: the end of a long write that filled its send buffer waits for a full packet
  while acknowledgments are due, also when that write was a flush; bytes whose flush was
  taken whole never wait. It went in a small packet each time before: 300,000 bytes from a
  buffer of 32 KiB take 258 datagrams instead of 272, and 221 instead of 263 with larger
  ones. And STREAM_DATA_BLOCKED goes in the packet of the window's last bytes where it
  fits, not in one of its own.
  Usage guide unchanged: its programs write and flush as before.
- Added: `larger_datagrams`, for a connection whose memory has one
  (`connection_memory::larger`): after 16 full datagrams it asks its path with one probe
  for datagrams of 1,444 bytes, and uses them where they arrive. `connection::datagram`
  says with `asks` that it is such a probe: one that the socket refuses is not `missed`.
  Usage guide unchanged: its programs run over sockets that may cut a datagram into
  fragments, where it must not be used.
- Changed: a datagram that the socket refuses as too large for the link
  (`io::whole_datagram_socket`) is a lost one for the driver. It ended `serve` before.
  Usage guide unchanged: nothing of it is a caller's.
- Fixed: a stream could stand still for good when many packets were lost and those sent
  again had another size than the first ones. The receiver remembers 7 gaps now and keeps
  its eighth range for bytes in order, which it dropped before; and a sender whose probe
  timeout has no answer sends each stream's first missing bytes and no others, not those
  of its oldest packet.
  Usage guide unchanged: nothing of it is a caller's.
- Fixed: the driver made datagrams for a network card that had no place for them, and the
  connection took them for sent. It asks a socket that can say so (`room_to_send()`) before it
  makes one; without room the connection keeps its turn.
- Fixed: a client's driver that found no buffer, or no room, for a datagram waited for its
  connection's next timer, which knows nothing of it. It tries again after 1 ms, doubling to
  16, as the server's does.
Usage guide unchanged: both are the driver's, and no call of it changes.
- Added: `connection::share_packets()`, `holds()` and `release_held()`, for a server that
  writes for all streams of a connection: what they wrote with `io::more` goes in packets
  that they fill together. A server handler's `gathers(connection&)` lets the tasks that
  are ready run once before the connection's next turn, when no other connection is ready
  and no datagram waits. Without the call a stream's `io::more` is what it was, its
  writer's promise.
  Usage guide unchanged: its programs write each stream alone.
- Changed: over a socket whose sends cost less together (`io::together_datagram_socket`)
  a server has up to 16 datagrams on their way instead of one: 32 clients answered in one
  moment take about half as many system calls. Nothing changes for a handler, but for one
  that stops its server when all is said: it asks the new `driver::sends_pending()` first,
  and has an `all_sent()` for the last datagram of a connection that has gone.
  Usage guide unchanged: a server's program is the same.
- Fixed: `stop_sending` did nothing for a stream that had arrived whole, and who then read
  no more kept its place for good, so the peer could open one less. It drops the stream's
  bytes now.
  Usage guide unchanged: its programs read each stream to its end.
- Added: `endpoint::take_clients(false)` refuses every new client (CONNECTION_REFUSED)
  without a slot, and `endpoint::live()` counts the connections that are not yet closed:
  for a server that ends.
- Fixed: a CONNECTION_CLOSE that the socket had no room for was never sent again.
- Removed: a server handler's `no_turn()`. Nobody needs it: a server that ends refuses who
  comes.
- Added: `connection::unsent(stream)`, the octets written that have not been in a packet,
  and one for an end that has not,
  and a server handler's `missed(connection&)`, told when the socket did not take one of a
  turn's packets: for a server that says when its bytes are on the wire.
Usage guide unchanged: it drives a connection by hand, and these are for a server above
it.
- Fixed: a `connection::write` that names no mode is sent at the connection's next turn.
  It was held until a packet was full, and for good when nothing followed; that is
  `io::more`, which a caller names (decision 0293).
- Changed: `connection::write` takes an `io::write_mode` (decision 0293). A write that was
  held until a packet was full, `write_option::none`, is `io::more`.
- Fixed: when a datagram came to a server from a client's new address with a repeated
  Handshake packet in front, the 1-RTT packet behind it was dropped (RFC 9000 12.2).
- Added: `endpoint::refuse(connection)`, which ends a connection as one that a server
  takes no more (CONNECTION_REFUSED), for a limit that is known only after the handshake.
- Added: `tls_factory::make_room` and `endpoint::make_room`, for a factory with a limit: a
  client that has proven its address ends as many old unproven handshakes as that takes,
  or none when there are too few; without them it is one, whatever the limit.
  `endpoint::outcome::evicted` names the last of them. When one ended and there is still
  no session, that one is told, and the client is put off instead of refused.
- Changed: `endpoint::gave_way` is `quic::gave_way`.
Usage guide unchanged: a server on several cores needs these, and the guide has none.
- Added: `connection::idle_period()`, the idle timeout in force, for whoever sends PINGs to
  keep a quiet connection open.
- Added: an endpoint's slots can come and go while it serves (`endpoint::use_slots`,
  `add_slot`, `take_slot`), for a server that has memory for whoever comes; `unproven()`,
  `closing()` and `free_slots()` beside `in_use()`; `drop_unproven()`, for a limit that
  other kinds of connections share; `require_retry()`, to change it while it serves.
  The usage guide names it beside the server's two slots.
- Added: a connection whose memory comes on demand, `lean_connection_storage` over two
  buffer pools (`connection_memory.hpp`): an idle connection holds no stream's ring and
  nothing of its handshake. `connection_storage` is as it was, and so is what goes on the
  wire. New for it: `connection_pools`, which the connections share,
  `config::ring_timeout`, `stats::no_memory`, `stream_error::no_memory` and
  `handshake_memory()`; hazards "Dry pools end connections" and "A client that sends a
  byte in order every few seconds keeps its rings". The one-way streams that a connection
  opens have three small rings of its own (`SmallRings`), so they send when the pool is
  dry too. Such a connection keeps nothing once it is `closed`: bytes that were not read
  by then are gone. The fuzz target `quic_on_demand_fuzz` compares it with fixed storage.
- Changed: a client that has not proved its address gets a Retry, no refusal, when the
  `tls_factory` has no session for it or there is no memory for its handshake. One that
  has proved it takes the place of a handshake that has not. So a factory that refuses is
  asked twice for each client.
- Fixed: a full server ended handshakes of honest clients that were a few milliseconds
  old, taking them for forged ones: such a client thought that it was connected and got a
  stateless reset. A handshake now keeps its place for `endpoint::unproven_for`; who has
  proven its address meanwhile gets no answer and comes again (`endpoint_stats::put_off`).
  One that gives way after that is told so with CONNECTION_REFUSED. That datagram is not
  for who came: `endpoint::outcome::evicted` has its address when `reply` is one, and
  `driver::serve` sends it there.
- Fixed: a forged Initial with a CONNECTION_CLOSE, alone or behind a ClientHello, held a
  slot for three PTOs, during which nothing else could have it at a server without
  records. It now gives way before any handshake.
- Fixed: when many clients spoke at once, most of all when a crowd closed its connections,
  the system dropped what its buffer did not hold, and the slots of those whose goodbye was
  lost stayed taken until the idle timeout. `driver::serve` now takes what waits at the
  socket into memory of its own, at most 8 MiB, when the socket can hand it out
  (`io::waiting_datagram_socket`). Hazard "A burst larger than 8 MiB is cut".
- Fixed: `driver::serve` and `run` called a coroutine for each send and each wait, and one
  that found no memory ended the server for all its connections. They need no memory once
  they run.
- Usage guide unchanged: a server's program is the same; what its driver keeps of a burst
  and whom a full endpoint puts off is in the README.
- Added: `tls_factory::done`, called once for each session that `make` made, when the
  server needs it no longer: its memory can serve the next client's handshake.
- Fixed: a client whose address or port changes under way (a phone, a NAT) could lose its
  connection. A server sent nothing at all while the limit of the other address held back a
  PATH_CHALLENGE there; it closed with NO_VIABLE_PATH when a challenge to the address that
  the client had come back to was lost; it had no loss timer after falling back to that
  address; and it refused a client none of whose 1-RTT packets had arrived before the
  change, until the idle timeout.
- Fixed: a server that followed a packet back to an address it had validated did not
  challenge the one it left (RFC 9000 9.3.3), so a single datagram, copied and sent from
  the client's earlier address, could end a client that only read. Back on another host it
  also kept the congestion window and the RTT of the path it left (9.4).
- Fixed: while a client's old address was dead, the challenges sent there took from the one
  congestion window and put off the probe timer of the new path, so that 3,000 bytes
  written 1 s after a move could arrive 2.1 s later. Such packets count in neither now
  (RFC 9000 9.4), carry no ACK, and come after twice the wait each time, until something
  comes from there.
- Fixed: a server that got a packet from a third address while the second was unproven
  forgot the only proven one. Copies of a client's packets, sent from two new addresses,
  could so end a client that only read, with NO_VIABLE_PATH. A connection holds three
  paths now; an unproven one gives way before a proven one, and the server goes back to
  the proven one that it left last (RFC 9000 9.3.2).
- Fixed: a server whose client seemed to come back, again and again, to an address that is
  being validated sent it one PATH_CHALLENGE and then data, which was lost there. Each
  return draws a challenge now, within the deadline of the first.
- Fixed: an address of the client's that had missed one deadline was given up at the next
  packet from elsewhere, though the client had answered from it since. An acknowledgment
  of what was sent there ends the doubt. Hazard "A stranger between a dead address and the
  client can keep it".
- Fixed: a repeated PATH_CHALLENGE had the data of the first. Each has its own now (RFC 9000
  8.2.1, 13.3), and an answer to any of the last four proves the address.
- Fixed: packets sent to a client's old host and acknowledged after its move to another
  still gave the new path an RTT sample and a larger window (RFC 9000 9.4). And a single
  packet, copied and sent from another host, made the server forget both for the client's
  own address: it keeps them now until the new address is proven.
- Fixed: a server followed a client that moved on purpose, with a new connection ID each
  time, three times and no more (`stats::migration_refused`). It retires the client's ID of
  a path that it gave up now (RFC 9000 5.1.2), so the client gives another; `cid_budget`
  bounds how many. A client does the same for a move that failed.
- Fixed: a phone that went from Wi-Fi to the mobile network got no more answers on its
  connection when its client uses an empty connection ID, and had to connect again. Such a
  client takes a new ID of the server's for the new address, and the server followed only
  one that could give an unused ID of its own, which an empty one rules out (RFC 9000
  5.1.1).
- Fixed: when the client retired every ID and gave a single one, an inactive path could get
  it, and the server went on sending with a retired one (5.1.2).
- Fixed: a client's probe that repeated nothing but NEW_CONNECTION_ID, a probing frame, did
  not bring the server to the client's new address. A PING goes beside it.
- Fixed: copies of a client's packets that keep coming from an address where it is no more
  began that address's validation anew each time. One every 20 ms held up a 1 MB download
  for more than 100 s and drew 9.3 MB there. A validation runs to its end now.
- Fixed: a client that gives two connection IDs and turned back to its earlier address
  within about 5 ms was lost, and one that came back to a proven address was refused at its
  next move. The ID of an address that the client probes is kept, and a packet from an
  address for which there is no ID is read, though the server does not go there: it may
  bring a new ID, and the server retires one that is not in use.
- Usage guide unchanged: a server follows its clients by itself, and reads and answers their
  packets as before; no call or setting changes with these repairs.
- Fixed: a server that the anti-amplification limit had held back ran no loss timer after a
  datagram lifted the limit, until it sent again (RFC 9002 A.6): with the rest of its
  flight lost, the handshake stood until the client's next probe.
- Fixed: a STOP_SENDING that the peer repeated was told to the program again
  (`event_kind::stop_sending`), and one in the same packet as a RESET_STREAM gave both
  events the later frame's code.
- Fixed: a copy of a packet that was left unacknowledged, since it had a fragment with one
  gap too many, was processed again (RFC 9000 12.3).
- Changed: `connection_memory` and `connection_storage` are in `connection_memory.hpp`,
  which `connection.hpp` includes.
- Usage guide unchanged: its programs have one connection or a few, whose memory may as
  well be there from the start; the guide for many is written with slots on demand.
- Changed: MAX_STREAMS goes with the next packet that the peer acknowledges anyway. It
  gets a packet of its own only when the peer has less than half of its streams left to
  open, says that it is blocked, or has waited for ten seconds; after one second it also
  goes with an ACK alone (README, "Limits and frames"). Each ended stream had cost a
  packet and its acknowledgement before. The limit that a peer is held to is the one it
  was told.
- Usage guide unchanged: no call or setting changes with it.
- Added: `driver::serve` tells a handler that has `no_turn()` of each datagram that gave no
  connection a turn, such as a client that was refused.
- Changed: a server's work for one datagram, due timer or new client does not grow with
  its connections (README, "Benchmarks"). An `endpoint` finds a connection by a hash index
  of its IDs and its client's reset tokens, has its connections in lists by state and in a
  timer queue, and `driver::serve` gives turns only to those that something happened to.
  The connections tell the endpoint of their IDs and states themselves; a program that
  drives them by hand changes nothing. No packet changes.
- Added: `driver::wake(connection)`, a turn for one connection of the server;
  `driver::wake()` still runs all. The end of a wait by a timer now runs only the
  connections whose timer is due: hazard "A server's connection sends in its own turn".
- Added: `connection_user`, what a protocol over QUIC keeps for a connection
  (`connection::set_user`, `user`): found without a search, and told when the connection
  is made anew or destroyed. `endpoint::slot_of` and `in_use`.
- Usage guide unchanged: `connection_user` is for a protocol library over QUIC, and
  `http3` is the one that has it.
- Added: for a driver of one's own, `endpoint::ready`, `ready_first`, `ready_all`,
  `next_turn`, `settle`, `any_ready` and `next_timeout`; for tests `consistent`.
- Fixed: a client that the socket could not send to (no route, a refusal by ICMP) made the
  driver sleep up to a second within `serve`, and ten of them stopped the server for all
  others. Such a datagram is lost and its connection's timers repeat it. A failed receive
  no longer stops the turns either.
- Fixed: a connection ID that the peer issued in the frame that retired the one in use was
  sent to without being marked as used, so its stateless reset token was not recognised.
- Changed: `endpoint` takes memory for its index from `alloc::default_pool`; it is neither
  copied nor moved, and `closed_connection` is a node of its timer queue. A client that
  there is no memory for is refused.
- Changed: a server's connection that found no buffer to send with is tried again after 1
  to 16 ms, no longer at its own next timer or datagram.
- Changed: a stateless reset is found by its token, and the connection must be at the
  source address, as before; hazard "A client's stateless reset is recognised by its token
  alone". Eight connections at most are found by one token.
- Hazard added: "All slots are there from the start".
- Added: `connection::streams_acknowledged(kind)`, true while the peer has acknowledged
  every octet and FIN written on every stream of that kind (a reset stream's are not asked
  about, nor a stream with nothing written): what HTTP/3's idle bound asks of the request
  streams before it calls a connection idle.
- Added: `connection::closing_period()`, three times the current PTO (RFC 9000 10.2): how
  long HTTP/3's stop waits after every answer is acknowledged before it closes.
- Usage guide unchanged: the guide's tasks do not bound idle connections.
- Added: `connection::send_acknowledged(stream)`, true once the peer has acknowledged a
  stream's sending end (Data Recvd or Reset Recvd, RFC 9000 3.1; a stream gone counts),
  which no loss can undo, and `connection::unacknowledged(stream)`, the octets written
  that the peer has not acknowledged (for a stream that never ends, such as HTTP/3's
  control stream).
- Usage guide unchanged: the guide's tasks do not close on acknowledgement.
- Added: `connection::send_ended(stream)`, true once a stream's sending part is done
  (Data Sent, Data Recvd or reset; a stream gone counts as done), and the driver's
  `sent(connection&)` call on a server handler that has it, after each turn's packets
  went to the socket: an event log ends a request when its FIN went out.
- Usage guide unchanged: the guide's tasks do not watch a stream's sending end.
- Fixed: `connection::close` starts its closing period (three PTOs, RFC 9000 10.2) at the
  driver's next turn, `send` or `on_timeout`, which brings the time, rather than at the
  connection's last event: a connection quiet for longer than three PTOs ended at its next
  timer check before its CONNECTION_CLOSE went. Until then `next_timeout()` is due at
  once. An endpoint's record of a retired closing connection takes its end after its
  closing datagram is built.

Usage guide unchanged: `close` is called as before; only when its closing period starts
moved.

- Fixed: `quic_hq serve` keeps 64 records of closed connections rather than 32, so its
  slots and records hold every connection h3spec's QUIC group opens (44, each closing
  for three PTOs); with 32, `quic_h3spec` saw its last cases refused with
  CONNECTION_REFUSED in some runs.

- RFC 9002 5.1: an ACK whose largest acknowledged is an ACK-only packet gives its RTT
  sample. The send times of ACK-only packets sent while something ack-eliciting is in
  flight are kept, a ring per level in `connection_memory::ack_only` as long as its
  sent-packet records (`connection_storage` lays them out: 16 bytes an entry, 1,696
  bytes more for `connection_storage<16, 8192, 4096, 64>` and its connection); one no
  longer kept is counted in `stats::missed_rtt_samples`. The known hazard "RTT samples
  only from recorded packets" becomes "RTT samples from the newest ACK-only packets
  only". A connection_memory built by hand without the rings takes no such samples. The
  sent-packet records moved from `src/send.cpp` to `src/records.cpp`.
- Usage guide: the storage sizes (626 KiB by default, 138 KiB for
  `connection_storage<4, 4096>`).

- Tests: no 1-RTT PTO before the handshake is confirmed (RFC 9002 6.2.1), seen on a client
  whose HANDSHAKE_DONE is lost (`quic_handshake_test`).

- RFC 9000 9.3.3: after an apparent migration the server validates the previous path
  too, so a copy an off-path attacker forwards no longer holds the connection on the
  attacker's path until that validation fails; with neither path answering, the
  connection ends silently with NO_VIABLE_PATH (9.3.2).
- The endpoint answers a refused Initial (no slot, or the TLS factory refuses) with an
  Initial carrying CONNECTION_CLOSE and CONNECTION_REFUSED (RFC 9000 5.2.2), and offers
  an unrouted short header to the connection at its source address, which then sees its
  client's stateless reset (10.3.1). New hazards: "Unrouted short headers go to the
  connection at their address", "A refused Initial is answered", and "RTT samples only
  from recorded packets" (old behaviour, now named).
- `connection::ping()`: a keep-alive PING for the application's timer (RFC 9000 10.1.2).
- Fixes: a STREAM frame or RESET_STREAM that changes the final size of a reset or fully
  read stream is FINAL_SIZE_ERROR (RFC 9000 4.5), and a repeated RESET_STREAM is
  accepted and told to the application once; a ClientHello that fails to build closes the
  connection at once without a packet (RFC 9001 4.8); the side that follows a peer's key
  update starts none of its own until a packet of the new phase is acknowledged (RFC 9001
  6.1, which binds both sides).
- Tests: `quic_streams_test`, `quic_handshake_test`, `quic_paths_test` and
  `quic_timing_test`, one behaviour a case, with `tests/peer.hpp`'s sniffer; the harness's
  `tap_to` names the address the server sent a datagram to.
Usage guide unchanged: `ping()` and the refusal add no task to the guide's walk-through;
the README's API list and Not supported section name them.

- A usage guide, `USAGE.md`, graded an informed demo, with tested examples: `quic_first`
  (a thermometer served over io_uring with TLS 1.3, a client's question and its answer,
  and a server name the certificate does not hold, refused with `bad_certificate`) and
  `quic_thermometer_test` (the same two applications, `examples/thermometer.hpp`, over
  the test harness's lossy link). `quic_initial` and `quic_hq --self-test` now compare
  their output with `examples/initial.out` and `examples/hq.out`.
- README in the common shape: a `Names:` line, the guide's link, "Limits and frames" with
  the storage, connection and TLS session sizes and the driver's coroutine frames, Known
  hazards before Not supported, a shorter Verification (the detail moved to
  `tests/README.md`).

- `endpoint::limit_receive`, called by `driver::serve` with its datagram pool's buffer
  size: a server the driver runs advertises what its buffers receive as
  max_udp_payload_size (under a configured value, within the send size and 65527), not
  its send size; hello-web's HTTP/3 host now advertises 2048, where it advertised 1200.
- `config::max_udp_payload_size`: the receive limit advertised as max_udp_payload_size,
  apart from the send size (`max_datagram_size`, still the default). `quic_hq` advertises
  its 2048-octet buffers, so ngtcp2's client probes the path MTU, and the interop
  runner's rebind-port and rebind-addr succeed against ngtcp2 (its tshark could not read
  the client's capture before).
- `quic_connection_fuzz`: 1-RTT packets with any frames, sealed with the handshake
  double's keys, into an established client or server, key updates included.
  `seal_packet` moves from the tests to `vtr/quic/testing/packets.hpp`, and
  `basic_harness::settle` steps the link through a bounded time without jumping to an
  idle timeout.
- `driver::serve` runs the handler once more for a connection its timer closed (the idle
  timeout), so the handler sees the closed event: before, a closed slot was skipped, and
  a server whose client went silently kept that connection's state (http3's running
  streams) until another connection turned the loop.
- A server receiving a client Initial that repeats CRYPTO data it has sends its
  unacknowledged Initial and Handshake packets again at once, at most
  `max_handshake_speedups` times a connection (RFC 9002 6.2.3). Found by the QUIC interop
  runner's handshakeloss case: quic-go's client otherwise gave up the handshake before the
  server's backed-off PTO.
- `quic_hq serve`: `--any` binds one dual-stack socket, the server's Handshake flight
  has room for 32 KiB of certificates, and `--slots` and `--trace` serve the interop
  runner's image (decision 0221), whose cases run as `quic_runner_<peer>_<case>`.
- `endpoint` takes an optional span of `closed_connection` records: when its slots run
  out, a closing or draining connection's slot goes to the new client and its record
  answers the old peer with the same CONNECTION_CLOSE, rate-limited and within three times
  the bytes received, until the closing period ends (RFC 9000 10.2.1); counted in
  `endpoint_stats::retired` and `closed_replies`. Found by h3spec, whose failing
  handshakes held every slot of `quic_hq` for three PTOs each. The closing states moved to
  `src/closing.cpp`. New hazard: **Slots of closed connections**.
- `config::send_rings`: a pool of larger send rings, lent to the streams that their own holds
  back and given back when they end. Without one nothing is lent.
- The stream and CRYPTO rings are copied in at most two pieces, not byte by byte.
- `tls_server_session<P, Signer>` runs over `P` itself when it is
  `tls::with_quic_option<...>` (decision 0217), so a composition that serves TLS over TCP
  with the same provider shares the session's `tls::server` type.
- Decision 0124 (exhaustion answered at once): `driver` no longer waits on an empty
  datagram pool. A send stays with its connection, an arriving datagram is received into
  the driver's reserve buffer and dropped, and a send refused with `no_buffer_space` is
  dropped, each counted in `driver_stats::no_buffer`; the driver suspends on the next
  receive, not on a timer.
- Decision 0093 (arming a timer cannot fail): the adapter's `timer_failures` is
  removed; `back_off` returns the `io::pause_until` awaiter.

Fixes for the adversarial review `plan/reviews/2026-12-12-p11-tls-quic-h2.md` (the TLS
adapter):
- `tls_client_session` and `tls_server_session` take `Scratch` and `Params` (and the
  client `Ticket`) as template parameters with documented defaults; the client's scratch
  was a fixed 1024 bytes, so a kept ticket of about 750 bytes or more failed every later
  connection at start (P11T-2, P11T-5). The server's default `Scratch` is 8192, the
  connection's default `CryptoBuffer`, the real bound of its flight (P11T-7).
- CRYPTO data past the end of a level TLS has left, with a gap, is PROTOCOL_VIOLATION
  (RFC 9001 4.1.3; it was kept until the level went, P11T-10).
- `quic_hq`: a `GET /N` answer is generated as it is written (no 16 MiB string per
  request), a stream past the server's eight request slots is refused with STOP_SENDING
  and RESET_STREAM, and `max_streams_bidi` matches the slots (P11T-12); `serve --retry`,
  `get --resume`, session tickets from `serve` (it issued none, so no client could
  resume), and counters of resumed handshakes, HelloRetryRequests and Retries;
  `quic_interop` covers resumption, HelloRetryRequest and Retry against aioquic both ways
  (P11T-13).

Fixes for the adversarial review `plan/reviews/2026-12-12-p11-quic.md`:
- A STREAM or CRYPTO fragment that does not fit the reassembly ranges leaves its packet
  unacknowledged, so the peer sends it again; it was acknowledged and the stream stalled
  for good (P11Q-1).
- `config::handshake_timeout` (10 s by default): a handshake that does not complete ends
  silently (`close_info::handshake_timeout`). The endpoint answers first Initials with
  Retry when free slots fall to `endpoint_config::retry_reserve` (0: none free), and a
  client with a valid token takes the slot of an unvalidated handshake
  (`endpoint_stats::evicted`): a spoofed Initial no longer holds a slot for the idle
  timeout (P11Q-2, P11Q-33). Retry tokens are checked whenever present.
- A TLS session that completes without the 1-RTT secrets closes with CRYPTO_ERROR
  (internal_error) instead of wedging (P11Q-3).
- A retired peer connection ID is not revived by a repeated NEW_CONNECTION_ID (P11Q-20);
  a server sends to a new peer address with a fresh ID, keeps the old one only for a NAT
  rebinding (the peer kept its DCID), and does not follow when it has none (P11Q-21).
- First Initials with a DCID under 8 bytes are dropped and counted in `short_initials`
  (P11Q-32).
- RETIRE_CONNECTION_ID is tracked until acknowledged: a lost one is sent again and never
  closes the connection (P11Q-34).
- `driver::serve` runs the handler and send loop of the connection a datagram went to,
  not of every slot (`driver_stats::turns`, P11Q-40).
- `stats::persistent_congestions`; tests for every review mutation that survived
  (P11Q-30); matrices `rfc9001.md` and `rfc9002.md` (P11Q-31).

## 0.1.0

Experimental. Decision 0063.

- QUIC version 1 (RFC 9000) for either role, sans-I/O over caller storage: long and short
  headers, coalesced packets, every frame type with its errors, connection IDs (issue,
  retire, the active limit, an issue budget), streams with flow control and the stream
  state machines, stream limits, idle timeout, closing and draining, stateless reset,
  Version Negotiation, Retry, path validation, client migration and the server following
  it, anti-amplification.
- Packet protection (RFC 9001): Initial secrets, AES-128-GCM, AES-256-GCM and
  ChaCha20-Poly1305 with header protection, Retry integrity, key update in both
  directions, the AEAD limits. The TLS handshake plugs in through a narrow interface
  (`vtr/quic/tls.hpp`): CRYPTO bytes per level in, handshake bytes and secrets per level
  out, transport parameters as an extension.
- Loss detection and congestion control (RFC 9002): RTT estimation, packet and time
  thresholds, the probe timeout with the anti-deadlock probe, NewReno, persistent
  congestion.
- Write options on streams: `flush_and_shutdown_write` puts FIN on the last STREAM frame;
  buffered data leaves in as few packets as fit.
- A server endpoint (routing by connection ID, Version Negotiation, Retry tokens, rate
  limited stateless resets) and a driver over any `io::datagram_socket` and
  `io::timer_service`.
