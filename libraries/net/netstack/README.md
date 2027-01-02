# netstack

Status: preview (0.4.0). Decisions 0019, 0021, 0022, 0042, 0043.

Names: target `vtr::netstack`, include `<vtr/net/...>`, namespace `vtr::net` (decision 0035).

The native network stack for one interface, for a program with no operating system under
it: Ethernet and ARP, IPv4, and IPv6 when the composition sizes it in, with UDP and TCP
sockets that satisfy the async-io concepts, composed from `ethernet`, `ip`, `udp` and
`tcp`. It is not a router (one interface, no forwarding) and not a socket layer for a
program that has an operating system. [USAGE.md](USAGE.md) shows it in use.

- ARP resolution with parked frames and ongoing address defense (RFC 5227 2.4).
- IPv4 with option validation (source-routed datagrams dropped), fragmentation and
  reassembly, path MTU discovery, static routes and an interface MTU.
- ICMP echo (`stack::ping`, both families) and rate-limited errors; received errors
  delivered to TCP (RFC 5927 window check, RFC 5461 soft errors) and UDP.
- IGMPv3 group membership with the IGMPv2 and IGMPv1 compatibility modes.
- UDP sockets, bound to a port or connected to a peer; TCP listeners and streams; their
  dual-stack IPv6 forms.
- IPv6: link-local and SLAAC addresses (RFC 7217 identifiers) with DAD, neighbor
  discovery, MLDv2, path MTU, fragmentation and reassembly.
- TCP ISNs (RFC 6528), ephemeral ports (RFC 6056), SYN cookies (RFC 4987) and flow labels
  (RFC 6437), each keyed by its own subkey of `stack_config::secret`.
- Checksum offload and TCP segmentation offload for a device that offers them.
- Pay-for-use per protocol (`stack_protocols`) and table sizes chosen at run time
  (`stack_limits`), the tables one run from a page source.
- Several stacks on several cores sharing one address, a frame steered to its core.

API: `vtr/net/stack.hpp` (`stack`, `protocol_stack`), and what it includes:
`vtr/net/tcp_sockets.hpp` (`tcp_stream`, `tcp_listener`, `tcp6_stream`, `tcp6_listener`)
and `vtr/net/udp_sockets.hpp` (`udp_socket`, `udp6_socket`); `vtr/net/stack_config.hpp`
(`stack_config`, `stack_limits`, `stack_protocols`, `protocols_of`, `tcp_pools`,
`ipv6_config`), `vtr/net/tcp_buffer_pools.hpp` (`tcp_buffer_pools`), `vtr/net/device.hpp`
(`attach_device`, `receive_loop`, `sorting_receive_loop`, `steered_receive_loop`),
`vtr/net/steering.hpp` (`flow_steering`, `steer`), `vtr/net/receive_spread.hpp`
(`receive_spread`), `vtr/net/known_frame.hpp` (`knows_frame`), `vtr/net/segmentation.hpp`
(`segment_tcp_frame`, `complete_checksum`), `vtr/net/host_adapters.hpp`
(`dhcp_host_adapter`, `dhcp6_host_adapter`, `link_local_host_adapter`),
`vtr/net/stack_stats.hpp` (`stack_stats`), `vtr/net/legacy.hpp` (`net::legacy`),
`vtr/net/tcp_waits.hpp` (`tcp_wait`, `tcp_watch`: what a connect or write waits on).

