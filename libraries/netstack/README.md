# netstack

Status: experimental (0.1.0). Decisions 0019, 0021, 0022.

The native IPv4 stack for one interface, composed from `ethernet`, `ip`, `udp` and `tcp`:
ARP resolution with parked frames and ongoing address defense (RFC 5227 2.4), IPv4 option
validation (source-routed datagrams dropped), fragment reassembly into leases from an
optional pool (`enable_reassembly`), ICMP echo and rate-limited errors (port and protocol
unreachable, reassembly time exceeded), received ICMP errors delivered to TCP (RFC 5927
window check, RFC 5461 soft errors) and UDP (`udp_socket::take_error`), IGMPv2 membership
with delayed query responses, report suppression, IGMPv1 querier compatibility and Leave,
UDP sockets and TCP listeners/streams that satisfy the async-io concepts
(`vtr/net/stack.hpp`), and `attach_device`/`receive_loop` to drive it from any
`packet_device` (`vtr/net/device.hpp`). TCP ISNs (RFC 6528) and ephemeral ports (RFC 6056)
are keyed by `stack_config::secret`. Checksum offload: a device reporting
`tx_checksum_offload` gets TCP and UDP headers carrying only the pseudo-header sum, and
`input(frame, l4_checksum_ok)` skips the transport check for a frame the device vouched
for (`receive_loop` passes the device's `rx_checksum_ok()` when it has one).

Example: `examples/netstack_example.cpp` (frames in, frames out: an ARP request and a ping answered with no device or executor).

Untrusted input: frames from the network, fuzzed by its own target (`netstack_input_fuzz`)
Footprint gate: `netstack_footprint`, `m1_footprint_tap`, `m1_footprint_uefi`

## Benchmarks

2026-12-07, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), clang 20
optimized (linux-clang), fastest of 5 runs at a 1-minute load average of 4.2 to 6.6 (the
machine is shared). Reproduce with `tools/bench/collect.py netstack_bench`.

| Benchmark | ns/op |
|---|---|
| TCP pure ACK input, 1 connection | 199 |
| TCP pure ACK input, 32 connections | 230 |
| poll, 1 idle connection | 5.6 |
| poll, 32 idle connections | 5.6 |
| ARP request for us, reply sent | 122 |
| TCP segment to no connection, RST sent | 208 |
| UDP 64-byte datagram out (IPv4, UDP checksum, transmit) | 123 |

The ACK input path covers the keyed index lookup, checksum and state machine; poll is
the same for 1 or 32 idle connections (timer heap, decision 0022 per-poll work).

## Ownership and lifetime
The stack owns connection, listener and socket slots (fixed counts) and the TCP ring
memory passed at construction. Handles are (index, generation) pairs; operations on a
handle whose slot was reused fail with `error::closed`. A closed stream finishes its
connection in the background (FIN, TIME-WAIT); when every slot is busy, TIME-WAIT slots
are reused. Received UDP datagrams keep their receive frame lease until read (8 per
socket). A TCP read that waits lends its lease's spare region to the connection, so
in-order data arriving meanwhile skips the receive ring (`stack_stats::tcp_direct_bytes`);
on the TAP composition this took bulk receive from 220 to 251 MB/s (best of six) and the
app's median user CPU per 256 MiB from 0.62 to 0.50 s (2026-12-07, i7-4810MQ, shared
machine). Destroying a read that already took data loses that data with its lease, as
for any abandoned read. `write_owned(lease)` (`io::owned_write_stream`) keeps the lease
in the connection and builds frames from it, retransmissions included, until the peer
acknowledged it; at most eight leases or copied-write ranges are outstanding per connection
(the writer waits beyond that), and closing or resetting the connection releases them. On
the image this took chargen from 62-142 to 283-410 MB/s (2026-12-07, same machine).

## Cancellation
All waits take tokens; canceled operations complete with `error::canceled`. Cancellation
callbacks only queue wakeups.

## Locality and concurrency
Single core. The stack is an `io::event_source`; `poll()` resumes queued wakeups and runs
timers, `next_deadline()` bounds the run loop's sleep. Protocol processing never resumes
a coroutine.

## Allocation
None after construction. Transmit frames come from a caller-supplied pool; reassembly
buffers from another (optional) one, held until the datagram completes, is read, or times
out (30 s).

## Not supported

IPv6; more than one interface; forwarding; SACK, timestamps, ECN, RACK/TLP, CUBIC,
pacing and path MTU discovery (deferred, decision 0022); TCP urgent data beyond inline
delivery; raw sockets; multicast routing beyond one host's IGMP membership; more than 32
TCP connections or 16 UDP sockets per stack (compile-time limits).

## Verification
`tests/netstack_test.cpp` runs two or three simulated hosts on a shared segment
(`tests/sim_network.hpp`): the stream and datagram contract suites (also over loss,
duplication, jitter and corruption), ARP and ICMP, hostile random frames, zero windows,
refused and timed-out connects, slot recycling, keyed ISNs and ports.
`tests/ipv4_test.cpp` (`netstack_ipv4_test`) drives one host from a raw peer: reassembly in
reverse order, overlap rejection, timeouts with ICMP time exceeded, slot eviction,
fragments without reassembly, option handling, port unreachable delivered to the sender's
socket, the ICMP token bucket, forged ICMP errors outside the TCP window, IGMP timers,
suppression and Leave, and address defense.
