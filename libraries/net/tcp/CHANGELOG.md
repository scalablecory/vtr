# Changelog: tcp

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- Added: `connection::settle`, by which a small part of a message that waits for its rest
  lies in a page or two and holds no receive buffer.
  Usage guide unchanged: it is for a stack that lets its reader wait for more.
- Added: a reader can look at what came where it lies (decision 0297):
  `connection::first_readable`, `gather`, `consume` and `take`, with `opens_window` and
  `most_unread` for the one who waits. The head of a receive buffer is 40 bytes where it
  was 32. `consume` and `take` take the time, since they settle the window at once.
  Usage guide unchanged: `read` is shorter for its programs, which keep nothing.
- Changed: `abort()` keeps what was received, which a reader may be looking at;
  `drop_unread()` gives it back.
  Usage guide unchanged: its programs end after an abort.
- Added: `connection::move_external`, for whoever has to give lent memory back before the
  peer has acknowledged it: the caller copies the bytes, and they are sent from there.
  Usage guide unchanged: its programs lend nothing.
- **Changed (decision 0297): a connection's receive memory comes from a pool.** `reset`
  takes a `buffer_pool` where it took a span. A buffer is taken when bytes come that no
  reader waits for, and goes back as they are read: a quiet connection holds none. Without
  memory the program ends (decision 0295). `drop_unread` gives back what a closed
  connection still has.
- Changed: the receive window begins at 64 KiB and follows the reader
  (`io::receive_window`), so an upload over a long way is no longer held to a size that
  the program chose. `config::largest_window` bounds it, by default at 64 MiB less 1 KiB,
  the most that a window scale of 10 can say; a larger one has larger steps. To convert:
  `reset(pool, tx, {.largest_window = N})` for a span of N bytes.
- Changed: a shut window opens by a segment or half of it, also in the answer to a probe,
  which told of any few bytes before (RFC 9293 3.8.6.2.2).
- Changed: `cookie_syn_ack` no longer takes the receive buffer's size, and
  `window_shift_for` takes the largest window.
- Changed: a connection is 1448 bytes and not 1488 (944 and not 848 with every feature
  off).
- Fixed: after bytes went straight to a waiting reader (`offer_sink`), `urgent_offset`
  counted them as unread, so the urgent mark seemed to lie further ahead than it did.

- Added (decision 0297): `connection::reset` takes the size of a send ring alone, whose
  memory comes with `lend_send_ring` and goes with `return_send_ring`, so a connection
  that has nothing to send needs none. The form with two spans is as before.
  Usage guide unchanged: its programs have few connections and give each its ring.

- Fixed: while the peer's window was shut, what the peer sent was acknowledged with a
  number one past that window, behind our probe. The peer, Linux's TCP too, dropped such
  an ACK and sent its data again with a growing wait, so an answer beside an unread upload
  stood still for minutes; a reset sent then was never heard. Both stand at the window's
  edge now. And while our own window is shut, the ACK of a peer that numbers it so (lwIP)
  is taken.
Usage guide unchanged: no call changed, and none of its programs leaves a window shut.

- Added (decision 0293): `write(data, true)` and `write_external(data, token, true)`
  promise that more follows. What is left after the last full segment then stays until a
  write without the promise, `release()`, `push()`, `shutdown_write()`, or until it fills
  a segment. A send ring of fewer than four full segments (`holding_segments`) holds
  nothing. `held()` and `data_due()` say what a driver has to do.
- Changed: Nagle's algorithm is off by default (`config::nodelay` is true). A short
  segment behind unacknowledged data goes at once; set `nodelay = false` for the old
  behaviour. The usage guide says how to write an answer in pieces, and its table of times
  over a lossy line is new.
- Fixed: a fast retransmission of a short last segment took bytes with it that waited
  unsent behind it. The peer's acknowledgment was then past what had been sent and was
  refused, and both ends answered each other until the retransmission timeout. A
  retransmission ends at SND.MAX.
  Usage guide unchanged: no call is another.