Examples: `examples/netstack_first.cpp` (a page served over TCP to a laptop on a
simulated cable), `examples/netstack_sensor.cpp` (two machines put together by hand, UDP
only, over a lossy cable), `examples/netstack_trouble.cpp` (each failure a program meets,
with how long it takes) and `examples/netstack_example.cpp` (frames in and out with no
device or executor: the pay-for-use gate's program).

Untrusted input: frames from the network, fuzzed by its own target (`netstack_input_fuzz`; IPv6 by `netstack_input6_fuzz`; `knows_frame` by `netstack_known_frame_fuzz`)
Footprint gate: `netstack_footprint`, `netstack_udp_only`, `netstack_all_protocols`, `netstack_ipv6_linked`, `m1_footprint_tap`, `m1_footprint_uefi` (the M1 images: IPv4 with TCP, no IPv6 symbol, from the list `netstack_ipv6_linked` shows matching)
Compliance matrices (`research/protocols/compliance/`): `ieee802.3.md`, `rfc768.md`, `rfc791.md`,
`rfc792.md`, `rfc826.md`, `rfc1122.md`, `rfc2236.md`, `rfc3376.md`, `rfc3442.md`, `rfc3810.md`,
`rfc3927.md`, `rfc4443.md`, `rfc4861.md`, `rfc4862.md`, `rfc5227.md`, `rfc5961.md`,
`rfc6056.md`, `rfc6528.md`, `rfc8200.md`, `rfc8415.md`, `rfc9293.md`.

## Files

- `include/vtr/net/stack.hpp`: `stack` for one interface and `protocol_stack`, which takes
  the run its limits ask for from a page source.
- `include/vtr/net/tcp_sockets.hpp`: the TCP sockets (`tcp_stream`, `tcp_listener` and
  their IPv6 forms), which `stack.hpp` includes.
- `include/vtr/net/udp_sockets.hpp`: `udp_socket` and `udp6_socket`, which `stack.hpp`
  includes.
- `include/vtr/net/tcp_waits.hpp`: `tcp_wait`, the `tcp_watch` concept and
  `watched_awaiter`, which tells a watch what a connect or write waits on (decision 0244
  amendment A4); `stack.hpp` includes it.
- `include/vtr/net/stack_config.hpp`: `stack_config`, `tcp_pools`, `stack_limits`,
  `stack_protocols` and `ipv6_config`.
- `include/vtr/net/tcp_buffer_pools.hpp`: `tcp_buffer_pools<A>`, a stack's receive and
  send `paged_buffer_pool`s over one page source, which every composition hands its stack.
- `include/vtr/net/detail/held_buffer.hpp`: `held_buffer`, a connection's leased buffer
  kept as a lease's parts.
- `include/vtr/net/detail/longer_queue.hpp`: `datagram`, one that waits for its reader, and
  `paged_queue`, those that a socket holds beyond its slot's eight.
- `include/vtr/net/detail/igmp_tables.hpp`: the IGMP group table, its timers and the
  state the first join installs (`igmp::state`, `igmp::stats`).
- `include/vtr/net/stack_reports.hpp`: `udp_error`, `udp6_error`, `router_flags6` and
  `echo_reply`, what the stack reports as plain values, and `ipv6_events`, whom it tells
  of its IPv6 addresses and of routers' name servers (`stack.hpp` includes it).
- `include/vtr/net/stack_stats.hpp`: `stack_stats`, the stack's counters.
- `include/vtr/net/transmitter.hpp`: `transmit_fn` and `card_calls`, what a stack asks of
  its network card, and `transmitter`, one card's; `stack.hpp` includes it.
- `include/vtr/net/device.hpp`: `attach_device` and the receive loops that connect a
  `packet_device` to a stack (`steered_receive_loop` for per-core stacks,
  `sorting_receive_loop` for a stack that does not get every frame); `attach_device<Edit>`
  rewrites each frame before the device takes it (the link-local option's ARP broadcast,
  decision 0112).
- `include/vtr/net/steering.hpp`: `flow_steering` and `steer`, which say which core's
  stack a frame belongs to when per-core stacks share an address.
- `include/vtr/net/receive_spread.hpp`: `receive_spread`, the rule in place of
  `flow_steering` for a card that spreads frames over its queues itself: Toeplitz's hash
  and a table (receive side scaling), the same in the card and in `steer`.
- `include/vtr/net/known_frame.hpp`: `knows_frame`, whether a stack has a connection, a
  listener or a socket for a frame, or would refuse it.
- `include/vtr/net/segmentation.hpp`: software TCP segmentation and checksum completion,
  the reference for devices with offload.
- `include/vtr/net/host_adapters.hpp`: `dhcp_host_adapter`, `dhcp6_host_adapter`,
  `link_local_host_adapter` (a `linklocal::host`: prefix 0, no router), `probe_series`
  (one prober's share of the stack's RFC 5227 probe series, for two probers), the
  socket sources and the interface-address callbacks that attach the protocol clients to
  a stack.
- `include/vtr/net/legacy.hpp`: `net::legacy`, the TCP streams, listeners, connects and
  sources and the UDP sockets, binds and socket sources in the old form (failures as
  codes) for callers not yet converted.
- `include/vtr/net/detail/ipv6_tables.hpp`: the IPv6 state (addresses, neighbor cache,
  routers, prefixes, pending frames, MLD groups, path MTUs), held only by a stack whose
  protocols include IPv6.
- `include/vtr/net/detail/stack_tables_impl.hpp`: the template bodies of construction: the
  protocol hooks a `protocol_stack<P>` installs and its tables' run, sized and built.
- `include/vtr/net/detail/stack_impl.hpp`: the other bodies of `stack.hpp`'s inline and
  template functions (`tcp_stream`'s, `protocol_stack`'s, the run's chunk source).
- `include/vtr/net/detail/slot_chunks.hpp`: `slot_chunks`, the connection slots in chunks
  of up to 32 from the page source, with their directory, free-slot and chunk bitmaps and
  generations.
- `include/vtr/net/detail/bit_tree.hpp`: `bit_tree`, a hierarchical bitmap whose lowest
  and next clear bits are found in a few words at any size.
- `include/vtr/net/detail/port_index.hpp`: `port_index`, the ports of the UDP sockets and
  listeners in use, an open-addressed table in the stack's run.
- `include/vtr/net/detail/slot_list.hpp`: `slot_list`, an intrusive list of slots, and
  `slot_lists`, the connection lists that a full table, the end of a turn and the output
  retry take from.
- `include/vtr/net/detail/slot_chunks_impl.hpp`: `slot_chunks`' taking, giving back and
  trim.
- `include/vtr/net/detail/stack_internal.hpp`: constants and functions shared by the
  stack's source files, such as the rule of who waits for a neighbor's address.
- `include/vtr/net/detail/stack_waits.hpp`: `wait_node` (a suspended socket operation),
  the slots' `handle_id` and the stack's fixed delays and queue sizes.
- `include/vtr/net/detail/stack_awaiters.hpp`: the awaiters of `tcp_connect`,
  `tcp6_connect`, `ping`, `next_poll` and the device backoff, declared in `stack` and
  defined there.
- `include/vtr/net/detail/table_entries.hpp`: the entries of the stack's smaller tables
  (reassembly, frames that wait for an address, path MTUs, the 4-tuple index).
- `src/stack_tables.cpp`: the limits checked against the protocols, the tables' run laid
  out and built, and destroyed.
- `src/stack.cpp`: construction, device attachment, wakeups, polling, timers and the
  protocol hooks.
- `src/stack_input.cpp`: frames in: Ethernet, ARP, IPv4 acceptance and options, delivery
  and fragment reassembly.
- `src/stack_frames.cpp`: frames out: IPv4 and Ethernet headers, ARP resolution, address
  configuration and conflicts.
- `src/stack_readdress.cpp`, `src/stack_readdress6.cpp`: `set_mac` and `announce_ipv6`,
  another hardware address under a running stack; linked only by a call of them.
- `src/stack_end_connections.cpp`: `end_connections`, for a machine that left its network;
  linked only by a call of it.
- `src/stack_connect_from.cpp`: `next_connect_from`, the local port of a connection by a
  card's rule; linked only by a call of it.
- `src/stack_ask_routers.cpp`: `look_at_link` and `ask_routers_again`, for a machine that
  sees its cable; linked only by a call of one.
- `src/stack_protocols.cpp`: input above IPv4: ICMP, path MTU discovery, UDP delivery,
  TCP segments and resets.
- `src/stack_igmp.cpp`: IGMPv3 group membership with the IGMPv2 and IGMPv1 compatibility
  modes, linked only by a call of `join_group`.
- `src/bit_tree.cpp`: `bit_tree`'s bodies, one copy an image.
- `src/port_index.cpp`: `port_index`'s sizing, insertion and backward-shift removal.
- `src/stack_tcp.cpp`: TCP connection slots: allocation and reclaim, ISNs, ephemeral
  ports, output, the connection index and the timer heap.
- `src/stack_streams.cpp`: binding and listening, `tcp_stream`, `tcp_listener` and
  connect.
- `src/stack_receive.cpp`: `tcp_stream` as an `io::receive_stream` (`wait`, `data`,
  `consume`, `take`), linked only by a call of it.
- `src/stack_changes.cpp`: `tcp_stream::changed`, which waits for what the stack does next
  with a connection, linked only by a call of it.
- `src/stack_udp.cpp`: UDP send (one body, `send_as`, that `send_to` and `send_from`
  share; `send_from`'s check of the source, linked only by a program that calls it, a
  DHCP client over the native stack), receive and close.
- `src/known_frame.cpp`: `knows_frame`, linked only by a composition of several stacks.
- `src/stack_echo.cpp`: `stack::ping` and its replies, linked only by a composition that
  pings.
- `src/stack_ipv6.cpp`: the IPv6 interface, addresses and their duplicate address
  detection, input, ICMPv6, path MTU and timers.
- `src/stack_nd6.cpp`: IPv6 neighbor discovery: the neighbor cache, solicitations and
  advertisements, router advertisements and redirects.
- `src/stack_mld6.cpp`: MLDv2 (with MLDv1 compatibility) and the group table.
- `src/stack_output6.cpp`: the IPv6 output path: packets, flow labels, ICMPv6 errors,
  next hop and default routers, fragmentation.
- `src/stack_reasm6.cpp`: IPv6 reassembly, linked only by a `protocol_stack` with IPv6.
- `src/stack_tcp6.cpp`: TCP over IPv6 and the dual-stack handles.
- `src/stack_udp6.cpp`: UDP over IPv6 and `udp6_socket`.

The IPv6 files are reached only through hooks, so a stack without IPv6 links none of
them.

## Ownership, cancellation, allocation

The stack owns connection, listener and socket slots (counts from `stack_limits`) and, for
each connection, the buffers of what came and is not read, and the send buffer if
something copied is unacknowledged, that it leased from the `tcp_pools` (which outlive it;
the stack's destructor returns those still held). Handles are (index, generation) pairs;
operations on a handle whose slot was reused fail with `error::closed` (a TCP stream's
throw it as `state_conflict`, below). A closed stream finishes its connection in the
background (FIN, TIME-WAIT); when every slot is busy, TIME-WAIT slots are reused, then
closed ones waiting only on FINs, then a closed one whose peer has stopped answering (its
data or FIN timed out at least once, or a zero-window probe went unanswered) is reset and
its slot reused (`stack_stats::tcp_orphans_reset`, decision 0064): a peer that vanishes
after our FIN cannot hold the table for the minutes its retransmissions take. A closed one
whose peer still answers, however slowly, is reset only once it has been closed longer
than the application's `stack_config::tcp_orphan_drain_limit` (decision 0065; none by
default, so a zero window the peer answers may stay as long as it likes, RFC 9293
MUST-37). After these goes the oldest half-open connection. Last comes a client that waits
to be accepted: the longest waiting one of the listener with the most, by a reset, and
only if more wait there than at the newcomer's own listener. So a port whose program does
not accept cannot keep the other ports from serving, and an accepted connection is never
taken (`tcp_syn_evicted` counts both). The same order runs when a slot chunk is refused.
With SYN cookies, a SYN that finds no place gets a cookie and resets nothing; the cookie's
ACK may.

Received UDP datagrams keep their receive frame lease until read (8 per socket). A TCP
read that waits lends its lease's spare region to the connection, so in-order data
arriving meanwhile takes no receive buffer (`stack_stats::tcp_direct_bytes`). Bytes that
reach one between that delivery and the read's resumption go into the same read.
Destroying a read that already took data loses that data with its lease, as for any
abandoned read. `write_gather(lease)` (`io::gather_write_stream`) copies a gather table's
ranges into the send ring in order, as far as it has room. `write_owned(lease)`
(`io::owned_write_stream`) copies a lease of at most a segment into the send ring and
drops it at once; a larger one it keeps in the connection and builds frames from,
retransmissions included, until the peer acknowledged it. The write waits until
`tcp::connection::owned_room` admits it: ring room for a copy, or for a lent lease what
waits unsent is less than a segment (decision 0117 amendment A1), so a reader that stops
reading holds one unsent lease plus what its window took, and a stream of small flushes
(an event stream's) holds none in flight. Once `close()`, `abort()` or the stream's
destructor has returned, the stack holds no lease of the caller's, so a pool may end with
the program's last stream: what a close finds lent and not acknowledged is copied into
pages of the stack's own and sent from there.

### When a write leaves

A full segment leaves before the write returns. What is shorter waits, as the writer says
(decision 0293):

- `io::write`: for the end of the stack's turn, so the short writes of one turn, whoever
  made them, leave in one segment. A turn ends when `poll()` has resumed what was ready,
  after every 64 of these resumptions, and at the start of the next `poll()` for what was
  written outside one, which `next_deadline()` then makes due at once. A lone write leaves
  at the same time on the stack's clock as if it hadn't waited.
- `io::more`: for what follows. No timer lets go of it, and keep-alive counts the
  connection as idle. The next write without `io::more` does, an empty one too, and an
  end, `shutdown_write()` and `close()`.
- `io::flush`: for nothing. It leaves before the write returns, with all that waited.
- With `io::end`, and in `shutdown_write()`, the FIN leaves on the last segment when the
  peer's window has room.
- A `close()` with input unread sends what waits, as much as the peer's window, the
  congestion window and the card take at once, and then the reset, which drops the rest.
  `abort()` sends the reset alone.

With a send buffer of fewer than four full segments nothing is held (`tcp`'s README,
"Defaults and options").
When the device or the frame pool refuses a frame, the retry sends all, held or not.

### What a connect or write waits on

`stack::tcp_connect(to, token, watch)` and `tcp_stream::write(lease, token, option,
watch)`, for a `watch` that satisfies `tcp_watch`, tell it once what the operation waits
on when it suspends (`tcp_wait`): a connect the SYN-ACK, until its SYN's retransmission
timer; a write that found no room the peer's window when it is 0 and the persist timer is
armed, until the next zero-window probe, else acknowledgments, until the retransmission
timer, with the bytes queued and the window. `waited()` follows once, when it resumes; a
coroutine destroyed while it waits is told none. A write the ring takes at
once tells nothing. `tcp_stream::send_wait()` gives the same answer to a program that asks
(a host showing its request's send). The forms without a watch are unchanged, and a
program that never names one links none of it.

### Errors

The TCP handles and UDP sockets are converted to decision 0096 (`io::byte_stream`'s and
`io::datagram_socket`'s converted forms, async-io's README, Errors).

- `protocol_stack`'s constructor (and `stack::table_bytes`): throws `invalid_argument`
  (`invalid_argument`) for limits its protocols cannot use (a linked protocol with no
  entries; more connections, listeners or UDP sockets than the 32-bit slot numbers hold;
  IPv6 outside its bounds in `stack_config.hpp`), before taking any memory;
  `out_of_space` (`no_space`) when the page source refuses the tables' run. Nothing is
  left behind.
- `tcp_listen`, `tcp6_listen`: throw `state_conflict` (`address_in_use`) for a port
  already listened on, in either family; `out_of_space` (`no_space`) when every listener
  slot of `stack_limits` is taken (a configuration limit, not one to wait out);
  `tcp6_listen` throws `invalid_argument` (`unsupported`) on a stack without IPv6.
- `tcp_connect`, `tcp6_connect`: throw `invalid_argument` for a broadcast, multicast or
  port-0 destination, and (`address_unavailable`, `unsupported`) with no source address
  or no IPv6; `connection_failure` for a refusal (`connection_refused`), a timeout
  (`timed_out`, or the soft error heard meanwhile: `host_unreachable` when the address
  resolution failed, or an ICMP net or host unreachable), a stack without an address or
  a destination with no next hop (`network_unreachable`, at once, before a SYN) or an
  ICMP hard error. A soft error does not end a connect before its timeout (RFC 9293
  MUST-56; Known hazards). `canceled` and `no_buffer_space` (every connection
  slot busy, no buffer for its connection, or no free local port: answered at once) stay
  values.
- `accept`: the values are `io::is_accept_outcome`'s (`closed` for a closed listener,
  `connection_aborted` for a queued connection the peer reset, `canceled`); nothing else
  is expected, and anything else would throw.
- `read`, `write`, `write_owned`, `write_gather`: `connection_failure`
  (`connection_reset`, `connection_aborted`, `timed_out`) when the connection fails;
  `state_conflict` (`closed`) for a closed or reclaimed handle and for a write after
  `shutdown_write()`; `invalid_argument` for a read into a lease with no spare room.
  End of stream (0 bytes) and `canceled` are values. The lease goes back to its pool as
  the exception leaves the awaiter; the stream is then usable only for `close()`.
- `shutdown_write()`: throws `state_conflict` (`closed`) on a closed handle.
- `udp_bind`, `udp_connect`, `udp6_bind` (and the socket sources' `open()`): throw
  `state_conflict` (`address_in_use`) for a port (or port and peer) already bound, in
  either family; `out_of_space` (`no_space`) when every UDP slot of `stack_limits` is
  taken; `udp6_bind` throws `invalid_argument` (`unsupported`) on a stack without IPv6.
- `receive_from`, `send_to`: the values are `io::is_datagram_outcome`'s: `canceled`,
  `no_buffer_space` (no frame for the datagram or one of its fragments, too few places for
  the fragments to wait in, or the card did not take it: answered at once),
  `host_unreachable` (so many neighbors are being asked for that this one can't be; a
  datagram to another may go), `network_unreachable` (no route) and `connection_refused`.
  A connected socket (`udp_connect`) whose peer answered a datagram with port or protocol
  unreachable reports `connection_refused` once, on its next receive or send (that send
  sends nothing and hands its lease back), as a connected Linux socket does; an
  unconnected socket hears of ICMP errors only through `take_error()`, so a forged error
  cannot end a server's loop. They throw `state_conflict` (`closed`) on a closed socket (a
  receive pending at the close included), `invalid_argument` (`message_too_long`) for a
  datagram over UDP's limit or, with `set_dont_fragment(true)`, over the path MTU, and for
  IPv6 (`address_unavailable`, `invalid_argument`) with no source address for the
  destination (before DAD passes) or an unspecified destination or port 0. The lease goes
  back to its pool as the exception leaves the awaiter; nothing was sent.
- `send_from`: `send_to`'s values and throws, and `invalid_argument` (`invalid_argument`)
  for a source that is neither the interface's address nor 0.0.0.0 to the limited
  broadcast, sending nothing.
- `ping`: a value always (`io::completion<echo_reply>`): `unsupported`,
  `address_unavailable`, `network_unreachable`, `message_too_long` and `no_buffer_space`
  when nothing was sent; `host_unreachable` (or `network_unreachable`) when the address
  resolution can't begin or fails, or an ICMP error quoting the request arrives; else no
  reply ends only with the token (`canceled`).

Callers not yet converted (http, dhcp, dhcp6, dns, mdns, ntp, the compositions, until
13j's E9) use `vtr/net/legacy.hpp`: `net::legacy::tcp_stream`, `net::legacy::udp_socket`
and the rest wrap these in `io::legacy_stream`, `io::legacy_datagram_socket` and friends,
which return each thrown code as before.

The packet devices under the stack are converted too (async-io's `vtr/io/packet.hpp`): a
device's receive and `try_transmit` throw a refused frame (`invalid_argument`), a stopped
device (`state_conflict`, `closed`) and a failed one (`io_failure`). The stack itself is
not converted, and `device.hpp` is its conversion boundary for them: `attach_device`'s
transmit hook (`noexcept`, as `stack::transmit_fn` is) catches a thrown failure and
returns its code, so the frame is dropped and counted (`tx_dropped`); `receive_loop` and
`steered_receive_loop` catch a receive's failure and treat its code as before: `closed`
ends the loop, any other waits out the device backoff (1 ms doubling to 1 s) and tries
again, so a failed device is polled once a second, never spun on.

### Cancellation

All waits take tokens; canceled operations complete with `error::canceled`. Cancellation
callbacks only queue wakeups.

### Locality and concurrency

Single core. The stack is an `io::event_source`; `poll()` resumes queued wakeups and runs
timers, `next_deadline()` bounds the run loop's sleep. Protocol processing never resumes
a coroutine.

Several cores: one stack per core, each over its own queue pair of a multiqueue device,
all with the same MAC and addresses (decision 0029). `vtr/net/steering.hpp` decides which
core a received frame belongs to (`net::steer`: a keyed hash of a service flow's addresses
and ports, port % cores for an ephemeral local port, the quoted flow for an ICMP error,
every core for address resolution; its rules are at the top of the header), and
`net::steered_receive_loop` (`device.hpp`) hands each frame its core does not own to a
`forward` callable of the composition's, which copies it to the owner (the
`multiqueue-http` example: a ring and a doorbell per core). A stack given
`stack_config::flow_share` and `flow_shares` takes only ephemeral ports p with p % shares
== share, so the replies to what it opens are steered back to it; both fields sit in
padding before `stack_config::neighbors` (as do `syn_cookies` and `ipv6_dad_transmits`:
`netstack_test` "the configuration's small fields sit in padding"), and one share (the
default) skips the check. A share past the count is refused at construction (it left the
stack no ephemeral port), and `steered_receive_loop` refuses steering split over a
different number of cores than the stack's shares, or a `self` that is not its share. A
datagram for no socket on an ephemeral port of another share draws no port unreachable
(counted in `udp_no_port`): the port may be open on that core, and a fragmented datagram,
steered by its addresses, can reach a core that is not the port's (RFC 1122 4.1.3.1's port
unreachable is a SHOULD for a port with no listener, and the host has one). The classifier
walks as many IPv6 extension headers as the stack does. Nothing in a stack is shared or
atomic; `netstack_steering_test` runs four stacks on one address with every frame put on a
random queue.

A card that spreads frames over its queues by a key and a table has its own rule:
`net::steer` takes a `receive_spread` (`receive_spread.hpp`) in the place of
`flow_steering`, and then names the core whose queue the card chose, but for UDP ports
from 49152 on and fragments.

### Allocation

One run at construction, the tables', from the `protocol_stack`'s page source (given back
by its destructor). With TCP the connection slots come from the same source in chunks of
up to 32 slots (with an IPv6 stack's addresses for them), one page run each (65,408 bytes
for 32 IPv6 slots of hello_web's, which `stack_tables.cpp` asserts stay within 64 KiB: a
slot holds its send buffer as a lease's parts, 24 bytes, not as a 40-byte lease): a
chunk is taken when no held chunk has a free slot, and the next poll gives back every
wholly free chunk but the lowest, so an idle stack holds its run and at most one chunk. A
chunk the source refuses is a full table: a SYN gets a cookie or is dropped
(`tcp_syn_dropped`), or evicts as at a full table; an open fails with `no_buffer_space`
(decision 0113 item 15). The run holds per connection of the limit its 4-tuple index
entries (two or four of 8 bytes: a slot number and a tag), timer heap and scratch entries
(12 bytes), its generation, a bitmap bit and a share of the chunk directory and its
bitmaps (31 to 47 bytes); the generations outlive the chunks, so a handle never matches a
slot of a chunk given back and taken again. Nothing per SYN, open or packet walks the
table: free slots and chunks are found through hierarchical bitmaps, a full table's
reclaim and eviction candidates, the connections waiting to be accepted and those whose
output is blocked are in intrusive lists, and an open's port is checked against the
4-tuple index.

Each connection leases its buffers from the `tcp_pools` the composition passes (decision
0113 item 8): receive buffers for what came and is not read, given back as it is read, and
a send buffer (`tcp_tx_buffer`) from the first byte that a write copies until all that was
copied is acknowledged or the connection has ended (decision 0297). So a quiet connection,
a half-open one and one in TIME-WAIT hold no buffer. Nobody can make a connection hold
more input than its window and a few buffers: the window is 64 KiB at first and grows for
a program that reads what comes, up to `tcp.largest_window`, nearly 64 MiB unless it is
set. A closed stream's unread input goes at once. Of the send buffer, one that the
program closed holds it until the peer has all, and one whose peer acknowledges nothing
until the retransmissions give up. A `paged_buffer_pool` over the page source holds only
what is leased, and `tcp_buffer_pools<A>` is the two of them. When the table is full and
nobody gives way, a SYN is dropped (`tcp_syn_dropped`) and an open ends with
`no_buffer_space`. A cookie's returning ACK that finds no slot then is dropped and counted
in `tcp_syn_dropped` too; the cookie stays valid for the client's retransmission. The
pools must outlive the stack, and the send pool's buffers hold `tcp_tx_buffer` bytes
(asserted); a stack without TCP takes `{}`.

Transmit frames come from a caller-supplied pool; reassembly buffers from another
(optional) one, held until the datagram completes, is read, or times out (30 s). When TCP
output finds the device refusing frames, every connection's
output waits for one retry (local backpressure, not loss): after 1 ms, doubling after each
retry that is blocked again up to 64 ms, back to 1 ms once output flows
(`detail::tx_retry_delay`, `tx_retry_max_delay`; counted in `tcp_output_blocked`). Who
shares the device and knows that it may have room calls `retry_output()`: then the retry
is at the next `poll()`.

`receive_loop` never spins on its device: it ends when the device is closed (VirtIO
after DEVICE_NEEDS_RESET), waits out other receive failures with the stack's device
backoff (1 ms doubling to 1 s, back to 1 ms on the next frame; `device_errors`), and an
empty receive pool 1 ms doubling to 64 ms (`detail::rx_retry_delay`,
`rx_retry_max_delay`, `rx_pool_max_delay`).

## Limits and frames

Frames: socket operations (accept, connect, read, write, send, receive, ping) are
awaiters and take none; `receive_loop` is one frame per attached device, for the device's
life (344 bytes with Clang and 592 with GCC in `netstack_sensor`, `tools/frames/frames.py
list`). A server's coroutines are the program's: in `netstack_first` a visitor costs 928
bytes of frames with Clang and 1568 with GCC, from the default frame pool. Each
connection's buffers are 16 KiB each by default (`net::default_tcp_buffer`), and it has
them only while bytes lie in them.

A UDP socket holds 8 datagrams until its program reads them; more are dropped and counted
(`udp_queue_drops`). A server with one socket for all its clients asks for more
(`hold_datagrams`), without a ceiling in the stack: their bytes are copied into blocks of
32 KiB from a page source, some 20 full datagrams each, taken as they come and given back
as they are read, and the frame that each came in is free at once. A flood can fill
all that was asked for, at every such socket at once, and the machine has to have that
memory: without it the program ends (decision 0295). What a datagram
takes is its bytes and what is left at the end of its block, so 2,048 datagrams of 2,020
bytes (15 to a block) take 4.3 MiB; one of more than 32 KiB has a block of its own, of 64
or 128 KiB.

Table sizes are the composition's, chosen at run time (decision 0113 item 15): construct a
`protocol_stack<P>` with a `stack_limits` (TCP connections, listeners, UDP sockets, frames
parked for ARP, reassembly slots, path MTU estimates, multicast groups, static routes;
defaults 32, 8, 16, 16, 4, 8, 4, 4) and pass it on as `stack&`. Its tables are one run of
`stack::table_bytes<P>(limits)` bytes from a page source (`alloc::pages`, the system's, by
default; given back when the stack is destroyed), so a zero leaves a table out;
`stack::bytes_at_limit<P>(limits, held)` adds every connection chunk at the limit, each
run as the page source holds it (a composition's worst case). The constructor throws
`invalid_argument` for limits its protocols cannot use and `out_of_space` when the source
refuses the run.

### Protocols per build

`stack_protocols P` (`tcp`, `reassembly`, `ipv6`) says at compile time which protocols'
code the stack links (`protocols_of(limits)` derives it from constant limits: a zero
connection or reassembly count, IPv6 only with addresses). The core reaches them only
through `protocol_hooks`, a constant table `protocol_stack<P>` picks at compile time;
every vtr build compiles with function sections and links with section GC
(`cmake/vtr.cmake`), so code no hook names is not in the program. `poll()` is
an entry too: with TCP it also ends the turns. Without TCP a segment
draws ICMP protocol unreachable; without reassembly a fragment is dropped and counted
(`fragments_dropped`). IGMP's code is linked by a call of `join_group`, which installs its
entry points (`igmp::state`) at the first join: a program that joins no IPv4 group links
none of it whatever its limits, and until the first join IGMP messages are ignored;
without groups (`groups = 0`, no `igmp::state`) IGMP is an unknown protocol and
`join_group` fails. What stays: the hooks pointer, the IGMP state pointer, the
challenge-ACK limiter and the TCP counters in `stack_stats` (data, a few dozen bytes).

Two TCP mechanisms stay runtime choices in every stack with TCP, by decision 0042: SYN
cookies (`stack_config::syn_cookies`: `make_cookie`, `check_cookie`, `send_cookie`,
`accept_cookie`, their subkey and two counters) and segmentation offload (`tso_pool_`,
`tso_frames`, the burst branches of TCP output), which a device offers or not at run
time. Their TCP features are per build (`VTR_TCP_*`, selectable as CMake options).
`netstack_udp_only` checks that `netstack_example` links no TCP, reassembly, echo or IGMP
symbols; `netstack_all_protocols` and `netstack_echo_linked` show the same patterns match
in `netstack_test` and `netstack_ipv4_test`.

### Keys, SYN cookies and offload

TCP ISNs (RFC 6528) and ephemeral ports (RFC 6056; algorithm 3 for a socket with a peer, a
random draw, algorithm 1, for `udp_bind(0)`, so a DNS query's port does not follow the
last one's) are keyed by subkeys of `stack_config::secret` (one per purpose: the ISN key
also gives each connection's timestamp offset, the other half of its hash), as are SYN
cookies (RFC 4987 3.6, under their own subkey; `stack_config::syn_cookies`, on by
default): a SYN that finds no free connection slot is answered without state instead of
evicting a half-open connection, and the ACK returning a valid cookie (64 to 128 s at
most, a 24-bit MAC over the four-tuple, the client's ISN, the period and the MSS index)
takes a slot then, evicting the oldest half-open one if it must. The client's window
scale, SACK and ECN ride in the SYN-ACK's TSval when it offered timestamps
(`tcp::cookie_syn_ack`), and are lost without.

Checksum offload: a device reporting `tx_checksum_offload` gets TCP and UDP headers
carrying only the pseudo-header sum, and `input(frame, l4_checksum_ok)` skips the
transport check for a frame the device vouched for (`receive_loop` passes the device's
`rx_checksum_ok()` when it has one). Segmentation offload (TSO): with a device that is an
`io::segmenting_packet_device` with checksum offload and `use_segmentation(large_pool)`,
TCP output over IPv4 and IPv6 takes a frame from the large pool and fills it with as many
whole segments as the windows and the frame allow (`tcp::connection::next_output`'s burst;
at most 65,535 bytes of IP packet, `stats().tso_frames`), and the device cuts it. A burst
is sent only to a resolved next hop (a frame that size never waits in the ARP or neighbor
queue); otherwise, and for urgent data, a segment carrying CWR, broadcast and multicast,
output is ordinary segments. `vtr/net/segmentation.hpp` has the software segmenter and
checksum completer (`segment_tcp_frame`, `complete_checksum`) the simulated device uses
(fuzz target `netstack_segmentation_fuzz`). Tests: `netstack_tso_test`,
`netstack_ipv6_test` "segmenting device" and "never waits".

### Routes and the interface MTU

`next_hop(dst)`: the destination itself on the subnet (and for broadcast and multicast),
else the router of the longest matching static route (`set_routes`, up to
`stack_limits::routes`; more are counted in `routes_dropped`; a route whose router is
0.0.0.0 is on the link), else the gateway; any() is no route. `set_interface_mtu(m)` sets
the interface MTU below the device's (DHCP option 26), at least 68 (RFC 791); 0 restores
the device's. It bounds the path MTU, the MSS offered, and live connections' segments at
once, under 576 too (`tcp::connection::set_link_mtu`: TCP's 536 floor is for ICMP's path
estimates, not the host's own link). A live connection's peer keeps the MSS it was offered
before (it is sent only in the SYN). `dhcp_host_adapter` applies both from a lease and
clears them on unbind; a renewal that changes neither address, prefix nor gateway does not
configure the address again (no ARP flush, no new announcement).

### Addresses that end

`configure` with another address, or with none, ends the IPv4 connections of the address
before: their operations fail with `connection_aborted` at once, and do not wait for a
timeout. IPv6 connections stay. `end_connections` ends all of both families: for a machine
that was taken off its network, where no peer can say that it is gone.

- Replaced (a lease in place of a link-local address) or lost to another host (RFC 5227
  2.4): the peers get resets, sent while the address is still ours.
- Gone (a DHCP lease ended by a NAK, by its time or by a release): nothing more leaves
  from it, not even a reset (RFC 2131 4.4.5), and a peer finds out when it next sends to
  whoever has the address. A stack without an address has no next hop for unicast.
- The same address set again, with another prefix or gateway, keeps them. The same address
  granted by a later lease does not: the client asks and probes for seconds first, and a
  connection that waited for it would stall without a word if it never came.

The stack does not see the cable. Who does keeps a `v6::link_watch` for it and tells the
stack of each look, twice a second or more, with `look_at_link(in, kept)`. While the cable
is out no address is checked and no router asked. When it is in again,
`ask_routers_again(known_for, kept)` begins both again: a check that was interrupted (RFC
4862 5.4), and up to three router solicitations for each return, never two within 4 s (RFC
4861 6.3.7).

Addresses from a router's prefix, prefixes and routers hold for `known_for` more from each
return, but never longer than the router said, unless a router repeats them; an address
that goes ends its connections, as any whose lifetime ends. With zero, for another link,
all that routers and neighbors told is forgotten at once, and each address that stays is
checked again before the first solicitation.

### Path MTU

Everything that fits the path is sent with DF, so the stack does path MTU discovery (RFC
1191). A larger UDP datagram (up to 65507 bytes) or echo reply goes in fragments with DF
clear (`send_ipv4_fragments`, RFC 791 3.2; `datagrams_fragmented`, `fragments_sent`,
`fragmentation_failures` when a frame is missing or refused, and the send then fails with
`no_buffer_space`); `udp_socket::set_dont_fragment(true)` refuses it instead. A device MTU
above what a frame holds (1500) is clamped. A "fragmentation needed" lowers the estimate
for its destination: to the next-hop MTU it carries, or to the plateau (RFC 1191 section
7) below the quoted datagram's length when it carries none, and never below 576
(`path_mtu_clamped` counts attempts to go lower; RFC 8900). For TCP the error must quote a
sequence number in flight (RFC 5927), and every connection to the destination takes the
new MSS and resends at once; UDP sockets fragment larger sends (or, with
`set_dont_fragment`, see `message_too_long`) and the new MTU in `take_error()`. A TCP
connection whose full-sized segments time out twice in a row on a path that sends no ICMP
drops to 536-byte segments, and the destination's estimate with it (black hole, RFC 4821 /
RFC 2923 2.1). Eight destinations are remembered by default (`stack_limits::path_mtus`,
the soonest to expire is replaced), each for 10 minutes, after which the interface MTU is
tried again. `path_mtu(dst)` reads the estimate.

### IGMP

`join_group` and `leave_group` (RFC 3376; matrices `rfc3376.md`, `rfc2236.md`): a join
or leave sends a State-Change Report at once (TO_EX {} or TO_IN {}, a whole-group join;
there are no source filters), repeated Robustness Variable less one times within the
1 s Unsolicited Report Interval, a later change to the same group replacing the earlier
one's repeats. A leave stops accepting the group at once. Queries are answered after a
random delay in (0, Max Resp Time]: a General Query with every group's IS_EX {}, a
Group-Specific one with that group's, a Group-and-Source-Specific one with IS_IN of the
queried sources (merged across queries, eight at most for one group at a time; past that
the group's full state, `igmp_stats().query_sources_dropped`). Queries of a length no
version has, with a bad checksum, IGMPv2 and IGMPv3 ones without Router Alert, and
General Queries not to 224.0.0.1 are ignored (`queries_ignored`). A nonzero QRV and QQIC
are adopted. An IGMPv1 query or an IGMPv2 General Query starts its Older Version Querier
Present timer (Robustness Variable times the Query Interval plus the query's Max Resp
Time), and while one runs the host speaks that version (RFC 3376 7.2.1): IGMPv1 or IGMPv2
reports to the group, per-group delays that another member's report suppresses, an
IGMPv2 Leave Group to 224.0.0.2 when ours was the last report, none in IGMPv1. A change
of mode cancels everything pending. In IGMPv3 mode older reports are ignored (7.2.2's MAY
is not offered). 224.0.0.1 is always accepted and never reported. Delays are drawn from
the stack's generator, keyed from `stack_config::secret`. Joins are not counted: one
`leave_group` leaves.

### Echo requests

`stack::ping` (RFC 1122 3.2.2.6 and RFC 4443 4.1, both SHOULD): one call for both
families (an IPv4 address as is or mapped: ICMP; an IPv6 one: ICMPv6) sends a request with
the caller's identifier, sequence and data and waits for the reply with the same
identifier and sequence from the address asked (any member's for a group or broadcast
address); the reply's data comes back in the lease with its source and the round-trip
time on the stack's clock. A failed address resolution, or a received error quoting the
request (its identifier and sequence, to the address asked), ends it with the error (RFC
1122 3.2.2.1); else no reply waits for the token (a deadline makes the timeout);
several pings wait at once; requests past the path MTU go in fragments. The waiters are a
list linked through the awaiters from one pointer in the stack (8 bytes, null when nothing
waits), and the reply input and the ICMP and ICMPv6 errors quoting a request are reached
through a waiting awaiter's hooks, so a composition that never pings links none of the
code (`src/stack_echo.cpp`); its ICMP errors still reach its UDP sockets and TCP
connections (`netstack_unpinged_test`, which `netstack_unpinged_linked` holds to no ping
symbol).

### Flow labels

Every TCP connection, UDP datagram flow and echo identifier carries a 20-bit label, never
0, from SipHash of its 5-tuple (addresses, protocol, ports; an echo's identifier as its
source port) under a subkey of `stack_config::secret` (RFC 6437, RFC 8200 3's SHOULD):
uniform, the same on every packet of the flow (a connection's is fixed when it is set up,
its fragments carry it), and not predictable from other flows'. Neighbor discovery, MLD
and ICMPv6 errors, which are no flow, carry 0. Received labels are ignored (RFC 8200 3: no
decision depends on them; a reply does not copy the request's).

### IPv6

Decision 0043; partial: no `udp6_connect`, no temporary addresses or optimistic DAD,
whole-group MLD joins only; the matrices list the rest. A stack has it when its protocols
do (`stack_protocols::ipv6`); `stack_limits::ipv6_addresses` (at least 1, at most 16)
sizes the address table; `ipv6_neighbors` (8) the neighbor cache; `ipv6_groups` (4) the
groups the application may join at once (`join_group6` refuses more and counts
`groups_full`; each address's solicited-node group has an entry of its own, so the
application cannot take them); `ipv6_routers` (2), `ipv6_prefixes` (4) and
`ipv6_destinations` (8) the default routers, on-link prefixes and destination cache (path
MTU and redirects); `ipv6_reassembly` (2, at least 1) the packets reassembled at once. Its
tables lead the stack's run (`detail/ipv6_tables.hpp`) and its code is reached only
through hooks, so a stack without it has neither (`netstack_udp_only` forbids the IPv6
symbols in the IPv4-only example). A `protocol_stack` with IPv6 takes an `ipv6_config`
too: `stable_secret`, RFC 7217 5's secret key, which the composition generates once from
the platform entropy source and keeps across restarts (it is not the per-boot
`stack_config::secret`; both have no default), and `reassembly`, a pool of leases of at
least 1548 bytes (RFC 8200 5: a node MUST take a 1500-octet packet after reassembly;
checked at construction), which IPv4 reassembly uses too.

Once a device is attached, the stack forms a link-local address from an RFC 7217
identifier (SipHash under a subkey of the stable secret over the prefix, the MAC and the
DAD counter: the same after a restart, not the EUI-64), checks it with DAD (RFC 4862 5.4:
`stack_config::ipv6_dad_transmits` solicitations, one by default, 0 for none, after a
random delay that the solicited-node group's report shares, each with an RFC 7527 nonce so
the link reflecting our own is not a duplicate; an advertisement, or another node's DAD,
makes it a duplicate, and the next identifier is tried a second later, three times at
most, RFC 7217 6), and solicits routers (three at most, one at least). Its groups are
reported again once it is usable (RFC 3810 5.2.13). Router advertisements set the hop
limit, the link MTU, ReachableTime and RetransTimer, the default routers and on-link
prefixes, and form an address for each autonomous /64 (SLAAC, with RFC 4862 5.5.3 (e)'s
two-hour rule; addresses, duplicates included, deprecate and expire with their lifetimes;
the connections on a removed address are aborted).

Neighbor discovery follows RFC 4861 7: resolution parks frames, by the rule that IPv4's
has too (when every place is taken, the newest of a neighbor replaces its oldest, and a
neighbor with more than one gives one up for another's; a fragmented datagram whose
fragments do not all fit is refused whole with `no_buffer_space`, counted in
`fragments_unqueued`), then three multicast solicitations, and a failure reports address
unreachable to each parked packet's sender; routers not known reachable take turns;
reachability runs reachable, stale, delay (5 s), probe (three unicast solicitations), and
TCP's forward progress confirms a neighbor (RFC 4861 7.3.1); the override flag guards a
known address; redirects from the current first hop apply, and go with the router that
sent them or the target NUD deletes. The stack defends its addresses, answers
solicitations and echo requests (to its addresses and to groups it is in), and reports its
groups with MLDv2 (RFC 3810: two unsolicited reports per change, current-state answers to
general, group and source-specific queries, queries without Router Alert dropped, MLDv1
compatibility for the Older Version Querier Present Timeout with RFC 2710's report
suppression, a change of mode cancelling pending reports). Packets from `::` or `::1`
reach no socket (RFC 4291 2.5.2, 2.5.3).

`add_ipv6_address`, `ipv6_addresses`, `ipv6_link_local`, `ipv6_source_for` (RFC 6724 for
one interface; no link-local source for a destination beyond the link, so a send there
before a global address exists throws `invalid_argument` (`address_unavailable`)),
`join_group6`/`leave_group6`, `ipv6_neighbors`, `ipv6_routers` and `ipv6_stats` are the
API. `set_ipv6_events` tells one taker when an address becomes usable, proves to be
another host's, or goes, and which name servers a router advertises (RFC 8106), which the
stack itself does not keep.

UDP: `udp6_bind` gives a dual-stack `udp6_socket` (`endpoint_type = io::ipv6_endpoint`):
IPv6 datagrams and IPv4 ones on its port, the IPv4 ones reported mapped, a mapped
destination sent over IPv4; the port is taken from both families. A queued IPv6 datagram
keeps its addresses in its lease's headroom and a slot its family in padding, so IPv4
sockets and queues are no larger. The checksum is mandatory (a zero one is dropped) and
computed in software even with offload. A datagram for no socket draws port unreachable;
ICMPv6 errors follow RFC 4443 2.4 (none to groups, errors or unspecified sources) under
the IPv4 errors' token bucket; a malformed extension chain draws a parameter problem.

TCP: `tcp6_listen` gives a dual-stack `tcp6_listener` (IPv4 clients seen mapped; the port
taken from both families) and `tcp6_connect` a `tcp6_stream` (to a mapped address over
IPv4); the stream is a `tcp_stream` with IPv6 endpoints. An IPv6 connection is an ordinary
slot flagged in padding, its addresses in the IPv6 tables beside the slots, found through
the same 4-tuple index as IPv4 connections (keyed by a hash of the IPv6 four-tuple; each
slot keeps its home bucket, so removal hashes neither family); its ISN and timestamp
offset hash the IPv6 four-tuple (RFC 6528); its MSS fits 60 bytes of headers. SYN cookies
work over IPv6 as over IPv4, the MAC over the IPv6 four-tuple.

ICMPv6 errors received (RFC 4443 3) about our packets go to the transport they quote:
Packet Too Big lowers the destination cache's path MTU estimate (RFC 8201: never below
1280, never raised by a report, tried again after ten minutes; for TCP only if it quotes
data in flight, RFC 5927), and the connections to that destination resize and resend;
port unreachable and an unrecognized next header end a TCP connection, the rest are soft;
a `udp6_socket` hears of them through `take_error()`. A router advertisement's new link
MTU reaches the connections too; a black hole an IPv6 connection suspects lowers its
destination's estimate to 1280, and R1 asks neighbor discovery to check the next hop (no
IPv4 state is touched). A UDP datagram over the path MTU (the link MTU to a group) goes in
fragments (RFC 8200 4.5), each identification a keyed hash of the destination and a
counter (RFC 7739), unless `set_dont_fragment` refuses it (`invalid_argument`,
`message_too_long`); an echo reply that does not fit goes in fragments too.

Reassembly (RFC 8200 4.5) takes `stack_limits::ipv6_reassembly` packets at once (2 by
default) into leases from `ipv6_config::reassembly`: fragments keyed by source,
destination and identification, any order, exact duplicates tolerated; an overlap discards
the packet (RFC 5722); a fragment that is not 8n bytes with M set, or reaches past 65535,
draws a parameter problem; a first fragment without the whole header chain draws code 3
(RFC 7112), any other fault of its chain the error the whole packet would draw; after 60 s
an incomplete packet goes, with time exceeded if its first fragment came; the oldest is
evicted when every slot is busy; neighbor discovery in fragments is ignored (RFC 6980).
DHCPv6 is the `dhcp6` library, attached through `net::dhcp6_host_adapter`.

## Known hazards

- **Window scaling without PAWS** (tcp README). Off the interface's subnet, a window
  above 65535 bytes needs timestamps. Scaling and timestamps are offered to every peer.
  A peer that declines timestamps gets at most 65535 bytes of window, however fast the
  program reads, which limits its throughput to about 64 KiB per round trip. In a
  build without timestamps (`VTR_TCP_TIMESTAMPS=0`, decision 0042), off-link peers are
  not offered scaling at all. On-link connections scale either way. Test:
  `netstack_ipv4_test` "off the local link, window scaling comes with timestamps".
- **ARP is unauthenticated.** Any host on the link can answer for an address and take
  its traffic, as with every IPv4 stack; the stack defends its own address (RFC 5227
  2.4) but cannot tell a forged reply for a neighbour from a real one.
- **A connect to an on-link address nobody has waits its whole timeout, as RFC 9293
  requires.** A failed address resolution (ARP or neighbor discovery) reaches TCP as a
  soft error, on which RFC 9293 MUST-56 forbids it to abort (RFC 4861 7.2.2 makes IPv6's
  failure an ICMPv6 address unreachable; IPv4's is treated alike): the SYN is retried, and
  the connect throws the soft error it heard, `host_unreachable`, after 183 s with the
  default `tcp::config`, for IPv4 and IPv6 alike. This is the standard's rule, not a
  fault; Linux aborts a connect at the first soft error in SYN-SENT, which RFC 5461 4.1
  records as a violation of RFC 1122 4.2.3.9. A program that wants its answer sooner gives
  a connect a deadline of its own. Tests: `netstack_test` "connecting to an address nobody
  has throws host_unreachable after its retries"; shown by
  `examples/netstack_trouble.cpp`.
- **Neighbor discovery is unauthenticated** (no SEND, RFC 3971), as ARP: a host on the
  link can answer for an address, advertise itself as a router, redirect, or answer every
  DAD solicitation so each identifier the host tries is a duplicate (after three retries
  it has none on that prefix until the address's valid lifetime ends).
- **Two IPv6 reassembly slots, the oldest evicted.** Any sender can keep both
  `ipv6_reassembly` slots busy with first fragments of distinct identifications and evict
  every legitimate reassembly before it completes (as IPv4's). More slots
  (`stack_limits::ipv6_reassembly`) raise the cost of the attack, not its possibility.
- **A full group table delays a join.** A group being left keeps its entry until its
  leave's reports are sent (a few seconds); a join that finds no other entry fails
  (`join_group6` counts `groups_full`; `join_group` returns false) and must be retried.
- **A peer that stops acknowledging holds its lent writes until retransmission gives
  up.** An owned write larger than a segment is lent, not copied: its buffer stays with
  the connection until acknowledged, so a peer that stops acknowledging (or vanishes)
  holds what its window took, at most the connection's send ranges, until the protocol
  above ends the connection (http's `write_timeout`: 30 to 40 s in
  `hello_web_events_twin`) or, for one without a write deadline, until TCP's
  retransmissions give up (342 s in `netstack_owned_test`). The stack has no per-connection
  user timeout (RFC 5482) to end it sooner. With a paged pool it costs pages for that time,
  not refusals of other connections; a fixed pool lends those buffers to no one else.
- **A read with no deadline waits for ever on a silent peer.** A connection on which
  nothing of ours is unacknowledged sends nothing, so a cable cut or a peer that vanishes
  is noticed only by keep-alive (`tcp_stream::set_keepalive`, two hours by default) or by
  a deadline of the program's (`examples/netstack_trouble.cpp`: still waiting after an
  hour).

## Not supported

More than one interface; forwarding; jumbo frames; TCP urgent data beyond inline
delivery; raw sockets; multicast routing beyond one host's IGMP membership; more
connections, listeners or UDP sockets than the composition's `stack_limits`.

## Verification

- `netstack_test` (85 cases), `netstack_levels_test` (20: which bytes `io::more`,
  `io::write` and `io::flush` hold), `netstack_full_card_test` (14: what a UDP socket and
  a ping say when the card refuses, what TCP keeps, and who waits for an IPv4 neighbor),
  `netstack_held_memory_test` (4: the buffers of 1,000 connections that do nothing, and
  how long a send buffer is held), `netstack_receive_test` (9: the receive contract, also
  with losses, the stream contract over it, what half a message holds, and what the
  stack's own ends leave there),
  `netstack_orphan_test` (2), `netstack_unpinged_test` (6), `netstack_ipv4_test`,
  `netstack_ipv6_test` (with their `_minimal_cubic` builds, the TCP features off),
  `netstack_tso_test`, `netstack_known_frame_test` (5, each frame held against what
  the stack then does with it), `netstack_receive_spread_test` (14: Microsoft's published
  hashes, any key and input against the plain way, and how even a drawn key is),
  `netstack_connect_from_test` (4: a connection's port by the core that opens it) and
  `netstack_steering_test`: simulated hosts on a shared segment (`simulation`'s
  `vtr/net/testing/sim_network.hpp`) and hosts driven from a raw peer, with loss,
  duplication, jitter and corruption; the stream and datagram contract suites; ARP, ICMP,
  IGMP, IPv6, reassembly, path MTU, address defense, the tables and connection chunks,
  buffers leased and refused, owned writes, send marks, per-core steering.
- The examples' outputs (`netstack_first_runs`, `netstack_sensor_runs`,
  `netstack_trouble_runs`, `netstack_example_runs`) and the footprint gates above.
- Fuzz targets: `netstack_input_fuzz`, `netstack_input6_fuzz`,
  `netstack_segmentation_fuzz`, `netstack_steering_fuzz`, `netstack_known_frame_fuzz`.
- Per-test evidence is in `tests/README.md`; the mutation specs are in
  `tests/mutations.json`. Two defensive mutations survive as expected: destruction of
  resource-empty IPv6 tables, and redundant clearing of an unselected TCP connection
  count.

## Benchmarks

2026-12-16, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), clang 20
optimized (linux-clang), under the measurement lock on a quiet machine (1-minute load
0.99 at the start, 1.65 at the end, no other work of this session's),
`tools/bench/collect.py --runs 5 netstack_bench`, fastest median of five:

| Benchmark | ns/op |
|---|---|
| TCP pure ACK input, 1 connection | 223.6 |
| TCP pure ACK input, 32 connections | 256.8 |
| poll, 1 idle connection | 4.5 |
| poll, 32 idle connections | 4.5 |
| ARP request for us, reply sent | 111.0 |
| TCP segment to no connection, RST sent | 225.0 |
| UDP 64-byte datagram out (IPv4, UDP checksum, transmit) | 139.5 |
| steer a TCP frame (4 cores) | 50.6 |
| software segmentation of a 64000-byte TCP frame (44 segments) | 6,206 |
| SYN to a full stack, SYN cookie sent | 419.1 |
| ACK with a forged SYN cookie, checked and reset | 234.8 |

The ACK input path covers the keyed index lookup, checksum and state machine, with TCP
timestamps, SACK and RACK; poll is the same for 1 or 32 idle connections (timer heap,
decision 0022 per-poll work).

To steer a TCP frame by a card's hash (`receive_spread`) takes 11.4 ns, and 17.8 ns by
`flow_steering`: the middle of three runs, 2026-12-31, AMD Ryzen 9 5950X, clang 20
(linux-clang), 1-minute load 1.25, `netstack_bench --cpu 6`.

A table of 1,000,000 connection slots (decision 0113 item 15), 2026-12-16, same machine
and build but not quiet (1-minute load 10.1 at the start and 10.2 at the end, other
builds running), `netstack_bench --filter "1,000,000"`, median of five; a full table
costs no more than an empty one (before the lists and bitmaps, 328,041,678 and
475,372,743 ns at the full table):

| Benchmark | ns/op |
|---|---|
| SYN at an empty table | 6,259.89 |
| SYN at a full table (the oldest half-open evicted; one SYN a run) | 2,539.00 |
| open, abandon and a SYN at an empty table | 8,878.03 |
| open, abandon and a SYN at a full table | 4,493.89 |

Under callgrind (`tools/perf/insn.py`) a pure ACK costs 1,506.1 instructions at 1
connection and at 32 (1,572.1 and 1,792.1 before the connection chunks).

The direct read path (a waiting TCP read takes in-order data into its own lease) took
bulk receive on the TAP composition from 220 to 251 MB/s (best of six) and the app's
median user CPU per 256 MiB from 0.62 to 0.50 s; lent owned writes took chargen on the
image from 62-142 to 283-410 MB/s (2026-12-07, i7-4810MQ, shared machine). Against the
kernel's sockets, the web app's table (`examples/web-app/README.md`, Performance,
2026-12-08): at 24 connections the kernel's stack served 186,130 requests a second and
this stack over TAP 190,003; a 64 MiB upload ran at 3471.3 MB/s and 482.7 MB/s.
