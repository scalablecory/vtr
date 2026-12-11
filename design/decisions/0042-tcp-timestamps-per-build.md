# 0042: TCP timestamps and PAWS, SACK, ECN, RACK-TLP and CUBIC, chosen per build

- Status: proposed (decided by Claude under the owner's delegation, 2026-12-10)
- Date: 2026-12-10
- Phase: 9

## Context
Phase 9 starts with TCP timestamps and PAWS (RFC 7323 3 to 5). Until they exist, the
netstack offers window scaling only to on-link peers (phase 6c). Without them, a window
above 64 KiB lets the sequence space wrap within a segment's lifetime at the rates
measured, and an old duplicate could be accepted. Timestamps cost each connection about
32 bytes (TS.Recent and its age, Last.ACK.sent, the clock offset, two flags, a sequence
mark and the stamping time). Each segment pays 12 option bytes of its MSS. The codec
and the state machine carry their code. The pay-for-use rule says a composition that does
not select a feature carries none of this. The rest of phase 9's TCP list (SACK, ECN,
RACK/TLP, CUBIC, pacing) raises the same question.

`tcp::connection` is a non-template class compiled once in `src/tcp.cpp`, and the
netstack embeds it in its connection slots.

## Alternatives
1. **A runtime flag only** (`config::timestamps`). Small change, but the fields and the
   code are in every image: not pay-for-use.
2. **`basic_connection<Features>`**, a template over a feature set, explicitly
   instantiated per set. Fully static and testable per set in one binary. But the
   netstack, which is non-template with runtime-sized storage, would become a template
   too (or need type erasure), and so would every composition that names it.
3. **A per-build switch** (`VTR_TCP_TIMESTAMPS`, default 1). The fields, option code and
   checks sit under `#if`, and an inline namespace (`ts1`/`ts0`) carries the choice into
   every mangled name. A translation unit built with the other value fails to link
   against the library instead of seeing a second layout. This follows decision 0040's
   `VTR_ALLOC_MAX_CPUS`. A runtime `config::timestamps` stays in builds that have them,
   for peers and tests.

## Decision
3. With `VTR_TCP_TIMESTAMPS` (the default), connections offer timestamps (RFC 7323 3.2)
and use them when both SYNs carry the option:
- **On every segment.** Each segment carries them, and the effective MSS drops by 12
  bytes (RFC 6691).
- **PAWS (5.3 R1).** It runs before the acceptability test. An old segment is answered
  with an ACK and dropped. TS.Recent goes stale after 24 days (5.5).
- **Missing option (3.2).** A non-RST segment without the option is dropped silently.
- **TS.Recent update (4.3).** It follows the segment that the last ACK sent covers.
- **RTT samples.** The precise timer stays the source while it runs. TSecr gives a
  sample where Karn's rule stopped the timer, once a window, at 1 ms resolution.
- **Clock offset.** It is the other half of the stack's keyed ISN hash of the four-tuple
  (7.1).

The netstack then offers window scaling to every peer. Off the local link, a window
above 65535 bytes is used only once timestamps are on (`scaled_window_needs_timestamps`).
Without timestamps built in, scaling stays on-link only, as before.