- Fixed: a window probe was counted as unanswered when its timer ran out, also when no
  segment could leave (no frame, or a device that refused it), so a live peer with a closed
  window could be reset without having been asked. A probe counts once it goes, and one
  handed back with `not_sent` doesn't.
  Usage guide unchanged: no call is another.
- Added: `not_sent(segment, true)`, for a device that is broken: a keep-alive or window
  probe counts then as if it was lost, so that a connection on a device that never works
  again ends.
Usage guide unchanged: its programs have no device that breaks.
- Added: `connection::retransmit_deadline()` and `persist_deadline()`, the armed timers'
  deadlines (`time::instant::max()` when not armed), for a driver that shows what an
  operation waits on (decision 0244 amendment A4).
- `connection_stats`, `config` and `cubic` moved, unchanged, into headers of their names
  under `detail/`, which `tcp.hpp` includes.
Usage guide unchanged: two accessors that the guide's programs do not need.
- The usage guide begins with a web server on a TUN device of Linux, which `curl` visits
  (`examples/tcp_web.cpp`, its server in `examples/page_server.hpp`). The simulated line
  and its download are under "Testing your program", as is `tcp_page`, a silent visitor
  and one who comes after. The example's server does not answer an opening segment while
  its only place is taken, so the visitor's TCP asks again; it used to refuse.

- `connection::acknowledged_mark`, `sent_mark` and `written_mark` (SND.UNA, SND.MAX and the
  end of the bytes written), for netstack's send watch (decision 0244 A1).
  Usage guide unchanged: accessors a driver reads, not a task the guide shows.

- `packet.hpp` (decision 0240): segments in whole packets, over IPv4 and IPv6: `parse`,
  `write_packet` for a segment or a connection's output, with the ECN bits of the IP header,
  and `refusal`. Fuzz target `tcp_packet_fuzz`.
- `limited_connection`: a `connection` with `give_up_at` and `close(now, limit)`, 16 bytes
  larger. `connection` has not grown.
- `make_first_numbers`, and `open_active` and `open_passive` with a key and the two
  endpoints in place of the two numbers; `connection::reusable`; `segment::opens`.
- `testing/line.hpp`: the simulated line of this library's tests, for others too.
- `tcp` depends on `random`, of which it uses headers only.
- A usage guide, `USAGE.md`, with three tested examples (`tcp_loss`, `tcp_trouble`,
  `tcp_page`) in place of `tcp_example`, written to these calls. The README has the common
  shape.
- Known hazards (README), all older than their entry:
  - The caller makes the secrets.
  - Segments leave `next_output` without ports.
  - `orphan` can lose the end of an answer.
- Fixed: after `shutdown_write` and its acknowledgment (FIN-WAIT-2), keep-alive counted
  probes that never went out and gave up a live peer. It now asks in every state with a
  peer, and counts only a probe that the caller did not hand back with `not_sent`.
- Fixed: a connection that ended kept its RACK, tail loss and pacing timers, so minutes
  after an `abort` a second reset went out. `next_deadline()` of a connection that ended
  is now `max()` once its reset is taken.
- Fixed: a second `abort`, or one after a timeout, took back a reset not yet taken.
- Fixed: with the peer's window closed and everything acknowledged, window probes were
  counted that never went out, and the connection timed out.
- Changed: `ts_offset`, which must be a secret, has no default in `open_active`,
  `open_passive`, `open_from_cookie` and `cookie_syn_ack`.
- README: a silent peer with a closed window is reset after 7 to 13 minutes, not "about
  six".
- Added: `connection::owned_room`, `copies_owned` and `lend_room`, the admission for a
  writer that holds a buffer per write (decision 0117 amendment A1): a write of at most a
  segment is copied; a larger one is lent only when less than a segment of the newest
  range waits unsent. `send_buffer::back_size` and `ring_capacity` serve them.
