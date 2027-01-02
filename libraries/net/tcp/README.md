# tcp

Status: preview (0.4.0). Decisions 0019, 0022, 0042, 0234, 0240.

Names: target `vtr::tcp`, include `<vtr/tcp/...>`, namespace `vtr::tcp`.

TCP as a sans-I/O state machine (`vtr/tcp/tcp.hpp`): the caller passes segments and
time in and pulls segments out. Sockets, listeners and demultiplexing live in `netstack`.
[USAGE.md](USAGE.md) shows it in use.

- Wrapping sequence numbers, the segment codec (MSS and window scale options; a peer MSS
  below `config::min_mss` is raised to it, decision 0022), byte rings over caller storage.
- `tcp::connection`: handshake, RFC 6298 retransmission with Karn's rule, window scaling
  (RFC 7323 section 2), Nagle and SWS avoidance on both sides, delayed ACKs, zero-window
  probing, out-of-order reassembly.
- Per build (decision 0042): timestamps and PAWS, SACK, ECN, RACK-TLP, pacing, and CUBIC
  in place of Reno with NewReno partial ACKs (`connection::cc_type`).
- RFC 5961 challenge ACKs through a shared `challenge_limiter`; urgent data inline with
  the mark reported (`urgent_offset`, `mark_urgent`); keep-alive; ICMP errors
  (`on_icmp_error`); orderly and abortive close, TIME-WAIT.
- Whole packets over IPv4 and IPv6 in one call each way, with the ECN bits; the reset that
  refuses a segment; first numbers from a secret (RFC 6528).
- `limited_connection`: a connection with a limit of its own and a safe `close`.
- A simulated line between two connections, for tests.

API: `vtr/tcp/tcp.hpp` (`connection`, `config`, `segment`, `parse`, `write`, `outgoing`,
`state`, `connection_stats`, `make_first_numbers`), `vtr/tcp/packet.hpp` (`parse`,
`write_packet`, `refusal`), `vtr/tcp/limited_connection.hpp` (`limited_connection`),
`vtr/tcp/challenge_limiter.hpp` (`challenge_limiter`), `vtr/tcp/testing/line.hpp`
(`testing::line`).

Untrusted input: segments from the network, fuzzed by `tcp_connection_fuzz` (two connections over a wire the input drives: segment sequences, bursts cut as a device would, refused outputs, lent writes, promises of more, path MTU changes, SYN-cookie handshakes; also built minimal, with CUBIC and with pacing: `tcp_connection_minimal_fuzz`, `tcp_connection_cubic_fuzz`, `tcp_connection_pacing_fuzz`), `tcp_packet_fuzz` (any bytes as a packet of either family, what was read written again, and its refusal) and `netstack_input_fuzz`.
Footprint gate: `tcp_footprint`.
Compliance matrices (`research/protocols/compliance/`): `rfc9293.md`, `rfc2018.md`, `rfc3168.md`,
`rfc5681.md`, `rfc5961.md`, `rfc6298.md`, `rfc6582.md`, `rfc7323.md`, `rfc8985.md`,
`rfc9438.md`.

## Files

- `include/vtr/tcp/tcp.hpp`: the whole interface: `segment` and its header codec,
  the `reno` congestion controller, `state` and `connection`, with the feature switches
  (`has_timestamps`, `has_sack`, ...).
- `include/vtr/tcp/detail/cubic.hpp`: the `cubic` congestion controller, which `tcp.hpp`
  includes.
- `include/vtr/tcp/detail/config.hpp`: `config`, a connection's options, which `tcp.hpp`
  includes.
- `include/vtr/tcp/detail/connection_stats.hpp`: `connection_stats`, a connection's
  counters, which `tcp.hpp` includes.
- `include/vtr/tcp/detail/send_buffer.hpp`: `byte_ring` and `send_buffer`, what is sent
  and not acknowledged, which `tcp.hpp` includes.
- `include/vtr/tcp/detail/receive_buffer.hpp`: `receive_buffer`, what was received and not
  read, in buffers from a pool, which `tcp.hpp` includes; its bodies are in
  `src/receive_buffer.cpp`.
- `include/vtr/tcp/detail/seq.hpp`: `seq`, a sequence number, which `tcp.hpp` includes.
- `include/vtr/tcp/challenge_limiter.hpp`: `challenge_limiter`, the budget of challenge
  ACKs that a stack's connections share (`tcp.hpp` includes it).
