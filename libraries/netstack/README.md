# netstack

Status: experimental (0.1.0). Decision 0019.

The native IPv4 stack for one interface, composed from `ethernet`, `ip`, `udp` and `tcp`:
ARP resolution with parked frames, ICMP echo, IGMPv2 membership, UDP sockets and TCP
listeners/streams that satisfy the async-io concepts (`vtr/net/stack.hpp`), and
`attach_device`/`receive_loop` to drive it from any `packet_device` (`vtr/net/device.hpp`).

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
None after construction. Transmit frames come from a caller-supplied pool.

## Verification
`tests/netstack_test.cpp` runs two or three simulated hosts on a shared segment
(`tests/sim_network.hpp`): the stream and datagram contract suites (also over loss,
duplication, jitter and corruption), ARP and ICMP, hostile random frames, zero windows,
refused and timed-out connects, and slot recycling.