- Fixed: a connection that had sent more than 2 GiB since its last loss (or since it
  opened) started no fast retransmit, no RACK recovery and no tail loss probe, and one
  that had sent as much since its last ECN cut ignored ECN echoes, until a retransmission
  timeout: the marks of the last recovery and cut compared as ahead of SND.UNA.
- RACK's reordering window adapts (RFC 8985 6.2 step 4, decision 0234): a D-SACK for a
  segment that fast recovery resent counts as reordering seen and widens the window by a
  quarter of the least RTT, once a round trip, to SRTT at most; after 16 recoveries
  without one it is a quarter again. With reordering seen, duplicate ACKs start no
  recovery before the window is over, and until then each SACKed segment lets a new one
  out. `connection` is no larger.
- `challenge_limiter` is in a header of its own, `challenge_limiter.hpp`, which `tcp.hpp`
  includes.
- Fixed: orphaned connections report lost application data with a reset for pending
  in-order/out-of-order bytes and newly accepted payload after CLOSE. Ordinary
  shutdown_write remains a half-close; duplicate/out-of-window payload is not new loss.

- The README's `connection` sizes (848 bytes with every feature off, 1488 by default) are
  checked: `tcp_test` and its variant builds compare `sizeof(connection)` with a table
  per feature set (phase 13h A5).

- `connection::probes_unanswered()`: zero-window probes sent since the peer's last ACK
  (netstack's full-table rule tells a silent zero-window peer from one that answers;
  review M4RR-3). An accessor; no new state.
- `connection::set_link_mtu(mtu)`: the interface's MTU bounds the send MSS of a live
  connection at `mtu - 40` with no 536 floor (RFC 9293 3.7.1, MMS_S), resending what is in
  flight at once on a decrease, so a DHCP option 26 under 576 applies to connections open
  before it came (review P9A-7). `connection` is no larger (the field sits in padding).
- A peer without the MSS option is sent 536-byte segments only if `config::mss` allows:
  on an interface MTU under 576 (DHCP option 26 from 68) segments no longer exceed it
  (RFC 9293 3.7.1, MMS_S). A duplicate PAWS drops is reported as a D-SACK (tested).
- Pacing is a per-build feature, `VTR_TCP_PACING` (off by default; decision 0042 amended,
  review P9R-2): `config::pacing` (on in such a build), its percentages, its two instants
  and `pacing_holds` exist only there. The inline namespace gains `_pace0`/`_pace1`.
  Each feature's counters sit under its switch (P9R-1): with every switch off,
  `connection` is 848 bytes again. The switches are CMake cache variables of their names
  (P9R-11). `tcp_test_pacing`; the stateful fuzz target covers bursts, refused outputs,
  lent writes, path MTU changes and cookie handshakes, and is built minimal, with CUBIC and
  with pacing too (P9T-7).