- `include/vtr/tcp/detail/first_numbers_impl.hpp`: the keyed hash behind
  `make_first_numbers`.
- `include/vtr/tcp/packet.hpp`: segments in whole IPv4 and IPv6 packets, and `refusal`.
- `include/vtr/tcp/limited_connection.hpp`: `limited_connection`, around a `connection`.
- `include/vtr/tcp/testing/line.hpp`: for tests, not for images: two connections and a line
  that delays, loses, reorders and marks, on a clock that jumps.
- `src/tcp.cpp`: the segment codec, the send buffer and ring, and the connection's setup
  (reset, opens, SYN cookies), MSS and path MTU, state changes and the application's
  read, write and close.
- `src/tcp_input.cpp`: segment arrival: acceptability, the state machine's input side,
  ACK and data processing, out-of-order ranges and D-SACK.
- `src/tcp_output.cpp`: segment output: the advertised window, SACK blocks, headers,
  `next_output`'s choice of what goes next, and undoing a segment that never left.
- `src/tcp_recovery.cpp`: loss recovery: the SACK scoreboard, fast recovery's entry and
  RACK-TLP.
- `src/tcp_timers.cpp`: RTT and RTO, keepalive, and every timer's expiry (`on_timer`).

## Ownership, cancellation, allocation
What a connection received and nobody has read lies in buffers of the `buffer_pool` that
`reset` gets, which may serve many connections and must outlive them. A buffer is taken
when a byte comes for which there is no place, and goes back once all in it is read, so a
quiet connection holds none. Each is for a stretch of sequence numbers: a byte has its
place however it comes, one at a time or behind a gap. So what a peer sends and nobody
reads holds the window's bytes and a buffer or two more, and one more for each range
behind a gap. The pool has to have a buffer: without one the program ends (decision 0295).
A closed connection keeps what came before it ended; `drop_unread` gives it back when no
reader can come, as do `reset` and the destructor.

The window is `io::receive_window`'s (decision 0297): it begins at 64 KiB and follows what
the program reads in a round trip, up to `config::largest_window`. By default that is 64
MiB less 1 KiB, which holds one connection to 3.5 Gbit/s over 150 ms, and to 27 Gbit/s
over 20 ms. TCP allows 1 GiB, at a price: the window scale that is offered is the largest
window's, and a window is told in the scale's steps, of 1 KiB by default and of 16 KiB
from 512 MiB on. Reading opens the window, and the next `next_output` says so to the peer,
in a segment of its own only when the window is then a segment, or half, larger than the
last one said. A shut window opens by no less than that.

The send ring is the caller's memory, a span or one that comes and goes:
`reset(rx, send_bytes, ...)` takes only its size, `lend_send_ring` its memory before a
write copies something (`needs_send_ring`), and `return_send_ring` is true once all that
was copied is acknowledged or the connection is closed. A `challenge_limiter`, if given,
is shared and must outlive the connections. `offer_sink` lends the connection a waiting
reader's buffer: in-order data that arrives while nothing else is unread is copied
straight there (one copy instead of two, and no buffer taken;
`connection_stats::direct_bytes`), and `take_sunk` withdraws it. A reader that looks at
the bytes where they lie has `first_readable`, the first of them that lie together. They
stay there, whatever comes, until it calls `consume`, `take` or `gather`. `gather(n)` has
more than `n` lie together: it copies what is missing behind the first ones, into a buffer
of the pool, or of the system's pages when that is too small. `settle` is for a part of a
message whose rest may never come: a little of it moves to pages, of half a buffer's size
at most, and holds no buffer. `take` gives bytes away as a
lease, which holds their whole buffer and must end before the pool. `most_unread` says
what is sure to fit while nobody reads on: after a small read up to a segment less than
the window, since an opening that small isn't told. On the send side,
`write_external(span, token)` lends a span instead of copying it into the send ring: the
send buffer (`send_buffer`) keeps copied and lent bytes in write order as a queue of at
most eight ranges, frames are built from the lent memory (retransmissions too), and the
token comes back from `take_released` once the peer acknowledged the span, or at once on
abort or reset. `move_external(move)` gives the lent memory back sooner: `move` copies
each span and says where it is now. `owned_room(n)` is the admission a caller holding a
buffer for each write uses (decision 0117 amendment A1): a write of at most a segment that
the ring can hold is copied (`copies_owned`), so its buffer goes back at once; a larger
one is lent only when what waits unsent is less than a segment and part of the newest
range (`lend_room`), so one writer holds one buffer unsent plus what the peer's window has
in flight, whatever the reader's pace.

