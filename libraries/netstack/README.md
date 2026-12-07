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

## Benchmarks
`netstack_bench`, linux-clang (RelWithDebInfo), Intel Core i7-4810MQ (Haswell, 2.8 GHz,
not pinned), 2026-12-07: TCP pure ACK input 177 ns with 1 connection and 204 ns with 32
(keyed index lookup, checksum, state machine), `poll()` 5.5 ns with 1 or 32 idle
connections (timer heap), ARP request answered 119 ns, segment to no connection answered
with RST 193 ns.

## Ownership and lifetime
The stack owns connection, listener and socket slots (fixed counts) and the TCP ring
memory passed at construction. Handles are (index, generation) pairs; operations on a
handle whose slot was reused fail with `error::closed`. A closed stream finishes its
connection in the background (FIN, TIME-WAIT); when every slot is busy, TIME-WAIT slots
are reused. Received UDP datagrams keep their receive frame lease until read (8 per
socket).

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