- Phase 9 TCP review fixes (`plan/reviews/2026-12-11-p9-tcp.md`): a tail loss probe's
  episode follows RFC 8985 7.4.2 (an ACK of exactly the probe's end waits; P9T-1); RACK
  sees losses inside a segmentation-offload burst (P9T-3); an output owing a D-SACK is
  never a burst (P9T-4); with SACK the receiver never forgets a reported range (P9T-6);
  `cookie_mss_values` starts at 64, so a cookie connection never exceeds the peer's MSS
  (P9T-8); the TSecr RTT mark starts at the ISS (P9T-9); CUBIC's Reno-friendly test
  compares W_cubic(t) (P9T-10).
- D-SACK (RFC 2883): data received twice is reported in the first SACK block of the next
  ACK, followed by the range holding it. Found by the differential test against Linux.
- Bursts for segmentation offload: `next_output(now, burst)` and `outgoing::segment_size`
  (new data only, whole segments, never urgent data or the segment carrying CWR).
- Per-segment cost down about 6% (8% on a 64 KiB transfer): the byte rings wrap without
  division, and RACK's transmission log skips its overlap scan for new data and compacts
  in one pass on an ACK.
- SYN cookies' TCP half: `cookie_syn_ack`, `cookie_syn`, `cookie_mss_index`,
  `cookie_mss_values`, `window_shift_for` and `connection::open_from_cookie`.
- Pacing: `config::pacing` (off by default), `pacing_ss_percent` and
  `pacing_ca_percent`, `stats().pacing_holds`.
- CUBIC (RFC 9438; decision 0042, with `VTR_TCP_CUBIC=1`; Reno stays the default):
  `tcp::cubic`, integer-only, with fast convergence and the Reno-friendly region;
  `congestion_controller::on_ack` now takes the time and SRTT; `connection::congestion()`.
  The inline namespace gains `_cubic0`/`_cubic1`. Benchmarks for a congestion-avoidance
  ACK of each, and the segment with timestamps, SACK and RACK off.
- RACK-TLP (RFC 8985; decision 0042, with `VTR_TCP_RACK`, which follows `VTR_TCP_SACK`):
  on SACK connections (`config::rack`), a bounded transmission log; a byte is lost once
  a later transmission is delivered and its RTT plus a reordering window has passed, so
  lost retransmissions and holes above the highest SACK are resent without a timeout;
  tail loss probes two SRTTs after the last send or ACK. Stats `rack_recoveries`,
  `rack_lost_retransmissions`, `tlp_probes`, `tlp_recoveries`. The inline namespace is
  now `ts1_sack1_ecn1_rack1` (and so on).
- SACK (RFC 2018; decision 0042, with `VTR_TCP_SACK`, the default): blocks on every
  ACK while out-of-order data is held, latest first; a four-range scoreboard; recovery
  on RFC 6675's IsLost as well as the third duplicate ACK; each duplicate ACK in
  recovery resends the next lost hole.
- ECN (RFC 3168; decision 0042, with `VTR_TCP_ECN`, the default): `config::ecn` (`accept`
  by default, `request`, `off`); ECT(0) on new data in `segment::ecn`; ECE echoed until
  CWR; the window halved once a window. The parser keeps ECE and CWR in that build. The
  inline namespace is now `ts1_sack1_ecn1` (and so on).
- Timestamps and PAWS (RFC 7323 3 to 5; decision 0042, with `VTR_TCP_TIMESTAMPS`, the
  default): negotiated on the SYNs, on every segment, the MSS 12 bytes less; PAWS with
  the 24-day expiry; TS.Recent by 4.3; RTT samples from TSecr where Karn's rule stops the
  timer; `scaled_window_needs_timestamps`. `open_active` and `open_passive` take the
  clock offset. In the inline namespace `ts1` (`ts0` without them).
- A FIN sent as the zero-window probe and lost goes again when a window update opens the
  window; it was left outstanding with no timer, in FIN-WAIT-1 for good (M3 review
  M3N-1). A FIN probe the host could not send is now tested to go again (M3N-13).
- Builds for 32-bit targets: one `std::min` mixed `size_t` with a `uint32_t` expression,
  which differ on arm-none-eabi (decision 0038's link probe).
- A push is spent once SND.NXT passes the data written before it, by whatever path (a
  zero-window probe, an ACK past a rewound SND.NXT); it used to stay set and send a later
  small write unheld by Nagle. Phase 7 review finding.
- A FIN with no room in the peer's window is not sent outside it: it waits for the persist
  timer and goes as the window probe (unanswered probes end in a reset, as for data), and
  the RTO no longer counts a closed window's refusals of it. Phase 7 review finding.

## 0.4.0 (2026-12-09, milestone M2)

- Preview: meets the [M2 definition](../../../plan/milestones.md#m2-definition); the M1c definition still holds.
- Known hazards (README): a zero window lasts as long as the peer answers; window scaling without PAWS; four out-of-order ranges, no SACK.

- A queued FIN rides on the last data segment when the peer's window has room (one segment fewer per closed response), also on a timeout's resend. `connection::push()` (a flush: sends what Nagle holds, once) and `write_shut()`.

## 0.3.0 (2026-12-08, milestone M1c)

- Preview: meets the [M1c definition](../../../plan/milestones.md#m1c-definition) (M1, hardened).

- Fix: a peer that stops answering zero-window probes is reset after `max_retransmissions` unanswered ones (it held the connection forever, even orphaned); a peer that answers keeps the window open (RFC 1122 4.2.2.17).
- Fix: at a zero receive window, a window probe draws an ACK with the window and a FIN without data is accepted (both were dropped without an ACK).

- Fix: out-of-order data that arrived once the four receive ranges were in use was written but not tracked, whatever its position, so filling the hole before it acknowledged one segment at a time. Without SACK the peer then recovered one segment per retransmission timeout: under `netem delay 20ms 5ms` an upload from Linux stalled for minutes. Ranges that touch are now merged transitively, and when the set is full the ranges nearest RCV.NXT are kept (the farthest gives way). Stat `ranges_dropped`.

- Docs: congestion control is Reno only. `connection::cc_type` is a fixed alias, not a selection; the header and README said otherwise. RFC 9293 MAY-18 (alternative algorithms) is now recorded as not offered.
- Path MTU: `connection::set_path_mtu(mtu)` caps the send MSS at `mtu - 40` (at least 536), resends what is in flight at once on a decrease and scales cwnd and ssthresh to keep their segment count (`reno::on_mss_decrease`, RFC 5681 3.1); `in_flight(seq)` is the RFC 5927 check for an ICMP quote. Black-hole detection: `config::black_hole_timeouts` (2) timeouts in a row with full-sized segments outstanding drop the MSS to 536, reported once by `take_mss_reduction()`. Stats `mss_decreases`, `black_holes`.
- `connection::not_sent(outgoing)`: the host takes back a segment it failed to transmit (SYN, data, FIN, ACK, RST, keep-alive, window probe); the next `next_output` produces it again, with congestion state unchanged. Stat `not_sent`.
- `connection::reset` no longer runs a no-op release loop; its comment states the contract: lent tokens of a previous connection are forgotten and reclaimed by the lender.
- Fix: a zero-window probe the peer accepted stalled the connection (its ACK was taken for an ACK of unsent data). The probe now advances SND.NXT; refused probes are resent from SND.UNA; a window that closes under data in flight goes to the persist timer instead of timing out.
- Fix: Reno's cwnd grew on every ACK and wrapped. It now grows only while cwnd-limited (RFC 7661) and stops at the peer's largest window, recovery inflation included. `congestion_controller::on_ack` and `on_dup_ack_in_recovery` take that cap.
- Fix: a NewReno partial ACK left cwnd inflated; it now deflates it (RFC 6582 3.2 step 5) through the new `congestion_controller::on_partial_ack`.
- Fix: an unacceptable ACK in SYN-SENT or SYN-RECEIVED was dropped silently; it now draws <SEQ=SEG.ACK><CTL=RST> (RFC 9293 3.10.7.3, 3.10.7.4).
- Fix: delayed ACKs judged "full-sized" by our send MSS, so a peer sending smaller segments got one ACK per delayed-ACK timer; the peer's sending MSS is now estimated from what it sends.

## 0.2.0 (2026-12-07, milestone M1b)

- Preview: meets the M1b release criteria ([milestones](../../../plan/milestones.md#m1b-definition)): standalone build, tests on GCC, Clang and ASan, example, benchmark, README, footprint gate, fuzz target.
- Nagle, delayed ACK, window scaling, keep-alive, urgent data, challenge-ACK limits, congestion control per RFC 5681/6298.
- Keyed ISNs (RFC 6528); orphaned FIN-WAIT-2 timeout.
- Receive sink (`offer_sink`) and lent send spans (`write_external`, `send_buffer`): no ring copy where the caller hands buffers over.
- RFC 9293 compliance matrix; connection fuzz target.

## 0.1.0 (2026-12-06, milestone M1)

- First version, on the M1 path.