Nothing waits, so there is nothing to cancel; `abort()` ends a connection at once, with a
reset if the peer knows of it.

### Errors
Every function is `noexcept`. The `parse` of `packet.hpp` returns a `std::expected` with an
`ip::error` for a packet it refuses, and that of `tcp.hpp` nothing for a segment, without a
reason: values, because a peer chooses how often that happens. `write_packet` says
`no_room` for a buffer that is too small and leaves it as it was; `not_sent` then gives the
segment back. A connection that ended badly is
`finished()` and `error()` holds an `io::error`: `connection_refused`, `connection_reset`,
`timed_out`, `connection_aborted` (our own `abort`), or what `on_icmp_error` reported.
`write` returns how many bytes it took, 0 on a connection that takes no more; `read` 0
when nothing is there. `eof()` says that the peer has ended its side; data may still be
unread. A connection that was never opened is `finished()` too, without an error.

## Limits and frames
The send ring's size (the composition's), the largest window (`config::largest_window`), 4
out-of-order ranges, 8 send ranges, a window shift of at most 14. With that shift a window
is told in steps of 16 KiB, rounded down. No coroutines, no frames: a connection is a
state machine the stack drives. `sizeof(connection)` is 1448 bytes by default on LP64, 944
with every per-build feature off. A `limited_connection` has 16 more.

### Features chosen per build
Decision 0042: `VTR_TCP_TIMESTAMPS`, `VTR_TCP_SACK`, `VTR_TCP_ECN`, `VTR_TCP_RACK`
(following SACK), `VTR_TCP_CUBIC` and `VTR_TCP_PACING`, each 0 or 1. A build tree chooses
them as CMake cache variables of those names (`-DVTR_TCP_SACK=0`; empty keeps the
default), public definitions of `vtr::tcp`, so the netstack and every composition get the
same values; the inline namespace (`ts1_sack1_ecn1_rack1_cubic0_pace0` by default) makes a
mismatch a link error. A feature built out has none of its fields, counters or code;
`tcp_test` "connection's size is the one recorded for this build" checks the two sizes
above and the other test builds' (its mutation, a field added, is in
`tests/mutations.json`).

### Defaults and options (`tcp::config`, per connection)
A FIN queued before the last data goes out rides on the last data segment when the peer's
window has room for it (otherwise it follows alone), and goes again with that data when a
timeout resends it (a fast retransmission resends the data alone; the FIN follows).
Nagle's algorithm is off; `nodelay = false` turns it on. What to hold is the writer's to
say (decision 0293): `write(data, true)` promises that more follows, and what is left
after the last full segment then stays (`held()`) until a write without the promise,
`release()`, `push()` or `shutdown_write()`, or until it fills a segment. No timer runs
for it, no probe asks a closed window for it, and keep-alive takes the connection as idle.
A send ring of fewer than four full segments (`holding_segments`) holds nothing: joined
bytes that fill one are often a full segment and a tail, and then the writer waits for the
peer's delayed acknowledgment (measured through `netstack`: up to 500 times as long). A
larger ring that is full never waits for its writer's promise: more than three segments'
bytes are on their way, or a full segment is unsent and goes by the ordinary rules. Many
short segments on their way may still have a delayed acknowledgment. `push()`
also sends what Nagle holds, once. Delayed ACK is on (`quickack` turns it off; at most
`delayed_ack`, 40 ms, immediate for every second full segment and for anything out of
order), window scaling offered, keep-alive off (2 h idle, 75 s interval, 9 probes when
on). `set_nodelay`, `set_quickack` and `set_keepalive` change them on a live connection.
Keep-alive asks whenever nothing is outstanding (RFC 9293 3.8.4), on a half-closed
connection too; with data or a FIN outstanding, the retransmission or persist timer finds
out instead. An orphan in FIN-WAIT-2 has its own limit, `orphan_fin_timeout`.

