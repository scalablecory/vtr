# tcp tests

The evidence behind the Verification summary in `../README.md`. The component has no
`mutations.json` yet.

## tcp_test

`tests/tcp_test_*.cpp`, one target; `tests/tcp_test.hpp` holds the harness and lists
which file holds which section. Two connections over a simulated wire with virtual time,
loss, reordering, targeted drops, wraparound, zero windows, aborts and timeouts; window
scale negotiation (both, one side) with a 600 kB transfer over 256 KiB windows; Nagle
with and without nodelay; delayed, every-second and quick ACKs; immediate duplicate
ACKs; the challenge ACK budget and unacceptable ACKs; urgent marks; keep-alive probing
and abort; a path MTU decrease mid-transfer and a path that silently drops large
segments.

The "peer:" cases play the peer segment by segment: for every exchange the connection
starts (active and passive open, data, its FIN first or second, keep-alive) a peer that
accepts, refuses, answers late, twice or never; the table above them names the case for
each. SYN flood eviction is tested at the stack level (`netstack_ipv4_test`).

## tcp_differential_netns

`tests/interoperability/tcp_differential.cpp` (at the repository root) sends the same segments to Linux's TCP
through a TAP device and to the native stack, and compares what each answers, normalized
(flags, sequence numbers relative to the initial ones, payload lengths, SYN options):
closed and listening ports, a repeated SYN, a stray ACK, in-order, out-of-order,
duplicate and out-of-window data, inexact and exact RSTs, a SYN and an ACK of unsent data
on an established connection, a segment without ACK, FINs, and the application's data
retransmitted until acknowledged. One difference is allowed: Linux delays its ACK of a
FIN so the application's close carries it, where this stack acknowledges the FIN at once
(both allowed, RFC 1122 4.2.3.2).
