# quic tests

The evidence behind the Verification summary in `../README.md`. The mutations are in
`mutations.json` (`tools/mutate.py --spec libraries/net/quic/tests/mutations.json`); the
TLS side's QUIC mode has its own in `libraries/security/tls/tests/quic_mutations.json`.

## quic_protection_test

RFC 9001 Appendix A byte for byte: the Initial secrets, keys, IVs and hp keys (A.1); the
client's and the server's Initial packets protected and opened again (A.2, A.3); the
Retry tag (A.4); the ChaCha20-Poly1305 short header packet and the key update secret
(A.5); AES-256-GCM, tampering, header protection bounds.

## quic_codec_test and quic_recovery_test

`quic_codec_test` (12 cases): RFC 9000 A.1's integers, A.2 and A.3's packet numbers,
every header type and truncation, an Initial's token length past the packet and a Retry
shorter than its tag, every frame written and parsed back, 20 malformed frames, every
transport parameter rule, out-of-range values each at its edge, each server-only
parameter from a client, preferred_address (a zero-length, too long or cut-short ID).
`quic_recovery_test`: RFC 9002's RTT and NewReno arithmetic.

## quic_connection_test

43 cases. The connection's own third Initial (after two PTOs) is RFC 9001 A.2's packet
byte for byte, and a server opens A.2's packet and hands the exact ClientHello to TLS;
handshakes; max_udp_payload_size advertising the receive limit (else the send size), and a
limit under the send size or past 65527 refused, at both edges; 100 KB transfers each way;
a long stream's larger send ring, lent when its own holds it back, given back at its end
and at a reset, over six lossy seeds, and with a pool that has none; the write modes;
twelve fixed seeds of a link with 10% loss, 5% duplication, 20% reordering and 3%
corruption, and one with 30% loss; small flow-control windows; stream limits; RESET_STREAM
and STOP_SENDING; key updates by either side and by interval; migration; idle timeout;
closing; stateless reset; Version Negotiation (and one not echoing our IDs); Retry (and
one whose SCID is our DCID); the 3x amplification limit; three cipher suites;
STREAMS_BLOCKED once per limit; the idle timeout's three-PTO floor; the server's padding
of ack-eliciting Initials; the confidentiality limit forcing key updates; failed path
validation on either side (RFC 9000 9.3.2), a server with disable_active_migration, NAT
rebinding against intentional migration (9.5); a lost RETIRE_CONNECTION_ID; a long outage
detected as persistent congestion; a server resending its lost flight when a client
Initial repeats the ClientHello, at most three times (RFC 9002 6.2.3).

The harness fails a run that floods (256 datagrams from one side at one instant) or
stops virtual time, so a send loop is a failed check, not a hang. The test link's own
`link_config::valid` is checked too.

## quic_misbehaviour_test

42 cases (the integrity limit among them): each nameable peer misbehaviour (flow control
at both levels, stream limits, stream states, final sizes, ACKs of unsent packets, frames
only a server sends, CID retirement and issue abuse, a repeated NEW_CONNECTION_ID for an
ID we retired, unknown and truncated frames, the CONNECTION_CLOSE on the wire naming an
unknown or forbidden frame's type, each reserved bit, empty packets, CRYPTO overflow,
STREAM in an Initial, a coalesced packet with another DCID, TLS alerts, a bad Finished, a
session complete without 1-RTT secrets, missing and invalid transport parameters, a second
key update before our ACK) closes with the error RFC 9000 names, and the frame type;
old-phase packets open with the previous key; only authenticated datagrams earn
amplification credit; resource exhaustion (retirement loops against the issue budget,
PATH_CHALLENGE floods, reassembly ranges, whose dropped fragments come again from a real
sender while a copy of their packet does nothing, packet number gaps, a full sent-packet
ring, slots) leaves the connection working.

## quic_endpoint_test