The effective send MSS is the smaller of the negotiated MSS, the path's
(`set_path_mtu(mtu)` from the host, `mtu - 40`, never below 536) and the interface's
(`set_link_mtu(mtu)`, `mtu - 40` with no floor: RFC 9293 3.7.1's MMS_S, which a forged
ICMP message cannot set). Without the peer's MSS option it is 536 (RFC 9293 3.7.1), but
never above `config::mss`: on an interface MTU under 576 (DHCP option 26 allows 68), the
host's `config::mss` bounds every segment of a new connection, and `set_link_mtu` those of
a live one (the MSS it advertised in its SYN cannot change). A decrease resends what is
in flight at once and scales cwnd and ssthresh to the same number of segments; an increase
restores up to the negotiated MSS. After `black_hole_timeouts` (2) retransmission timeouts
in a row with more than 536 bytes in flight, the connection drops to 536 on its own and
reports it once through `take_mss_reduction()`, for the host to share with other
connections to the same destination. `connection_stats::mss_decreases` and
`black_holes` count both.

### Timestamps and PAWS
RFC 7323 3 to 5, with `VTR_TCP_TIMESTAMPS` (the default; decision 0042), in four parts:
- **Negotiation and cost.** Timestamps are offered on the SYN and used when both SYNs
  carry them (`config::timestamps`, `timestamps_on()`). Every segment then carries
  them, and the MSS loses 12 bytes.
- **PAWS.** It drops a segment older than TS.Recent with an ACK (`paws_rejected`).
  TS.Recent is forgotten after 24 days. A segment without the option is dropped
  silently (`ts_missing`).
- **RTT samples.** TSecr gives one where Karn's rule stopped the timer.
- **Clock and window.** The clock ticks in milliseconds from the offset given to
  `open_active`/`open_passive`. `scaled_window_needs_timestamps` keeps the window at
  65535 bytes unless timestamps are on.

Built with `VTR_TCP_TIMESTAMPS=0`, none of their fields, counters or code exists. The inline
namespace (`ts1_...`/`ts0_...`) makes a mismatch between the library and its users a
link error.
`tcp_test_no_timestamps` runs the cases in that build.

### Selective acknowledgment
RFC 2018, with `VTR_TCP_SACK` (the default; decision 0042), and RFC 6675's loss rules:
- **Negotiation.** SACK-permitted is offered on the SYN and SACK is used when both SYNs
  carry it (`config::sack`, `sack_on()`).
- **Receiver.** Every ACK sent while out-of-order data is held carries its ranges, the
  one holding the latest segment first, then the others most recently updated first.
  Four blocks fit, or three beside timestamps. A data segment carrying blocks gives up
  that much payload. Data received twice draws a D-SACK (RFC 2883 4) on the next ACK,
  once: the first duplicate since the last ACK (below RCV.NXT, dropped by the
  acceptability test or PAWS, or inside a held range) as the first block, then the range
  holding it if one does, then the others. Tests: `tcp_test` "D-SACK:", and the
  differential against Linux (`tcp_differential_netns`).
- **Sender.** A scoreboard holds up to four SACKed ranges above SND.UNA, the lowest kept.
  Recovery starts on the third duplicate ACK, or once more than two segments' worth is
  SACKed (IsLost). In recovery, each duplicate ACK sends the next lost hole if there is
  one (`sack_retransmissions`), instead of letting a new segment out by window inflation.
  The window accounting stays NewReno's (RFC 6582), not RFC 6675's pipe. After a
  timeout the scoreboard is cleared (`sack_cleared`) and everything from SND.UNA goes
  again.

### Explicit congestion notification
RFC 3168, with `VTR_TCP_ECN` (the default; decision 0042):
- **Negotiation.** `config::ecn` is `accept` by default: ECN is used when the peer's SYN
  asks for it, as Linux does. With `request`, our SYN asks too (ECE and CWR). An
  ECN-setup SYN that timed out goes again without them.
- **Marking.** New data goes out ECT(0) in `segment::ecn`, which the stack copies into
  the IP header. Retransmissions, ACKs, probes and SYNs do not.
- **Receiver.** A CE mark (the stack fills `segment::ecn` from the IP header) makes every
  ACK carry ECE until a segment with CWR arrives; the first goes at once
  (`ecn_ce_received`).
- **Sender.** An ECE halves the congestion window as a loss would, at most once a window
  and not during loss recovery (`ecn_reductions`). An ACK with ECE grows nothing, and the
  next new data carries CWR.

