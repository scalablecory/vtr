# Changelog: netstack

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- Changed: who waits for more than came (`tcp_stream::wait(beyond)`) holds a page or
  two for a part of up to 4,076 bytes, where it held a receive buffer of 16 KiB.
  Usage guide unchanged: servers read as before until HTTP is converted.
- Added: `tcp_stream` and `tcp6_stream` are `io::receive_stream`s: `wait`, `data`,
  `consume` and `take` (decision 0297). A reader that waits so holds no buffer, and looks
  at the bytes in the stack's receive buffers.
  Usage guide unchanged: servers read as before until HTTP is converted.
- Changed: what was received stays for its reader when the stack ends a connection itself
  (`end_connections()`, an address that is lost, removed or has run out); then comes the
  peer's end, if it had come, else the failure. Before, the bytes were gone and a read
  could say a clean end.
  Usage guide unchanged: a read says the same for a connection without unread bytes.
- **Fixed: a closed TCP stream kept the buffers of `write_owned` until its peer had
  acknowledged them**, so a program that ended their pool after the close, as `web::serve`
  does when it returns, ended with a panic. A close gives them back at once.
  Usage guide unchanged: its programs lend no buffers.
- **Changed (decision 0297): a TCP connection holds receive memory only for bytes that
  nobody has read**, and not for its whole life. `stack_config::tcp_rx_buffer` is gone:
  the window begins at 64 KiB and follows the program's reading. Who wants a bound sets
  `stack_config::tcp.largest_window`. The receive pool's buffers may have any size, and
  `tcp_buffer_pools` takes the send buffer's size alone. Without memory the program ends
  where a byte comes that needs a buffer (decision 0295); no opening or SYN is refused for
  want of one.
- Changed: `stack_config::challenge_acks_per_window` stands before the ICMP limits, which
  matters to designated initializers that name both.

- Changed (decision 0297): a TCP connection holds a send buffer only while something that
  a write copied is unacknowledged, and not for its whole life: 16 KiB less for each
  connection that waits. The pools, their sizes and every call are as before. A send pool
  without memory ends the program at the write (decision 0295); it no longer refuses the
  connection.
- Fixed: a connection whose IPv6 address is gone ended at a write, a read or a
  `set_nodelay`, and another coroutine that waited on it was not woken.

- Changed: memory that runs out ends the program (decision 0295). `hold_datagrams` no
  longer looks whether its page source has room for others before it takes a block: a
  flood can fill all that a program asked for, so a machine has to have it. It is false
  for a closed socket alone.
  Usage guide unchanged: its programs do not call `hold_datagrams`.
- Added: `stack::has_room(frames)` and `udp_socket::room_to_send()`: whether the network card
  takes another frame, asked before a packet is made. `attach` has an optional last argument
  for it, `card_calls` (`transmitter.hpp`), which `attach_device` gives for an
  `io::bounded_packet_device`; a card without it counts as having room.
- Fixed: a UDP datagram of several fragments went out in part when the card, or the queue
  for a neighbor whose address isn't known yet, had room for some of them. It goes whole
  or is `no_buffer_space`, if the card can say so beforehand. When the frame pool runs
  empty in the middle, a part still goes, and the send is `no_buffer_space`.
- **Fixed: a UDP send whose frame the network card refused said that it was sent.** It is
  `no_buffer_space` now, at once, with the buffer given back, over IPv4 and IPv6, and so
  is a `ping`, which waited for an answer that could not come. A program that sends in a
  loop without looking at the answer loses the same datagrams as before; one that looks
  waits a moment and sends again. What a card that is broken gets is lost, as before, and
  called sent.
Usage guide unchanged: its programs send one datagram at a time.
- Fixed: IPv4 datagrams for a neighbor that never answers took every place in which one
  waits for an address (`stack_limits::arp_pending`), and what went to another neighbor
  was lost. The rule is IPv6's now: a neighbor's newest takes the place of its oldest, and
  the neighbor with the most gives way to another. Who sends to more neighbors at once
  than can be asked for hears `host_unreachable`, for both versions; it was called sent.
Usage guide unchanged: for the same reason.
- Fixed: a TCP connection behind a shut window, or an idle one with keep-alive, whose
  network card is broken for good never ended. Its probes count now as if they were lost
  on their way; those that a full card refuses still do not.
Usage guide unchanged: no call changed.
- Fixed: a write on a TCP stream whose token was requested before it began is `canceled`
  and sends nothing, as on every other stream. It was sent when the send buffer had room,
  so code that worked here lost its last words over io_uring and on Windows. What must go
  after a stop has a token of its own.
- Changed: a key of `receive_spread::draw_key` spreads consecutive ports evenly from
  whichever port they begin, and every second port too: of 128 connections no core of 2, 4
  or 8 gets more than one above the mean. Before, it did so from a multiple of 128 on.
  `even` answers no for a key without that.
Usage guide unchanged: only a composition of several stacks draws a key.
- Changed (decision 0293): a TCP write's tail that is shorter than a segment leaves with
  `io::write` at the end of the stack's turn, joined with the other writes of that turn,
  with `io::flush` before the write returns, and with `io::more` when more follows.
  `next_deadline()` is "now" while short writes wait. `tcp_stream::send_marks().sent`
  moves when the turn ends. A program that writes and then computes without an await sends
  after that: `io::flush` is for it. A `close()` with input unread sends what waits, what
  Nagle's algorithm keeps back too, before its reset, as far as the windows and the card
  take it at once.