SACK (RFC 2018, with RFC 6675's loss rules) follows the same scheme under
`VTR_TCP_SACK`, also on by default. It costs about 50 bytes a connection: the four-range
scoreboard, the next-hole mark and two flags. SACK uses the receiver's existing
out-of-order ranges, kept in recency order. Recovery keeps NewReno's window accounting;
each duplicate ACK sends a lost hole instead of new data. RFC 6675's pipe estimate and
its rescue retransmission are not done.

ECN (RFC 3168) is the third switch, `VTR_TCP_ECN`, on by default: four flags, a sequence
mark and a byte of IP ECN field in `segment`. At runtime `config::ecn` defaults to
`accept`, as Linux does: used when a peer asks, not asked for.

RACK-TLP (RFC 8985) is the fourth, `VTR_TCP_RACK`. It needs SACK and defaults to
`VTR_TCP_SACK`'s value. Its state is more than a few words: a 16-record transmission
log (about 400 bytes), RACK's delivered-transmission state and two timers. When the log
is full, the two neighbours sent closest together merge at the later time, which only
delays a verdict. RACK marks a byte lost when a transmission sent after it was
delivered, its RTT plus a reordering window ago. That window is a quarter of the least
RTT, and none in recovery until reordering has been seen; there is no adaptive
multiplier. Losses go through `next_hole`, beside IsLost, so a lost retransmission and a
hole above the highest SACK are resent without a timeout. A tail loss probe goes two
SRTTs after the last send or ACK (plus 200 ms for one segment out), at most at the RTO.
It sends new data past cwnd if the peer's window allows, else the last segment again. A
retransmitted probe that repaired a loss (no D-SACK) cuts the window as a fast recovery
would. `config::rack` turns it off per connection.

CUBIC (RFC 9438) is the fifth, `VTR_TCP_CUBIC`, off by default: Reno stays the default
until CUBIC has run under the netstack's soak and interop tests. It replaces
`connection::cc_type`, the `congestion_controller` the connection calls, whose `on_ack`
now takes the time and SRTT. The class `tcp::cubic` exists in every build and costs
nothing unused (its unit cases run in all of them). Its arithmetic is integer only,
because the constrained targets have no FPU: K by an integer cube root in milliseconds,
and W_cubic scaled so that every intermediate fits 64 bits for any window and an MSS of
at least 536. Against a `long double` reference it is within 0.01% over 100 s. A
congestion-avoidance ACK costs 17.5 ns against Reno's 10.4. HyStart++ and the
spurious-loss undo are not done.

Each switch must be 0 or 1, and the namespace name is pasted from their values
(`ts1_sack1_ecn1_rack1_cubic0` to `ts0_sack0_ecn0_rack0_cubic1`), so another switch adds
one token, not twice the names.

## Consequences
- **Testing the builds.** `tcp_test` runs the default build. `tcp_test_no_timestamps`
  (SACK, ECN and RACK), `tcp_test_no_rack` (RFC 6675 alone), `tcp_test_minimal` (none)
  and `tcp_test_cubic` compile the library's source with other switch values and run the
  same cases; the cases of a feature drop out with it. The cases that pin RFC 6298, 6582 and 6675
  timelines turn RACK off at runtime (`test_config`); the lossy transfers keep it.
- **Further features.** Pacing is a behaviour of the sender more than state: its state is
  two instants, so it is a runtime switch (`config::pacing`), not a build one. If the
  switches multiply past what one test build each can cover, a feature-set template
  (alternative 2) should replace them.
- **Payload per segment.** A peer that negotiates timestamps gets 12 bytes less payload
  per segment. The tests that count bytes per segment turn them off.
- **Revisit** if a composition needs two TCP feature sets in one image.

## Evidence
- `libraries/net/tcp/tests/tcp_test.cpp`, the timestamps section. Every behaviour above
  has a case whose mutation is killed: PAWS, the 24-day expiry, the dropped segment
  without the option, the TS.Recent rule, the TSecr RTT sample, the off-link window cap,
  the MSS reduction, the SYN-only offer and the simultaneous open. Lossy and reordering
  transfers with timestamps deliver every byte.
- `netstack_ipv4_test` "off the local link, window scaling comes with timestamps (PAWS)".
- The SACK cases of `tcp_test` and `research/protocols/compliance/rfc2018.md`. With
  three holes in a ten-segment flight, SACK resends all three within one 10 ms round
  trip; NewReno takes 20 ms more (2026-12-10).
- The ECN cases of `tcp_test`, `netstack_ipv4_test` "TCP data is ECN-capable, and a
  router's CE marks slow the sender without loss (RFC 3168)" (a router marking every
  tenth ECT packet: no loss, no retransmission), and
  `research/protocols/compliance/rfc3168.md`.
- The RACK and TLP cases of `tcp_test` and `research/protocols/compliance/rfc8985.md`.
  Each behaviour above has a case whose mutation is killed. A lost retransmission and a
  lost tail are repaired without the RTO that RFC 6675 alone waits for.
- The CUBIC cases of `tcp_test` (W_cubic against a `long double` reference, fast
  convergence, the Reno-friendly region, the target cap, idle) and of `tcp_test_cubic`
  (a connection's window after a loss at 100 ms RTT), and
  `research/protocols/compliance/rfc9438.md`.
- `tcp_bench` (README): timestamps and SACK add about 120 ns to a segment and its ACK,
  RACK 85 ns more.