### RACK-TLP
RFC 8985, with `VTR_TCP_RACK` (it follows `VTR_TCP_SACK`; decision 0042), on SACK
connections with `config::rack` (on by default):
- **Loss by time.** Each transmission is logged (16 records; when full, the two sent
  closest together merge at the later time). A byte is lost once a transmission sent
  after its own was delivered and its RTT plus a reordering window has passed. The
  window is a quarter of the least RTT, none in recovery until reordering has been seen.
  A timer covers the first transmission not yet due. RACK starts recovery like a third
  duplicate ACK (`rack_recoveries`), and in recovery it finds lost retransmissions
  (`rack_lost_retransmissions`) and holes above the highest SACK, which IsLost cannot.
- **Late segments** (decision 0234). Reordering is seen when a segment never resent
  arrives after later ones, or when a D-SACK reports what the latest fast recovery resent.
  Such a D-SACK also widens the window by a quarter of the least RTT, once a round trip,
  to SRTT at most; after 16 recoveries without one it is a quarter again. Once reordering
  was seen, only time starts recovery, not the count of duplicate ACKs (but for a byte the
  log has forgotten), and until then each SACKed segment lets a new one out.
- **Tail loss probes.** With data out and no recovery, a probe goes two SRTTs after the
  last send or ACK (plus 200 ms with one segment out), at most when the RTO would fire.
  It is new data past the congestion window if the peer's window takes it, else the last
  segment again (`tlp_probes`); its ACK's SACK blocks let RACK find the rest. A
  retransmitted probe that repaired a loss cuts the window (`tlp_recoveries`), as RFC
  8985 7.4.2's `TLP_process_ack` decides: an ACK past the probe without a D-SACK for it
  cuts; one of exactly its end may be the original's, late, and waits; a D-SACK for it,
  or a duplicate ACK without SACK blocks, ends the episode without a cut.

`tcp_test_minimal` runs the cases built without SACK, timestamps, ECN or RACK, and
`tcp_test_no_rack` those with SACK alone. The inline namespace names every choice
(`ts1_sack1_ecn1_rack1_cubic0_pace0`, ..., `ts0_sack0_ecn0_rack0_cubic1_pace1`).

### Congestion control
Reno with NewReno recovery by default; built with `VTR_TCP_CUBIC=1`, CUBIC (RFC 9438:
beta 0.7, C 0.4, fast convergence, the Reno-friendly region), in integer arithmetic (no
FPU on the constrained targets) within 0.01% of a `long double` W_cubic. Slow start, the
recovery mechanics and the idle and MSS rules stay Reno's. `connection::cc_type` names
the choice and `congestion()` shows its state. `tcp_test_cubic` runs the cases in that
build; the cases of Reno's own arithmetic drop out of it.