20 cases. Routing, slots, short Initials and short first DCIDs, Version Negotiation,
stateless reset size and rate, a reset loop that shrinks to nothing, Retry tokens, Retry
under slot pressure, a spoofed Initial that cannot hold the only slot, a validated client
taking the slot of the oldest handshake whose address is not proven and never of one that
has had a Handshake packet, the handshake
deadline, a refused client's CONNECTION_REFUSED (for want of a slot, and when the TLS
factory refuses), within 3x and with the IDs swapped.

## quic_endpoint_churn_test

10 fixed seeds of 1,500 steps: 14 clients, two to an address, for 6 slots and 3 records
connect, move to another socket or NAT mapping, get new IDs, close, vanish, send a
stateless reset and replay old Initials, over a link that loses, doubles and reorders.
After each step the endpoint is asked for IDs in use, IDs of before, a record's (also to
the nanosecond of its end) and invented ones. For every datagram `plain_endpoint.hpp`,
which walks over all slots, IDs and records, says what must happen. Each kind of event
comes at least 5 times. `VTR_SEEDS=1000-1999` runs others. After each datagram
`endpoint::consistent()` compares the index, the lists and the free count with what the
connections say.

## quic_id_table_test and quic_endpoint_names_test

The index alone (6 cases): random lives of 600 entries, and of 24 with nearly equal
hashes, each step compared with a plain list; more equal hashes at the end than the tail
holds; no memory to grow or to shrink. Behind an endpoint (10): a client refused without
memory for our ID or only for its own first one, and accepted afterwards; fewer IDs for a
connection when there is none for more, and all of them once there is; an ID drawn that
another connection has; one reset token for a hundred connections, and one refused for
that; the token of the ID in use after the client retired the one before; a first ID that
comes again after its connection's record has ended; a second endpoint over the same
slots; and an endpoint and its connections ending in either order.

## quic_turns_test

25 cases with `driver::serve` over the simulator, 1 to 400 connections and clients driven
by hand: a `serve` that is destroyed at any moment of its waits, and the next one; 200
clients that speak during one turn of 1 ms, taken from the socket at once and served in
their order, other tasks between them, and kept while there is no buffer; that a server
with little to do never looks for more; whose turn a datagram, a delayed ACK and a wake
is; woken and due connections by turns, a datagram's before them, also with 400 woken; a
due timer beside a connection that is woken at each turn; up to 100 clients that nothing
can be sent to beside one that asks each 10 ms; a socket without room to send or to
receive; other tasks that run while no receive may begin; receives that fail for ever, and
ICMP's reports before each datagram; two turns for each datagram while they keep coming;
more than 64 datagrams from one connection; bytes written outside a turn; a wake for a
connection that has ended, and for its slot's next client; a reset or destroyed connection
whose turn waits, and one that ends in its turn; 400 delayed ACKs due at once, in whose
midst a datagram is received and a stop is heard; a handler that wakes its connection at
every turn; no buffer for two connections, which send once there is one. The server, its
clients and its socket are `hall.hpp`.

`quic_turns_together_test` is the same program over a socket that says its sends cost less
together, whose sends end at once.

## quic_together_test

19 cases over that socket, which holds the sends until the test ends each, in the order
and with the answer that it chooses: several connections' datagrams answered out of order;
a turn of four, which ends with its last answer and keeps its connection from another turn
until then, while another connection has one; no room for one of several, and a refusal
for good; a card without room while others are on their way, which is waited for by time
and not by their ends; a socket that never has room, asked each 16 ms; the seventeenth
datagram; a pool that is empty while the sends have its buffers, also when a datagram
comes then; the buffers and frames of a quiet server; an answer for a connection that has
gone with its memory, also while it stood in line for its next turn, and for a slot with a
new client; a stop; a server that is destroyed, and the next one; no memory for a place; a
send that throws; and 25 random runs of five clients that are sent bytes while the answers
come in any order with refusals between them: every byte arrives, and each turn is told of
once.