- Added: `tcp_stream::changed()` and `tcp6_stream`'s, a wait until the stack has sent
  something of a connection, heard from its peer or ended it, and `marks::held`: unsent
  bytes that wait only for more to be written or for the turn's end. A log that follows its
  answers waits for each connection by itself.
Usage guide unchanged: only a log of answers on their way asks for it.
- `tcp_stream`, `tcp_listener`, `tcp6_stream` and `tcp6_listener` moved, unchanged, from
  `stack.hpp` into `tcp_sockets.hpp`, which `stack.hpp` includes.
Usage guide unchanged: the guide includes `stack.hpp`, which still gives them.
- Added: `stack::next_connect_from`: the next connection gets a local port for which a
  `receive_spread` names the core that opens it.
Usage guide unchanged: only a composition of several stacks calls it.
- Added: `net::receive_spread` (`receive_spread.hpp`), the rule by which a card with
  several queues spreads frames (Toeplitz's hash and a table), for `net::steer`, which now
  takes any such rule. Its `draw_key` draws a key that spreads consecutive ports evenly.
Usage guide unchanged: only a composition of several stacks calls them.
- Added: `stack::retry_output`, for who knows that a device which was full has room: TCP's
  blocked output goes at the next `poll()`, not after its pause.
Usage guide unchanged: only a composition that shares its card among stacks calls it.
- Added: `udp_socket::hold_datagrams` and `udp6_socket`'s: how many datagrams a socket
  holds while its program is busy, for a server that has one socket for all its clients.
  A new socket holds 8, as before; an HTTP/3 server lost the ninth of a burst, and clients
  whose first datagrams were lost three times gave up. Those past the eighth are copied
  into memory that is taken only while others have room too, however many sockets ask.
Usage guide unchanged: its sockets talk to one peer, for which 8 are enough.
- Added: `net::knows_frame` (`known_frame.hpp`): whether a stack has a connection, a
  listener or a socket for a frame, or would refuse it. A machine whose cores each have a
  stack at one address asks before a core refuses what another one has. Fuzzed by
  `netstack_known_frame_fuzz`.
- Added: `net::sorting_receive_loop` (`device.hpp`): a receive loop that asks for each
  frame whether the stack gets it. `steered_receive_loop` is written over it.
Usage guide unchanged: only a composition of several stacks calls them.
- Fixed: a `ping` without data copied nothing from a null address, which C++ leaves
  undefined.
- Changed: as many connections as the stack has (`stack_limits::connections`) wait at a
  listener to be accepted. It was 8, and a further client's SYN was dropped, so it waited
  a second or longer for its next try. A connection that its peer resets before anybody
  accepts it gives its slot and buffers back at once; `accept()` then waits for the next
  instead of ending with `connection_aborted`. That is still the answer to an `accept()`
  that was already woken for it.
- Changed: a refused buffer or slot chunk takes a place back in the same order as a full
  table. Before, nothing was, and while a flood's half-open connections held the memory,
  clients that had answered their cookies were dropped.
- Added to that order: at last the longest waiting client of the listener with the most
  waiting is reset, if more wait there than at the newcomer's own. A port whose program
  does not accept can't take the whole table from the other ports. `tcp_syn_evicted`
  counts these too.
Usage guide unchanged: no call changed, and the guide names no number of waiting clients.

- Added: `stack::tcp_connect(to, token, watch)`, `tcp_stream::write(lease, token, option,
  watch)` (and `tcp6_stream`'s), `tcp_stream_source::connect(to, token, watch)` and
  `tcp_stream::send_wait()` (`tcp_waits.hpp`: `tcp_wait`, `tcp_watch`), which tell what a
  connect or write waits on and until when (decision 0244 amendment A4).
Usage guide unchanged: the guide's programs show no waits; the forms without a watch are
as before.
- `udp_socket` and `udp6_socket` moved, unchanged, from `stack.hpp` into
  `udp_sockets.hpp`, which `stack.hpp` includes: a program that includes `stack.hpp` sees
  no change.
Usage guide unchanged: the guide includes `stack.hpp`, which still gives both sockets.

- Changed: an ICMP or ICMPv6 error quoting an echo request reaches the pings through the
  waiting awaiter's hooks (`detail::echo_hooks`, filled by `echo_code` in
  `src/stack_echo.cpp`), so `on_icmp_error` and `on_icmp6_error` of a composition that
  never pings link none of the ping's branches. `netstack_unpinged_test` shows its UDP
  sockets and TCP connections still hear their errors.
  Usage guide unchanged: no call or output a guide shows changed.

- Changed: `udp_socket::send_from` lives in `src/stack_udp.cpp` beside `send_to` and
  `send_as`; `src/stack_udp_from.cpp` is gone. A program that does not call it still
  links none of it.

- Added: `stack::end_connections`, which ends every connection, IPv6 ones too, with
  `connection_aborted`: for a machine whose cable was pulled out. A program that does not
  call it does not link it.
  Usage guide unchanged: `net::machine` (`net-config`) calls it for its programs.

- Added: `stack::look_at_link` and `stack::ask_routers_again`, for a machine that sees its
  cable: no address is checked and no router asked while it is out, and both begin again
  when it is in, with three router solicitations at most for each return, 4 s apart (RFC
  4861 6.3.7). What routers told before holds for a time that the caller gives; with none,
  it is forgotten at once, and the link-local address is checked anew. A program that does
  not call them does not link them.
  Usage guide unchanged: `net::machine` (`net-config`) calls it for its programs.

- Fixed: `tcp_connect` to an address with no next hop (beyond the subnet, no gateway or
  route) throws `connection_failure` (`network_unreachable`) at once, before a SYN, as a
  UDP send and a ping are refused.
- Fixed: a failed IPv4 address resolution is reported: each datagram that waited for it
  draws a host unreachable of the stack's own, delivered as a received one would be (a
  UDP socket's `take_error`, TCP's soft error, so a connect's or a write's timeout throws
  `host_unreachable` rather than `timed_out`), as IPv6's address unreachable already was.
  A ping ends with an ICMP or ICMPv6 error that quotes its request, or with the failed
  resolution of its address: `host_unreachable` (or `network_unreachable`) after the
  resolution's bound, 4 s by default, where it waited for its token. Frames parked while
  the failure is reported are left for their own resolution, in both families.