### Pacing
With `VTR_TCP_PACING=1` (off by default; decision 0042: a build without it has none of
its fields, counter or code), `config::pacing` (on in such a build; a connection may turn
it off) spreads what the window allows over the RTT: a segment
goes at most every `size * SRTT / (pct% * cwnd)`, pct 200 in slow start and 120 after
(Linux's defaults; `pacing_ss_percent`, `pacing_ca_percent`), the next time on the
connection's timer (`next_deadline`). Idle time earns no burst. Fast and RACK
retransmissions, ACKs and window probes are not held; go-back-N after a timeout is.
`stats().pacing_holds` counts the segments held. `tcp_test_pacing` runs the cases in that
build.

### Bursts for segmentation offload
`next_output(now, burst)` with a burst above the segment size returns new data of up to
that many bytes in one output whose `segment_size` says where a device cuts it (0: a
single segment). A burst is whole segments, unless it carries all the data there is; it
is cut short to whole segments by the windows, the tail going out (or waiting for Nagle)
as an ordinary segment. Go-back-N after a timeout is sent in bursts too. Never in a
burst: fast and RACK retransmissions, urgent data, the segment carrying CWR, and one
carrying a D-SACK (the device copies the header to every segment, and a duplicate is
reported once, RFC 2883 4: that output is one segment, the burst follows). FIN and PSH
belong on the last segment, CWR on the first (`vtr/net/segmentation.hpp` in netstack shows
the rules). RACK sees inside a burst: its segments were sent at one time, so those SACKed
above a hole in it are later transmissions than the hole (RFC 8985 orders equal times by
sequence), and the part of a burst's record an ACK delivers leaves the rest out as
records of that time. Tests: `tcp_test` "with a burst", "bursts are whole segments",
"urgent data is never part of a burst", "the segment carrying CWR is never part of a
burst", "a D-SACK is never part of a burst", "RACK sees a loss inside a burst".

### SYN cookies
The host keys and checks a cookie (`netstack` does, RFC 4987 3.6); this library builds
the stateless SYN-ACK (`cookie_syn_ack`: as `open_passive` would answer, but the TSval
carries the client's window scale, SACK and ECN in its low 6 bits, the clock rounded down
so later TSvals stay ahead) and the connection from the returning ACK (`cookie_syn`,
`connection::open_from_cookie`, which takes the ACK's data and no RTT sample from the
encoded TSval). The cookie's 3 MSS bits index `cookie_mss_values`: the largest value not
above the SYN's MSS (536 without the option), so a cookie connection never sends more than
the peer allowed; below 536 the value is 64, which the connection raises to its
`config::min_mss` as an ordinary one does (Linux's table would raise a peer's 100 to 536).
Without timestamps the connection has none of those options.

## Known hazards
- **A zero window lasts as long as the peer answers.** Persist probes keep a closed window
  open indefinitely while the peer acknowledges them (RFC 1122 4.2.2.17), so a live peer
  that never reads holds the connection (and its slot) until the application times it
  out; one that stops answering is reset after 12 unanswered probes (7 to 13 minutes, by
  how far the interval between them had grown).
- **`orphan` can lose the end of an answer.** With data unread, or when data arrives after
  it, it resets the connection (RFC 9293 3.6.1), and what was written and not yet
  delivered is dropped. A server whose client may still be sending reads and discards
  until `eof()` instead, with a time limit.
- **Window scaling without PAWS.** With `window_scaling` on, which is the default, a
  window grows over 64 KiB for a reader that keeps up. At 300 to 400 MB/s the sequence
  space then wraps in about 10 s, and without timestamps an old duplicate segment from a
  previous wrap can be accepted as new data. That takes a path where segments live that
  long, which the local link is not. A user of `tcp::connection` sets
  `scaled_window_needs_timestamps` for peers off the local link, as the netstack does.
  Then a window above 64 KiB is used only with PAWS. In a build without timestamps, it
  must not negotiate scaling with those peers at all.
- **Four out-of-order ranges.** The receiver tracks at most four ranges of out-of-order
  data. Without SACK it keeps those nearest RCV.NXT, forgetting the farthest; with SACK it
  never forgets a range it has reported (RFC 2018 8: the sender keeps SACKed data SACKed
  and would resend it only after its RTO), so the data that would need a fifth range is
  forgotten instead, unSACKed, and the sender resends it as a hole. Either way
  `ranges_dropped` counts it and the data must be sent again. A peer without SACK (or a
  build without it) learns of each hole only through duplicate ACKs or its retransmission
  timer. On a heavily reordering path a large window then recovers slowly (seconds, not
  minutes). The sender's scoreboard likewise keeps four ranges: holes above the fourth
  wait for the scoreboard to move up.
- **The caller makes the secrets.** `open_active` and `open_passive` take a key, or the
  initial sequence number and the offset of the timestamps, and check none of them. A key
  that somebody can guess, or a number from a counter or a clock, lets an outsider inject
  data into a connection, and the offset tells how long the machine has been up. The key
  comes from the machine's entropy.
- **Segments leave `next_output` without ports.** `outgoing::seg` has zeros there.
  `write_packet` fills them in; a caller of `write` does it before.

## Not supported
Pacing of fast and RACK retransmissions, HyStart++ and CUBIC's spurious-loss undo, RACK's
TSecr test of a retransmission's ACK, RFC 3168 6.1.2's rule for a congestion window of one
segment (the retransmission timer then paces it), RFC 6675's pipe estimate and its rescue
retransmission, undoing a spurious recovery (a received D-SACK tells whether a probe
repaired a loss and widens RACK's reordering window, and does not give the congestion
window back), out-of-band urgent data. TCP Fast Open (RFC 7413) is out of scope, decided
by the owner (2026-12-11): the RFC is experimental, middleboxes and browsers dropped it,
and data in the SYN can be replayed (the reason TLS 0-RTT is excluded, decision 0045). A
Fast Open option in a SYN is ignored, as RFC 7413 lets a server do, so the client falls
back to the ordinary handshake.

## Verification
`tcp_orphan_test` (`tests/tcp_orphan_test.cpp`, 5 cases) uses the existing TCP wire
harness for pending and late in-order/out-of-order data at application CLOSE, reset
delivery, ordinary half-close, duplicate/out-of-window payload and ACK/FIN controls.

`tcp_upload_trial` (`tests/tcp_upload_trial.cpp`, 1 case) uploads over lines of 100 Mbit/s
and 1 Gbit/s at 1, 20 and 150 ms, with and without losses; its table is in
`tests/README.md`.

`tcp_test` (`tests/tcp_test_*.cpp`) runs two connections over a simulated wire with
virtual time: loss, reordering, wraparound, zero windows, window scaling, Nagle, the ACK
policies, challenge ACKs, urgent data, keep-alive and path MTU changes. Its "peer:" cases
play the peer of every exchange the connection starts: a peer that accepts, refuses,
answers late, twice or never. `tests/tcp_test_packets.cpp` has the whole packets, the
first numbers and `limited_connection`, and `tests/tcp_test_held.cpp` what a writer
promised to follow with more. `tests/tcp_test_shut_window.cpp` has one direction's
acknowledgments and resets while the other's window is shut,
`tests/tcp_test_send_ring.cpp` a send ring whose memory comes and goes, and
`tests/tcp_test_received.cpp` the buffers of what nobody has read, and the window.
`tcp_differential_netns` sends the same segments to Linux's TCP over TAP and to this stack
and compares the answers; in `tcp_with_linux_netns` the two are each other's peer, with
either window shut. `tcp_web_runs` has `curl` visit the guide's server through a TUN
device, where the machine gives an unprivileged namespace and one, and is skipped
elsewhere. SYN flood eviction is tested in `netstack_ipv4_test`; the fuzz targets are
named under "Untrusted input". Per-test evidence is in `tests/README.md`.

## Benchmarks

2026-12-16, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), clang 20
optimized (linux-clang), under the measurement lock on a quiet machine (1-minute load
0.99 to 1.14, no other work), `tools/bench/collect.py --runs 5 tcp_bench`, fastest median
of five. The default build carries timestamps, SACK and RACK; the variants turn them off
at runtime. The 2026-12-10 column is the first quiet run (load 0.9 to 1.1, fastest of 5):

