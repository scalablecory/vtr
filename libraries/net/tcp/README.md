# tcp

Status: preview (0.4.0). Decisions 0019, 0022.

TCP as a sans-I/O state machine (`vtr/tcp/tcp.hpp`): wrapping sequence numbers, segment
codec (MSS and window scale options; a peer MSS below `config::min_mss`, 64, is raised
to it, decision 0022), byte rings over caller storage, and
`tcp::connection`: handshake, RFC 6298 retransmission with Karn's rule, Reno with NewReno
partial ACKs (the only congestion control; `connection::cc_type` is fixed, not a
selection), window scaling (RFC 7323 section
2), Nagle and sender/receiver SWS avoidance, delayed ACKs, zero-window probing,
out-of-order reassembly, RFC 5961 challenge ACKs through a shared `challenge_limiter`,
urgent data inline with the mark reported (`urgent_offset`, `mark_urgent`), keep-alive,
ICMP error handling (`on_icmp_error`), orderly and abortive close, TIME-WAIT. The caller
passes segments and time in and pulls segments out; sockets and demultiplexing live in
`netstack`.

Example: `examples/tcp_example.cpp` (two connections joined in memory: handshake, transfer, close).

Untrusted input: segments from the network, fuzzed by `tcp_connection_fuzz` (segment sequences against one connection) and `netstack_input_fuzz`
Footprint gate: `tcp_footprint`

## Defaults and options (`tcp::config`, per connection)
A FIN queued before the last data goes out rides on the last data segment when the peer's
window has room for it (otherwise it follows alone), and goes again with that data when a
timeout resends it (a fast retransmission resends the data alone; the FIN follows). `push()` sends what Nagle holds, once (a flush, decision 0027).
Nagle on (`nodelay` turns it off), delayed ACK on (`quickack` turns it off; at most 200 ms,
immediate for every second full segment and for anything out of order), window scaling
offered, keep-alive off (2 h idle, 75 s interval, 9 probes when on). `set_nodelay`,
`set_quickack` and `set_keepalive` change them on a live connection.

The effective send MSS is the smaller of the negotiated MSS and the path's
(`set_path_mtu(mtu)` from the host, `mtu - 40`, never below 536). A decrease resends what is
in flight at once and scales cwnd and ssthresh to the same number of segments; an increase
restores up to the negotiated MSS. After `black_hole_timeouts` (2) retransmission timeouts
in a row with more than 536 bytes in flight, the connection drops to 536 on its own and
reports it once through `take_mss_reduction()`, for the host to share with other
connections to the same destination. `connection_stats::mss_decreases` and
`black_holes` count both.

## Ownership and allocation
No allocation: each connection works in two caller-provided spans (receive and send rings),
which are its independent memory budget. The receive ring bounds the advertised window and
picks the window scale shift. A `challenge_limiter`, if given, is shared and must outlive
the connections. `offer_sink` lends the connection a waiting reader's buffer: in-order data
that arrives while the receive ring is empty is copied straight there (one copy instead of
two; `connection_stats::direct_bytes`), and `take_sunk` withdraws it. On the send side,
`write_external(span, token)` lends a span instead of copying it into the send ring: the
send buffer (`send_buffer`) keeps copied and lent bytes in write order as a queue of at
most eight ranges, frames are built from the lent memory (retransmissions too), and the
token comes back from `take_released` once the peer acknowledged the span, or at once on
abort or reset.

Fixed limits: the two rings' sizes (the composition's), 4 out-of-order ranges, 8 send
ranges, a window shift of at most 14. No coroutines, no frames: a connection is a state
machine the stack drives.

## Timestamps and PAWS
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

Built with `VTR_TCP_TIMESTAMPS=0`, none of their fields or code exists. The inline
namespace (`ts1`/`ts0`) makes a mismatch between the library and its users a link error.
`tcp_test_no_timestamps` runs the cases in that build.

## Not supported
SACK, ECN, RACK/TLP, CUBIC and pacing (phase 9, after timestamps), out-of-band urgent
data, SYN cookies (the stack evicts the oldest half-open connection instead, decision
0022).

## Known hazards
- **A zero window lasts as long as the peer answers.** Persist probes keep a closed window
  open indefinitely while the peer acknowledges them (RFC 1122 4.2.2.17), so a live peer
  that never reads holds the connection (and its slot) until the application times it
  out; one that stops answering is reset after 12 unanswered probes (about six minutes;
  before 2026-12-08 it was held forever, even orphaned).
- **Window scaling without PAWS.** With `window_scaling` on and a receive buffer above
  64 KiB, the shift is above 0. At 300 to 400 MB/s the sequence space then wraps in about
  10 s, and without timestamps an old duplicate segment from a previous wrap can be
  accepted as new data. That takes a path where segments live that long, which the local
  link is not. A user of `tcp::connection` sets `scaled_window_needs_timestamps` for
  peers off the local link, as the netstack does. Then a window above 64 KiB is used
  only with PAWS. In a build without timestamps, it must not negotiate scaling with
  those peers at all.
- **Four out-of-order ranges, no SACK.** The receiver tracks at most four ranges of
  out-of-order data, keeping those nearest RCV.NXT; data beyond them is forgotten
  (`ranges_dropped`) and must be sent again. It does not offer SACK, so a peer learns of
  each hole only through duplicate ACKs or its retransmission timer. On a heavily
  reordering path a large window therefore recovers slowly (seconds, not minutes).

## Verification
`tests/tcp_test.cpp`: two connections over a simulated wire with virtual time, loss,
reordering, targeted drops, wraparound, zero windows, aborts and timeouts; window scale
negotiation (both, one side) with a 600 kB transfer over 256 KiB windows; Nagle with and
without nodelay; delayed, every-second and quick ACKs; immediate duplicate ACKs; the
challenge ACK budget and unacceptable ACKs; urgent marks; keep-alive probing and abort;
a path MTU decrease mid-transfer and a path that silently drops large segments.
The "peer:" cases play the peer segment by segment: for every exchange the connection
starts (active and passive open, data, its FIN first or second, keep-alive) a peer that
accepts, refuses, answers late, twice or never; the table above them names the case for
each. SYN flood eviction is tested at the stack level (`netstack_ipv4_test`).

`tests/interoperability/tcp_differential.cpp` (ctest `tcp_differential_netns`) sends the
same segments to Linux's TCP through a TAP device and to the native stack, and compares
what each answers, normalized (flags, sequence numbers relative to the initial ones,
payload lengths, SYN options): closed and listening ports, a repeated SYN, a stray ACK,
in-order, out-of-order, duplicate and out-of-window data, inexact and exact RSTs, a SYN
and an ACK of unsent data on an established connection, a segment without ACK, FINs, and
the application's data retransmitted until acknowledged. One difference is allowed:
Linux delays its ACK of a FIN so the application's close carries it, where this stack
acknowledges the FIN at once (both allowed, RFC 1122 4.2.3.2).

## Benchmarks

2026-12-07, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), clang 20
optimized (linux-clang), fastest of 5 runs at a 1-minute load average of 4.2 to 6.6 (the
machine is shared). Reproduce with `tools/bench/collect.py tcp_bench`.

| Benchmark | ns/op |
|---|---|
| one 1460-byte segment end to end, ACKed | 346 |
| 64 KiB transfer, delayed ACKs (per 64 KiB) | 12843 |