What a destroyed server rests on, that the socket keeps the buffer of a send that is
abandoned, is `uring_test`'s ("UDP sends that are destroyed before the kernel saw them").

## quic_rounds_test

A handler whose first one, two or three connections wait for a round after each of their
turns, for ever, beside a task that counts the rounds: one turn for each round, over 300
of them; 40 datagrams of others are read and answered within 8 rounds, and those that
gather have their rounds meanwhile; who is woken behind one that gathers, and before
another, has its turn in the same round; one that gathers and whose card has no room,
which waits by time and has no turn for each round; and a connection that goes while it
waits. The program is built for each kind of socket: `quic_rounds_test`;
`quic_rounds_together_test`, with a case of its own, in which a connection has its turn
and is read while another's datagrams are on their way; and `quic_rounds_plain_test`,
whose socket can't say what waits, as an image's and Windows'. There each datagram takes a
wait, and so a round.

## quic_shared_packets_test

19 cases of two connections in memory, the client's with `share_packets()` or without,
whose packets are opened on the way: three streams that fill a packet together; what goes
along with another's flush; `release_held()`, and what comes after it; eleven streams
where a packet has ten frames; a shut window of the connection, of a stream and of the
congestion control, behind which nothing counts as waiting; and the tail of a full buffer,
which stays only while acknowledgments are due that give its writer room, and never keeps
bytes whose flush was taken whole.

## quic_small_link_test

2 cases over io_uring's UDP sockets, 200,000 octets there and back, both sides with a
search: on the loopback interface each side's one probe arrives; on one of 1,400 octets,
in a network that the test makes for itself, the sockets refuse every probe and nothing
else, and the file arrives. Where no such network may be made the case is skipped.

## quic_backlog_test

8 cases over a socket and a page source of the test's own: random datagrams of 0 to 2048
octets in and out against a list; how many a look takes; a full backlog, from which
nothing is lost once there is room; a datagram that was cut; buffers too large for a
block; no memory for the system to write to, and none behind that; the blocks held after a
crowd and after the end; when a look is due.

## quic_streams_test