- Fixed: IPv4 reassembly keeps a discarded datagram's key (an overlap, or any other
  inconsistency) until its reassembly timeout, so its later fragments are dropped rather
  than starting a reassembly that could complete, as IPv6 does (RFC 5722; decision 0022).
  The slot holds no buffer meanwhile, and its end sends no time exceeded.
- Known hazards: "An IPv4 destination nobody can reach takes a connect's whole timeout"
  and "An IPv4 overlap frees its reassembly slot" are removed; "A connect to an on-link
  address nobody has waits its whole timeout, as RFC 9293 requires" states the standard's
  rule (MUST-56 keeps a connect retrying through a soft error), for IPv4 and IPv6 alike.
- Changed: an IPv4 connect whose address resolution failed ends at its timeout with the
  soft error it heard, `host_unreachable`, not `timed_out`, as an IPv6 connect does.
- Fixed: a destination unreachable received about a ping ends it (`host_unreachable`, or
  `network_unreachable` for a net unreachable or IPv6's no route).
- The example `netstack_trouble`'s lines change: "nobody has the address" and "cut, the
  laptop sending" show `host unreachable`, "an address beyond the cable" `network
  unreachable` after 0 s, and the ping, with a deadline of ten seconds, `host unreachable`
  after 4 s.

- Added: the usage guide, `USAGE.md`, and its examples `netstack_first` (a page served to
  a laptop on a simulated cable), `netstack_sensor` (two machines put together by hand,
  UDP only, over a lossy cable) and `netstack_trouble` (each failure a program meets,
  with its time), each with its output checked. The README takes the common shape: the
  opening shortened to a feature list, the protocol sections under "Limits and frames",
  Verification summarized and its evidence moved to `tests/README.md`, the review ids and
  dates of its sections dropped.
- Known hazards named:
  - An IPv4 destination nobody can reach takes a connect's whole timeout: a `tcp_connect`
    with no next hop, or whose address resolution fails, ends only in `timed_out` after
    183 s; the Errors section claimed `network_unreachable` for no route, which holds
    only for a stack without an address.
  - A read with no deadline waits for ever on a silent peer.
  - An IPv4 overlap frees its reassembly slot.

- Added: `tcp_stream::send_marks` (the bytes written, sent and acknowledged, as sequence
  marks) and `owner()` (and `tcp6_stream`'s), and `stack::swap_transmitter`, which puts
  a function in front of the device's transmit function and gives back the one it
  replaced (decision 0244 A1: an event log's request ends when the frame carrying its
  response's last byte is sent). All inline or unreferenced: a program that calls none
  links nothing of them. `wait_node`,
  `handle_id` and the stack's delays moved to `detail/stack_waits.hpp`, which `stack.hpp`
  includes.
  Usage guide unchanged: an event log's need, not a task the guide shows.

- Added: `stack::set_ipv6_events` (decision 0248), which tells one taker when an IPv6
  address becomes usable, proves to be another host's, or goes, and which name servers a
  router advertises and for how long (RFC 8106 5.1). A stack with IPv6 has two pointers
  more; one without it has nothing.
  Usage guide unchanged: a program meets it through `net::any_address6`.

- Added: `udp_socket::send_from`, `send_to` with an explicit IPv4 source: the interface's
  own address, or 0.0.0.0 to the limited broadcast (RFC 1122 3.2.1.3), for a DHCP client
  whose messages with ciaddr 0 leave from 0.0.0.0 whatever the interface holds (RFC 2131
  4.1); any other source is `invalid_argument`. `send_to` and `send_from` share one
  out-of-line body that takes the source, so a program that links both pays for it once.
  `udp_error`, `udp6_error`, `router_flags6` and `echo_reply` moved to
  `stack_reports.hpp`, which `stack.hpp` includes.
  Usage guide unchanged: no call it shows changes.

- Known hazard named: "A peer that stops acknowledging holds its lent writes until
  retransmission gives up" (the README's Known hazards), with its bounds.

- Fixed: `tcp_stream::write_owned` completed whenever a send range was free and kept the
  lease until its ACK, so a reader that stopped reading let one writer hold eight
  buffers, and an event stream's small flushes held a buffer each for a round trip (the
  hello-web twin's response pool ran out within six log lines and the stream ended). A
  lease of at most a segment is now copied into the send ring and dropped; a larger one
  waits until less than a segment waits unsent (`tcp::connection::owned_room`, decision
  0117 amendment A1). A download's rate is unchanged (`netstack_test`, 8 MiB in 153 ms
  of virtual time either way).

- Added: `stack::set_mac` and `stack::announce_ipv6`, for a device replaced by one with
  another hardware address. Addresses, connections and groups stay, and the neighbors are
  told. A program that calls neither is unchanged.

- Fixed: IPv4 connections stayed open when their address went (a DHCP lease ended by a NAK
  or by its time) or was replaced by another, and went on sending from it. `configure` ends
  them with `connection_aborted`: with resets to the peers when the address is replaced,
  without a frame when it went. `next_hop` gives no hop for unicast without an address.

- Changed: a TCP read completed by direct delivery also takes the bytes that reached the
  receive ring before it resumed, up to its lease's room, instead of leaving them to
  another read and window update. The read's completion is 113 bytes smaller in
  `hello_web` and `hello_minimal` on kvm-x86_64.

- Verify the optional source-bound byte-stream adapter over native TCP with shared
  release, cancellation, close and completed-data discard cases.

- Added: focused ordinary native TCP tests for late data after application close and
  shutdown_write's retained receive direction, using the shared Ethernet provider.

- Fixed: local TCP close and abort finish pending application operations independently
  of protocol drain, returning their leases. Direct-read bytes queued for completion
  survive local detach and slot release; completed write handoffs retain success.
  Close markers belong only to TCP operations, retaining UDP's original initialization.

- The ports of the UDP sockets and listeners in use are an index in the tables' run
  (`detail::port_index`, twice their count in buckets): an ephemeral port's search, a
  bind's or a listen's conflict check, a datagram's socket and a SYN's listener look a
  port up instead of scanning both tables, and closing a listener walks its waiting list
  and the half-open list instead of the connection table (decision 0113 item 15).
- A SYN cookie's returning ACK that finds no slot, no buffer or a full accept backlog is
  counted in `tcp_syn_dropped` (IPv4 and IPv6); it was dropped uncounted.
- `stack::bytes_at_limit<P>(limits, held)`: the tables' run and every connection chunk
  at the limit, each run as a page source holds it, for a composition's report of the
  memory its limits imply at worst (decision 0113 item 15, step (i4)).
- `tcp_buffer_pools<A = alloc::pages>` (`tcp_buffer_pools.hpp`): the receive and send
  `paged_buffer_pool`s a composition passes as `tcp_pools`, from two sizes or a
  `stack_config`; the web hosts, the web app's native compositions and twins, the
  multiqueue example and `sim_network` use it.
- Breaking (decision 0113 item 8): TCP buffers are leases. `protocol_stack` takes
  `tcp_pools` (a receive and a send `buffer_pool&`) where it took the `tcp_memory` span,
  and `stack::tcp_memory_needed` is removed. Each connection leases its two buffers when
  its slot is taken and returns them when it is freed, so with `paged_buffer_pool`s an
  idle stack holds none. A refused lease is exhaustion: the SYN is dropped
  (`tcp_syn_dropped`) or answered with a cookie, an open ends with `no_buffer_space`, and
  nothing is reclaimed or evicted for it. A stack without TCP passes `{}`.
- No work per SYN, open or packet linear in the connection limit (decision 0113 item 15,
  step (i3)): the 4-tuple index holds a tag beside each slot number (a probe reads a slot
  only on a match) and hashes with SipHash-1-3; the timer heap holds slot pointers; free
  slots and chunks are found through hierarchical bitmaps; a full table's reclaim and
  eviction, `refill_backlog` and the output retry take from intrusive lists; an open's
  ephemeral port is checked against the index; `connections_in_use()` is constant time.
- Changed: a TCP open's ephemeral port may be one another connection uses toward a
  different destination (RFC 6056 algorithm 3's intent), and a UDP bind's no longer
  avoids ports TCP connections use. Among stuck orphans with equal timeouts, the first to
  reach that count is reset first (was the longest closed; decision 0064 as amended).
- TCP connection slots in chunks (decision 0113 item 15): the run holds the chunk
  directory, a free-slot bitmap and the generations, and the slots (with an IPv6 stack's
  addresses for them) come from the page source in chunks of up to 32, taken when the held
  ones are full and given back at the next poll when wholly free, one kept as a spare. A
  refused chunk is a full table. Slot numbers and handles are 32-bit: up to 2^31 - 1
  connections and listeners and 2^32 - 2 UDP sockets, and no bound on routes (was 16,384,
  32,766, 65,534 and 65,535).
- Breaking (decision 0113 item 15): `sized_stack<L>` is replaced by
  `protocol_stack<P, A = alloc::pages>`. The limits are a constructor argument, checked at
  run time; `stack_protocols P` selects the protocols linked (`protocols_of(limits)`
  derives it from constant limits); the tables are one run of `stack::table_bytes<P>(limits)`
  bytes from the page source `A`, given back by the destructor. The constructor throws
  `invalid_argument` for limits the protocols cannot use and `out_of_space` when the run
  is refused. `tcp_memory_needed(limits, cfg)` moves to `stack`; `stack::limits()` reports
  the IPv6 counts too. IGMP stays outside `stack_protocols`: its code is linked by
  `join_group`, its state in the run when `groups` is nonzero.
- `probe_series` (`host_adapters.hpp`) and `stack::probing()`: two probers (a DHCP client
  and the link-local agent) share the stack's one RFC 5227 probe series, neither reading
  nor ending the other's; `link_local_host_adapter` probes through one and has
  `probe_taken()`.
- `link_local_host_adapter` (`host_adapters.hpp`): the IPv4 link-local agent's host
  (`linklocal::host`) on the stack, the claimed address configured with prefix length 0
  and no router (RFC 3927 2.6.2, 2.8). `attach_device<Edit>` (`device.hpp`) applies a
  rewrite to every frame sent; both `attach_device` forms share `detail::transmit_to`
  (decision 0112).

- IGMPv3 host (RFC 3376) in `src/stack_igmp.cpp`, replacing IGMPv2: State-Change Reports
  on join and leave with Robustness Variable retransmissions, delayed answers to general,
  group and group-and-source queries, and the IGMPv2 and IGMPv1 compatibility modes. Its
  code is linked by a call of `join_group` (hello_minimal's `.text` fell by 1232 bytes,
  as it joins nothing); until the first join IGMP is ignored. `stack::igmp_stats()`;
  `stack_stats::igmp_leaves` also counts IGMPv3 leave reports. `stack_config`,
  `stack_limits` and `ipv6_config` moved, unchanged, into `stack_config.hpp`, which
  `stack.hpp` includes.
- The simulated network the tests and twins share moved from `tests/` into the
  `simulation` component as `vtr/net/testing/sim_network.hpp` (it needs the executor and
  the simulator, which netstack does not depend on); its hosts are owned without
  `<memory>`.

- The UDP sockets throw (decision 0096, 13j E8 Datagrams): `udp_bind`, `udp_connect`,
  `udp6_bind` and the socket sources' `open()` return the socket and throw
  `state_conflict` (`address_in_use`), `out_of_space` (`no_space`, was
  `no_buffer_space`) or `invalid_argument` (`unsupported`); receive and send keep
  `io::is_datagram_outcome`'s values and throw `state_conflict` (`closed`) and
  `invalid_argument` (`message_too_long`, and IPv6's `address_unavailable` and
  `invalid_argument`). A connected UDP socket now reports its peer's port or protocol
  unreachable as `connection_refused` once, on its next receive or send. `net::legacy`
  gains `udp_socket`, `udp6_socket`, their sources and `udp_bind`, `udp6_bind`,
  `udp_connect` for callers not yet converted; `stack_stats` moved to
  `vtr/net/stack_stats.hpp` (included by `stack.hpp`). The datagram fixtures declare
  `throws_failures`, and `netstack_test`'s gives the contract's `icmp_error_is_value`
  case its `refused_pair()`.

- The TCP handles throw (decision 0096, 13j E8 Streams): `tcp_listen` and `tcp6_listen`
  return the listener and throw `state_conflict` (`address_in_use`), `out_of_space`
  (`no_space`, was `no_buffer_space`) or `invalid_argument` (`unsupported`); connect throws
  its failures (`connection_failure`, `invalid_argument`) and keeps `canceled` and
  `no_buffer_space` as values; accept's values are `io::is_accept_outcome`'s; read and the
  writes throw `connection_failure` and `state_conflict` (`closed`, also for a write after
  `shutdown_write()`, which was `invalid_argument`); a read into a full lease throws `invalid_argument` instead of waiting;
  `shutdown_write()` returns nothing and throws on a closed handle. `vtr/net/legacy.hpp`
  keeps the old form for callers not yet converted. `netstack_test`'s stream fixture
  declares `throws_failures`.

- `tcp_stream::abort()` and `tcp6_stream::abort()` (`io::abortable_stream`): the
  application's ABORT (RFC 9293 3.10.5), a reset whatever was read; the stream contract's
  abort cases in `netstack_test`. `tcp_stream`'s move assignment moved to
  `src/stack_streams.cpp`.

- `netstack_ipv6_test` runs the datagram contract over `udp6_socket`, one test case per
  contract case, between two IPv6 hosts (phase 13h A5).

- `stack_config::tcp_orphan_drain_limit` (decision 0065, review M4RR-1): a connection the
  application has closed that still has data or its FIN unacknowledged that long after
  the close is reset when a full table needs its slot, however its peer behaves (a slow
  reader acknowledging a few bytes at a time held the table indefinitely). Default
  `duration::max()`: none. One 8-byte configuration field; `conn_slot::opened` holds the
  close time once closed (no new field per connection). With SYN cookies on, a SYN on a
  full table now gets its cookie before any orphan is reset (M4RR-2: a spoofed SYN reset
  a real client's closed connection). A zero window whose probes the peer answers no
  longer makes a closed connection reclaimable (M4RR-3, RFC 9293 MUST-37); an unanswered
  probe does (`tcp::connection::probes_unanswered()`). Tests: `netstack_ipv4_test`
  "closed connections that slow readers drain are reset past the application's drain
  limit ...", "with SYN cookies, a SYN on a full table gets a cookie ...", "a closed
  connection held by a zero window whose peer answers the probes is not reset ...".
- A connection the application has closed whose peer stopped acknowledging (its data or
  FIN timed out at least once, or a zero window holds it) is reset when the table is full
  and its slot given to the new connection, with or without SYN cookies (decision 0064,
  review M4R-1; `stack_stats::tcp_orphans_reset`). Peers that vanished after the handshake
  held FIN-WAIT-1 entries for about five minutes and kept every new client out; a
  connection that has timed out no longer counts as draining. Cost: one 8-byte counter and
  272 bytes of code in `alloc_conn`'s full-table path (x86-64, clang 20 -O2) (netstack_ipv4_test "a closed
  connection whose peer stopped acknowledging is reset for a new one on a full table").
- `stack::ping` (RFC 1122 3.2.2.6, RFC 4443 4.1; review P9V6-19): echo requests over ICMP
  or ICMPv6 with the reply's source, identifier, sequence, data and round-trip time;
  `net::echo_reply`. Linked only by a composition that pings (`src/stack_echo.cpp`); the
  stack gains one pointer (the head of the waiting pings, 8 bytes).
- IPv6 flow labels (RFC 6437, RFC 8200 3): TCP, UDP and echo flows carry the keyed hash
  of their 5-tuple under a subkey of `stack_config::secret` (`ipv6_flow_label` shows it);
  received labels stay ignored. `finish_ipv6` and `send_ipv6_fragments` take the label.
- `net::tcp_stream_source` and `net::tcp6_stream_source` (`host_adapters.hpp`): TCP
  connections for a DNS resolver's retry of a truncated answer (`dns::stream_source`,
  RFC 7766); they pass the stream source contract (`dns_test`).
- `set_interface_mtu` lowers a live TCP connection's segments to the interface MTU even
  under 576 (`tcp::connection::set_link_mtu`, no 536 floor), and every new IPv4
  connection starts with it: with DHCP option 26 under 576 no segment exceeds the link
  (review P9A-7; netstack_ipv4_test "an interface MTU under 576 bounds a live
  connection's segments").
- `set_interface_mtu` takes values from 68 (was 576) to the device's MTU, so a DHCP
  option 26 under 576 is honoured (review P9A-7). `dhcp_host_adapter::bind` configures
  the address only when address, prefix or gateway change, or the address was lost: an
  unchanged renewal no longer flushes the ARP cache and announces again (review P9A-8).

- A UDP socket bound to port 0 without a peer (`udp_bind(0)`, `udp6_bind(0)`) takes a
  random ephemeral port (RFC 6056 algorithm 1) instead of algorithm 3's, whose offset is
  constant without a peer, so consecutive binds had consecutive ports (review P9A-1; RFC
  5452 10 for DNS queries). `udp_socket_source` passes the socket source contract.
- IPv6 fixes from the phase 9 review (`plan/reviews/2026-12-11-p9-ipv6.md`). Breaking: a
  `sized_stack` with IPv6 takes an `ipv6_config` (`stable_secret`, RFC 7217's key kept
  across restarts, and `reassembly`, a pool of leases of at least 1548 bytes, RFC 8200 5);
  `ipv6_reassembly` must be at least 1; new limits `ipv6_routers`, `ipv6_prefixes`,
  `ipv6_destinations`. The application's group joins are capped at `ipv6_groups` and a
  join that finds no entry fails (`groups_full`); a duplicate stable address tries the
  next identifier (RFC 7217 6) and DAD carries an RFC 7527 nonce (`dad_looped_back`);
  duplicates expire with their valid lifetime; connections on a removed address are
  aborted; a fragmented datagram that does not fit the resolution queue is refused whole
  (`fragments_unqueued`); first-fragment chain errors draw their own code and pointer;
  packets from `::` and `::1` reach no socket (`bad_source`); no link-local source beyond
  the link; MLDv1 report suppression; redirects go with their router or target; TCP's
  progress confirms reachability, its R1 and black-hole advice for IPv6 connections go to
  IPv6 (the IPv4 address conflict no longer resets them); a closed IPv6 connection no
  longer swallows segments for its 4-tuple; every prefix of an advertisement is taken.
  Known hazards added (README): neighbor discovery is unauthenticated;
  two IPv6 reassembly slots, the oldest evicted; a full group table delays a join.
- Phase 9 rules review fixes (`plan/reviews/2026-12-11-p9-rules.md`): SYN cookies are
  keyed by their own subkey of the secret, not the ISN key (P9R-17); `syn_cookies`,
  `ipv6_dad_transmits`, `flow_share` and `flow_shares` moved into the padding before
  `stack_config::neighbors`, so the configuration is no larger for them (P9R-6); the IPv4
  and IPv6 cases also run in a build without timestamps, SACK, ECN or RACK and with CUBIC
  (`netstack_ipv4_test_minimal_cubic`, `netstack_ipv6_test_minimal_cubic`; P9R-11); the
  M1 images' footprint gates forbid every IPv6 symbol (`VTR_NETSTACK_IPV6_SYMBOLS`,
  P9R-12); benchmarks for flow steering, software segmentation and SYN cookies (P9R-14).
- Review fixes (2026-12-11, `plan/reviews/2026-12-11-p9-devices.md`): the steering
  classifier walks every IPv6 extension header the stack would (P9D-3); a datagram for an
  ephemeral port of another core's share draws no port unreachable (P9D-4); a
  `flow_share` past `flow_shares` is refused, and so is a `steered_receive_loop` whose
  steering disagrees with its stack's share (P9D-7); `stack::flow_share()` and
  `flow_shares()`; a test of the reference segmenter's CWR, FIN and PSH placement
  (P9D-10).
- Flow steering for per-core stacks sharing one address: `vtr/net/steering.hpp`
  (`flow_steering`, `steer`, `flow_owner`, `fragment_owner`), `steered_receive_loop` and
  `steering_stats` in `device.hpp`, `stack_config::flow_share` and `flow_shares` (the
  ephemeral ports of one share). Fuzz target `netstack_steering_fuzz`.
- TCP segmentation offload over IPv4 and IPv6: `stack::use_segmentation(large_pool)`,
  `stats().tso_frames`; `transmit_fn` takes a segment size, and `attach_device` passes it
  to an `io::segmenting_packet_device`. `vtr/net/segmentation.hpp`: `segment_tcp_frame`,
  `complete_checksum`, `partial_checksum_ok`; fuzz target `netstack_segmentation_fuzz`.
- IPv6 core (decision 0043; partial): `stack_limits::ipv6_addresses`, `ipv6_neighbors`,
  `ipv6_groups`; a link-local address from an RFC 7217 identifier with DAD, router
  discovery and SLAAC, neighbor discovery with unreachability detection, redirects, MLDv2
  reports, ICMPv6 echo, source selection, `ipv6_stats`. A stack without IPv6 limits links
  none of it (`netstack_udp_only`, `netstack_ipv6_linked`). The test harness takes the
  stack's limits (`basic_sim_host<L>`, `basic_sim_network<Timers, L>`).
- UDP over IPv6: `stack::udp6_bind` and the dual-stack `udp6_socket` (IPv4 peers mapped);
  ICMPv6 port unreachable and parameter problem, rate limited with the IPv4 errors.
- TCP over IPv6: `stack::tcp6_listen` (dual-stack `tcp6_listener`), `stack::tcp6_connect`
  and `tcp6_stream`; resets for segments with no connection; SYN cookies (the MAC over the
  IPv6 four-tuple); IPv6 connections in the 4-tuple index (slots keep their home bucket).
- IPv6 compliance rows (RFC 8200, 4443, 4861, 4862): `stack_config::ipv6_dad_transmits`,
  `stack::ipv6_nd_times`, `v6::stats::address_unreachable`; the resolution queue holds a
  frame per neighbor entry; solicited-node reports wait DAD's random delay.
- MLDv2 (RFC 3810 rows): queries need Router Alert; group and source-specific queries get
  current-state answers (MODE_IS_EXCLUDE, IS_IN of the queried sources); MLDv1 mode lasts
  the Older Version Querier Present Timeout and a mode change cancels pending reports; a
  rejoin during a leave's repeats reuses its entry; reports batch any number of groups.
- ICMPv6 errors received: Packet Too Big and IPv6 path MTU discovery (RFC 8201, ageing,
  RFC 5927 validation for TCP), hard and soft errors to TCP, `udp6_socket::take_error`
  (`udp6_error`), `stack::ipv6_path_mtu`.
- IPv6 output fragmentation for UDP and echo replies; `udp6_socket::set_dont_fragment`.
- IPv6 reassembly (`stack_limits::ipv6_reassembly`, default 2): RFC 8200 4.5 errors, RFC
  5722 overlaps, RFC 7112 header chain, RFC 6980; `ip::v6::param::incomplete_chain`.
- For DHCPv6: `stack::set_ipv6_address` (an address with lifetimes, added tentative or
  renewed), `remove_ipv6_address`, `find_ipv6_address`, the router advertisements' M and O
  flags (`ipv6_router_flags`, `set_router_flags_hook`); `dhcp6_host_adapter` and
  `report_router_flags` in `host_adapters.hpp`.
- `netstack_input6_fuzz`: the IPv6 input path fuzzed through a whole stack.
- `udp_socket_source` and `udp6_socket_source` in `host_adapters.hpp`: a fresh socket on an
  ephemeral port per call, for the `dns` resolver (one port per query, RFC 5452).
- `stack::ipv6_on_link`; `interface_ipv6_addresses` and `interface_on_link6` in
  `host_adapters.hpp`, for the dual-stack mDNS responder.
- Fix: a neighbor solicitation from a source outside our on-link prefixes was answered
  through next-hop selection, which found no route and dropped the advertisement; it now
  goes to the link-layer address the solicitation gave (RFC 4861 7.2.4).
- Static routes (`set_routes`, `static_routes`, `next_hop`; `stack_limits::routes`, 4 by
  default; `routes_dropped`) and the interface MTU (`set_interface_mtu`,
  `interface_mtu`), which `dhcp_host_adapter` applies from DHCP options 121 and 26. The
  MSS offered now fits the interface MTU.
- IPv4 output fragmentation: a UDP datagram larger than the path MTU (up to 65507 bytes)
  and an echo reply that does not fit go in fragments with DF clear (the echo reply was
  truncated); `udp_socket::set_dont_fragment(true)` keeps the old refusal. New counters
  `datagrams_fragmented`, `fragments_sent`, `fragmentation_failures`. A device MTU above
  1500 is clamped to what a frame holds.
- `stack::udp_connect(peer, port)` and `udp_socket::remote_endpoint()`: UDP datagrams and
  ICMP errors go to the socket connected to their peer, else to the port's unconnected
  one. `udp_bind(0)` with no ephemeral port free fails with `address_in_use` instead of
  binding port 0.
- SYN cookies (RFC 4987 3.6): `stack_config::syn_cookies`, on by default, answers a SYN
  that finds no free slot without state instead of evicting a half-open connection;
  `stats().tcp_syn_cookies_sent` and `tcp_syn_cookies_accepted`.
- TCP ECN (RFC 3168): a received segment's IP ECN field goes to the connection, and a
  sent one's comes from it (the configured DSCP kept). SACK needs nothing of the stack.
- TCP timestamps (decision 0042): offered to every peer with window scaling; off-link, a
  window above 64 KiB only once they are negotiated. The clock offset is the other half
  of the keyed ISN hash.
- `tcp_stream::write_gather` (`io::gather_write_stream`): a gather table's ranges copied
  into the send ring in order, as far as it has room.

## 0.4.0 (2026-12-09, milestone M2)

- Preview: meets the [M2 definition](../../../plan/milestones.md#m2-definition); the M1c definition still holds.
- Known hazards (README): window scaling without PAWS; ARP is unauthenticated.

- Pay-for-use per protocol: TCP, reassembly and IGMP are reached through `stack::protocol_hooks`, chosen by `sized_stack<L>` from its limits, so a composition without connection, reassembly or group slots links none of their code (footprint gate `netstack_udp_only`). `stack_limits::groups` (default 4, was a fixed 4). Without TCP, a segment draws ICMP protocol unreachable.
- Write options on `tcp_stream` (decision 0027): `flush` pushes what Nagle holds; `flush_and_shutdown_write` sends the data and the FIN in one segment. A write after a shutdown fails with `invalid_argument` (was `closed`).
- `tcp_stream`, `tcp_listener` and `udp_socket` declare `endpoint_type` (decision 0026); `udp_socket::receive_from` completes with `datagram_info<>`.

## 0.3.0 (2026-12-08, milestone M1c)

- Preview: meets the [M1c definition](../../../plan/milestones.md#m1c-definition) (M1, hardened).

- Fix: `receive_loop` spun on a closed device (VirtIO after a reset) and retried a failing one without suspending. It ends on `closed`, backs off 1 ms doubling to 1 s after other device errors (stat `device_errors`, reset by the next frame), and 1 ms doubling to 64 ms while its receive pool is empty.
- Fix: a closed connection held open by a peer's zero window no longer counts as draining, so SYN eviction of half-open connections stays on while one exists.

- UDP multicast defaults to IP TTL 1 (RFC 1112 6.1), not 255; a socket that needs more (the mDNS responder: 255) sets it. A `stack_config::ttl` of 0 is refused (RFC 1122 3.2.1.7).

- No timer scan per received frame: deadlines lower the stack's next deadline where they are set (TCP timers, blocked output, the neighbor cache's O(1) bound), and the full recompute runs when timers are serviced and on rare configuration events.

- TCP window scaling is negotiated only with on-link peers until timestamps and PAWS exist (decision 0022, known hazard). Off-link connections have a window of at most 65535 bytes.

- `udp_socket::set_ttl` and `tcp_stream::set_ttl`: a per-socket IP TTL overriding `stack_config::ttl` (and the multicast default); 0 restores the defaults. Stored in existing padding.

- Breaking: the table sizes are the composition's. Construct a `sized_stack<stack_limits{...}>`, which holds the tables; `stack` is its base, and code that uses a stack keeps taking `stack&`. Before, every stack had 32 connections, 8 listeners, 16 UDP sockets, 16 ARP-parked frames, 4 reassembly slots and 8 path MTU entries, as namespace constants with 8-bit slot numbers. Now there can be up to 16384 connections, and a zero leaves a table out. `tcp_memory_needed` moves to `sized_stack` (or `stack::tcp_memory_needed(connections, rx, tx)`); `stack::limits()` reports the sizes.
- IPv4 path MTU discovery (RFC 1191), pulled forward from phase 9: DF on everything sent used to make any path under 1500 bytes a black hole. A validated "fragmentation needed" lowers a per-destination estimate (eight kept, aged after 10 minutes; floor 576) that TCP connections follow at once and UDP sends are checked against (`udp_error::mtu`); TCP black-hole detection lowers it when no ICMP comes. `stack::path_mtu(dst)`; stats `path_mtu_lowered`, `path_mtu_black_holes`, `path_mtu_clamped`, `path_mtu_expired`.
- Fix: closing a listener left its half-open connections (and completed ones a full backlog had not taken) owned by no one, never reclaimed once they completed. They are now reset with the backlog.
- Fix: an ICMP echo request larger than one frame (reassembled) got no reply; the reply is now truncated to one frame (RFC 1122 3.2.2.6).
- Fix: a TCP writer woken for send room could find it taken by a write made before it resumed, and reported `canceled`. The stack now writes for the waiting writer when room appears.
- Fix: TCP output took a segment from the connection before it had a frame, and a frame the device refused was dropped: either way the segment waited for the retransmission timer and cwnd collapsed. The frame is now taken first; a refused segment goes back to its connection (`tcp::connection::not_sent`); while output is blocked no connection takes segments until a 1 ms retry (local backpressure). Stats `tcp_output_blocked`, `tcp_segments_refused`.

## 0.2.0 (2026-12-07, milestone M1b)

- Preview: meets the M1b release criteria ([milestones](../../../plan/milestones.md#m1b-definition)): standalone build, tests on GCC, Clang and ASan, example, benchmark, README, footprint gate, fuzz target.
- Address conflict defense (RFC 5227), keyed connection index, timer heap, draining connections reclaimed.
- Received data skips the TCP receive ring when a reader waits; `write_owned` sends leases without the send-ring copy.
- Counters for every layer; fixes for two neighbor-cache leaks.
- RFC 9293, 1122, 2236 compliance; fuzz target over stack input.

## 0.1.0 (2026-12-06, milestone M1)

- First version, on the M1 path.