| Benchmark | ns/op | 2026-12-10 |
|---|---|---|
| one 1460-byte segment end to end, ACKed | 747.2 | 605 |
| the same, RACK off | 618.1 | 520 |
| the same, timestamps, SACK and RACK off | 456.4 | 402 |
| 64 KiB transfer, delayed ACKs (per 64 KiB) | 17,231 | 16,068 |
| Reno, one congestion-avoidance ACK | 10.4 | 10.4 |
| CUBIC, one congestion-avoidance ACK | 17.2 | 17.5 |
| 64 KiB transfer in 16 KiB bursts (segmentation offload; per 64 KiB) | 14,451 | |
| a 10-segment flight, one lost, repaired with SACK and RACK (per flight) | 4,814 | |
| a 10-segment flight, one lost, repaired with SACK alone (per flight) | 14,326 | |

The segment rows are 12 to 23% slower than on 2026-12-10 while the congestion-control
rows are unchanged: something on the segment path grew since; not yet found.

On 2026-12-07, before timestamps, SACK and RACK, the segment took 346 ns and the 64 KiB
transfer 12843 ns, at a load of 4.2 to 6.6. Timestamps and SACK cost about 120 ns a
segment and its ACK, and RACK 85 ns more (its log and timers on every segment). Even off,
the segment costs about 50 ns more than before: the larger `segment` (four SACK blocks)
and the checks.

Profile pass, 2026-12-10 (callgrind on linux-clang; `perf` is not permitted here). Of
about 4800 instructions per segment and its ACK, 800 are the payload copies (memcpy,
inherent), and no single function stands out: `next_output` 580, `process_ack` 570,
`on_segment` 370. Two changes: the receive and send rings wrap with a compare instead of
`%` (a division on every write, peek and consume), and RACK's transmission log is not
scanned when a segment is new data past every record (a high mark), and is compacted in
one pass on an ACK instead of shifting it per delivered record. Measured alternately
against the previous build, three rounds of five runs each, fastest, at a load of 1.3 to
1.4 under `tools/perf/lock.py`:

| Benchmark | before | after |
|---|---|---|
| one 1460-byte segment end to end, ACKed | 634 | 596 |
| the same, RACK off | 549 | 515 |
| the same, timestamps, SACK and RACK off | 418 | 391 |
| 64 KiB transfer, delayed ACKs (per 64 KiB) | 16571 | 15238 |

The rest of the cost is spread thin over option handling, timers and the checks each
segment needs; no further change was worth its complexity.