32 cases, one behaviour each, from `tests/peer.hpp`'s established pair and its sniffer
(which opens one side's 1-RTT packets, loses those a rule picks, and adds frames to the
side's own next packet so the connection goes on): STREAM_DATA_BLOCKED for a send-only
stream, STOP_SENDING for streams not yet opened, empty STREAM frames, repeated and changed
final sizes after a reset or a full read, lower streams opened by a frame, data counted
once, a reset's final size and a stopped stream's credit, a stream stopped when it had
arrived whole (dropped, its place and credit given back, no frame sent), MAX_DATA,
MAX_STREAM_DATA and MAX_STREAMS below the limit, DATA_BLOCKED and STREAM_DATA_BLOCKED once
per limit, at the limit, and Retire Prior To in and out of order; lost MAX_STREAMS,
RESET_STREAM, DATA_BLOCKED, STREAM_DATA_BLOCKED and NEW_CONNECTION_ID sent again, and a
reset stream's data not; `send_acknowledged` false when the ACK of a stream's FIN declares
its first packet lost on the same turn (while `in_flight()` is 0) until that packet's data
is acknowledged, false for a stream without its FIN though `unacknowledged` is 0, true
once a RESET_STREAM is acknowledged and for a stream gone; `streams_acknowledged` false
while octets or a FIN alone are unacknowledged on any stream of the kind asked about, not
asking about a reset stream's unsent octets nor a stream opened with nothing written. When
MAX_STREAMS goes, to a client that may have four streams: with the next answer and not
with an ACK alone while it has half of them left; at once when it has fewer, also when it
opened them after another ended, and when it says that it is blocked by streams it sent
nothing on, but not for a STREAMS_BLOCKED at an old limit; to a client that is blocked and
does not say so, with an ACK of its PINGs after a second, and after ten when it is silent;
behind a full congestion window later, without a spin. Those and the lost MAX_STREAMS run
for both kinds of streams, the full window for one-way streams. A stream past the limit
that it was told is refused, though another has ended.

## quic_handshake_test

21 cases: packets of a level whose keys are gone, when Initial and Handshake keys go
(RFC 9001 4.9), 1-RTT before the server's handshake completes, 0-RTT, the frames 12.4
forbids in Initial and Handshake packets (a table), their reserved bits and empty
payloads, a ClientHello that fails (nothing sent), late Version Negotiation and Retry, a
Retry with no token, key updates (none before confirmation, no second before a packet of
the new phase is acknowledged, by the side that started it and by the side that followed,
the old read key's three PTOs, a flipped bit that does not open),
stateless resets either way and one while draining, the client's anti-deadlock probe and
its backoff (RFC 9002 6.2.2.1, 6.2.1).

## quic_paths_test

37 cases, among them: PATH_CHALLENGE and PATH_RESPONSE datagrams of 1200 bytes, and within
3x on an unvalidated address; the 9.4 reset on a new host and not on a new port; no
migration before confirmation; probing-only and reordered packets that do not move the
server; 9.3.3's validation of the previous path after a forwarded copy, and its twin;
copies that keep coming, once a round trip and far more often; an address in doubt, given
up or heard from again; a client short of connection IDs, or with an empty one; the silent
NO_VIABLE_PATH when neither address answers. The harness's `tap_to` says where the server
sent a datagram, so a case loses what goes to one address.

## quic_timing_test

13 cases on the virtual clock, with times checked to the nanosecond: ACKs max_ack_delay
after an in-order packet, with ACK Delay scaled by the exponent (two settings), Initial
and Handshake ACKs at once, every second and out-of-order packets at once, ACK-only
packets not acknowledged alone, an ACK cut to an 80-byte packet, the peer's exponent on
receipt, which ACKs give an RTT sample, a time-threshold loss by the loss timer, the
PTO's doubling and its reset after an ACK, the idle timer's restarts (the client's from
its first send after a receive, the server's from the last arrival), `ping()` keeping a
quiet connection open and its twin closing, a PING-only packet long enough for its
header protection sample, CONNECTION_CLOSE past a full window, and its repeats at the
1st, 2nd, 4th, 8th and 16th arrival.

## quic_adapter_test

The simulated twin: a client and an endpoint on the simulator's datagram sockets and the
executor's timers, a clean link and four seeds of jitter, 8% loss and 5% duplication; a
datagram runs only its own connection's handler; a connection the idle timeout closes, its
client gone without a CONNECTION_CLOSE and no other slot or datagram to turn the loop,
runs its handler once more, which sees the closed event; and the same with the TLS
library's handshake (`quic_hq`'s composition: certificates, ALPN hq-interop), clean and
lossy. An empty datagram pool (decision 0124): five datagrams each dropped into the
reserve and counted, no timer armed and no virtual time spent, then a handshake once
buffers are back; a send the socket refuses with `no_buffer_space` dropped with the
receive posted at once, while a refused receive still backs off; with no buffer at all,
the next try is a millisecond later.

## quic_tls_test

QUIC over the TLS library (`tls_adapter.hpp`) in the in-memory harness: a
certificate-authenticated handshake and 100 KB each way, the server over
`tls::with_quic_option` (its machine the TCP server's type), each of the three suites, a
HelloRetryRequest, six lossy seeds, Retry (retry_source_connection_id authenticated),
resumption with a ticket from a CRYPTO frame at 1-RTT; no ALPN protocol in common
(CRYPTO_ERROR 0x178 on both sides), an unknown CA and a wrong name (the client's alert),
a session's protocol violation (PROTOCOL_VIOLATION, not CRYPTO_ERROR).

## quic_interop

Exit 77 without aioquic or openssl. aioquic 1.9.3's client against `quic_hq serve` (two
requests, 50 KB, and an h3-only client refused with 0x178), and `quic_hq get` against
aioquic's server (a greeting and 70 KB). aioquic is found in `$VTR_AIOQUIC_PYTHON` or
`~/.local/opt/aioquic-*/bin/python` (a venv installed from PyPI wheels whose SHA-256
matched PyPI's published digests).

## quic_h3spec

Exit 77 without the pinned h3spec 0.1.15 (decision 0220). h3spec's "QUIC servers" group
against `quic_hq serve` through `tools/interop/h3spec.py`: 42 cases pass; the KeyUpdate
in Handshake case is a finding (RFC 9001 4.1.3) and the 0-RTT case pending (no early
data), as the driver lists them.

## quic_runner_<peer>_<case>

Exit 77 without the QUIC interop runner, its pinned images or Docker (decision 0221;
`tools/interop/fetch-interop-runner.sh`). The http3 case's server is hello-web's
`hello_web_qns`, so `examples/hello-web` registers it. Each is one runner case with
`quic_hq serve` in its image as the server and quic-go's or ngtcp2's client, through
`tools/interop/interop_runner.py`; labelled `interop-runner`, run in the last line's stage
of that name, one at a time. 40 tests (20 cases against each peer), 571.9 s in all on
2026-12-23. Thirteen cases succeed against both, and rebind-port and rebind-addr against
ngtcp2 (32.7 s and 33.9 s, since `quic_hq` advertises its 2048-octet buffers as
max_udp_payload_size); ecn, rebind-port and rebind-addr against quic-go, zerortt, v2 and
connectionmigration are findings (the driver's `FINDINGS`, phase 11); handshakeloss and
handshakecorruption take over a minute and are not registered.

## Fuzzing and examples

`quic_packet_fuzz` (headers, frames, transport parameters, the endpoint, a client's
Initial-level frame processing, raw datagrams), 22 seeds in `fuzz/corpus`. Examples:
`quic_initial` (a first flight, no network), `quic_hq` (HTTP/0.9 over QUIC with real TLS
on io_uring; `--self-test` runs in ctest as `quic_hq_runs`: two fetches, then a crowd of
one request stream more than the server's request slots, its server's stream limit raised
for it, so the extra stream's refusal, STOP_SENDING and RESET_STREAM with the refused
code, is seen and the others still answered; its output is `examples/hq.out`). The usage
guide's examples, each compared with its `.out`: `quic_first_runs` (a question and its
answer over io_uring with TLS, and a server name the certificate does not hold, refused
with `bad_certificate`) and `quic_thermometer_test_runs` (the same applications over the
harness's link, twenty seeds with 20% loss, each ending answered and closed with code 0).

A harness boundary, not a coverage gap: a packet injected into the client makes it
acknowledge packet numbers the server never sent (correct, RFC 9000 13.1), so
`quic_connection_fuzz` stops passing each side's own answers to the other; both sides'
input paths are still reached.

`quic_on_demand_fuzz` gives the same packets and writes to a pair whose memory comes on
demand, with 0 to 4 rings a side, and to one with fixed storage, both with
`larger_datagrams` when the input begins with `L`; 6 hand-written seeds in
`fuzz/on_demand_corpus`, among them two packets that crashed. What the first pair refuses
for want of a ring is not given to the second; after each record both must be in the same
state, with the same events, bytes read, bytes sent and bytes acknowledged. Left out: key
updates (without a ring the key before is gone) and what is read once a connection is
`closed` (its rings are gone). Neither side hears the other, so loss and recovery between
two such connections are the suites', not this target's.

## Equivalent mutants

The eviction's own requeue of the evicted record's frames (`slot_for_record`) is an
equivalent mutant: records are evicted only by PTO probes, and the PTO has just requeued
the same oldest record. The requeue stays as a guard for any evicting sender, and is not
in `mutations.json`.
