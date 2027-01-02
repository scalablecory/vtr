# netstack tests

The evidence behind the Verification summary in `../README.md`. The mutations are in
`mutations.json` (`tools/mutate.py --spec libraries/net/netstack/tests/mutations.json`).

## netstack_test

`tests/netstack_test.cpp` runs two or three simulated hosts on a shared segment
(`simulation`'s `vtr/net/testing/sim_network.hpp`): the stream and datagram contract
suites (also over loss, duplication, jitter and corruption), the write levels' contract
whole, ARP and ICMP, hostile random
frames, zero windows, refused and timed-out connects, slot recycling, keyed ISNs and ports
(an open skipping only a four-tuple a connection holds, the port shared with other
destinations). Its fixture is `tests/netstack_test.hpp`. Over the lossy link the stream
contract runs without its abort cases: nothing acknowledges an RST, so a lost one leaves
the reader waiting for good (the IPv6 run's minimal-CUBIC build lost one once owned writes
were paced). `tests/netstack_owned_test.cpp` (decision 0117 amendment A1): a reader that
stops reading with 2 KiB owned writes queued holds five writes (four the window took and
acknowledged, one unsent) and at most two buffers; 200-byte writes are copied, at most the
waiting write's buffer out; a peer that stops acknowledging holds 6 buffers for 342 s of
virtual time (twelve retransmissions), then every lease comes back; an 8 MiB download of
16 KiB owned writes over a 1 ms link takes 153 ms of virtual time (54.8 MB/s), as before
the admission changed. Send marks (`tests/netstack_watch_test.cpp`) show a write sent with
it, its acknowledgment a round trip later, the sent mark behind the written one past the
window, and none once closed; a function put in front by `swap_transmitter` sees each
frame after its segment moved the sent mark, and is given back when taken out. A wait for
a connection's changes (`tests/netstack_changed_test.cpp`) ends as the turn sends, also
when a flush took the bytes along before, when the peer acknowledges or resets, and with
`false` at a local close, an abort or a cancellation. It outlasts its stream's move, may
be destroyed while it waits or once it is woken, hears nothing of the connection that gets
its slot, and a second one panics. Local close and abort end pending empty reads and
blocked writes while the peer stays open; queued direct-read delivery survives
cancellation and local detach. A read woken by direct delivery also takes the ring's
bytes, up to its lease's room. Close markers are stored only in TCP reads and writes; UDP
and other shared waiters retain their original initialization.

## netstack_levels_test

`tests/netstack_levels_test.cpp` (20 cases): the short writes of one turn leave in one
segment as it ends; a flush leaves before it returns, with what the turn held; a lone
write outside a poll makes the next poll due and leaves in it, the clock unmoved, and
before that poll's timers; 150 answers of one batch of wakeups leave 64 at a time; bytes
given with `io::more` wait without a timer until a write, a flush, an end, a shutdown or a
close; an abort drops them; a promised tail doesn't keep out the owned write after it; a
flush taken in part leaves with its turn. A card that refuses in the middle of a turn gets
all of it later, and a connection aborted then leaves both lists. What waits goes before
the reset of a close with input unread, in order or behind a gap, also what Nagle's
algorithm kept back, and so does `io::accept_loop`'s refusal; an abort sends the reset
alone. At a card that refuses, such a close sends nothing and the connection is gone, and
what waits there isn't said to wait for the turn (`marks::held`). The part that an ending
write with `io::more` took doesn't wait. Streams of short writes, with send buffers of 2
to 16 KiB, are as fast as with `io::flush` where nothing is held, and take at most half as
long again elsewhere.

## netstack_held_memory_test

`tests/netstack_held_memory_test.cpp` (4 cases) counts the bytes that 1,000 connections of
a server hold in its two pools while they do nothing: established, a second after each
sent a small answer, and half-open. The send buffer of one connection comes with its first
copied byte, not for an empty write or a lent one, and is back once all is acknowledged,
the peer resets, or the program aborts or closes; a writer that waits for room goes on,
over one send buffer.

## netstack_full_card_test

`tests/netstack_full_card_test.cpp` (14 cases): with a card that refuses, a datagram over
IPv4 and IPv6, to one, to all and to a group, is `no_buffer_space` with its buffer given
back, and arrives once the card has a place; a ping ends at once. A datagram in fragments
goes whole or none of it does, also to an IPv4 neighbor whose address isn't known yet, and
what can't ask for that address is `host_unreachable`; a neighbor that never answers
leaves room to wait for another's, for datagrams and for a connect. A socket says whether
there is room, also when it is closed; what a broken card gets is lost, and not refused.
TCP keeps what a full or a broken card did not take, and sends it within the pause between
two tries; forty connects to a machine that never answers delay no other connection, and
behind a shut window a connection ends when its card is broken, and not when it is full
for as long.

## netstack_receive_test

`tests/netstack_receive_test.cpp` (9 cases): `tcp_stream` under `io::receive_stream`'s
suite, with windows of 8 KiB, 64 KiB and up to 1 MiB, and over a link that loses, doubles
and reorders segments; the stream suite over `io::read_by_lease`; what was received when
the stack ends the connection itself; a search (60 seeds) for a wait that nothing ends,
and the one way to it over a full card; that half a message holds no receive buffer; that
consuming tells the sender at once; and the panic of one who consumes too much.
`tests/receive_fixture.hpp` makes the suite's fixture of two hosts, which
`netstack_ipv6_test` uses for `tcp6_stream`.

## netstack_orphan_test

`tests/netstack_orphan_test.cpp` (2 cases): the native application's close reports
late-data loss to its peer; `shutdown_write` retains reads. `tests/ipv4_test.hpp` provides
accept and connect over the simulated Ethernet network.

## netstack_unpinged_test

`tests/netstack_unpinged_test.cpp` (3 cases, IPv4) and `tests/netstack_unpinged6_test.cpp`
(3, IPv6), a program that never pings: an ICMP or ICMPv6 port unreachable reaches the UDP
socket whose datagram it quotes and ends a TCP connect as refused, and an error quoting an
echo request is counted as ignored. `netstack_unpinged_linked` checks that it links none
of the ping's symbols (`stack::send_echo`, `stack::ping_awaiter::`, `echo_code::`), which
`netstack_echo_linked` requires in `netstack_ipv4_test`.

## The examples

`netstack_first_runs`, `netstack_sensor_runs` and `netstack_trouble_runs` compare what
the guide's examples print with their `.out` files; `netstack_example_runs` runs the
frame-level example that `netstack_udp_only` gates, whose exit status checks an ARP
reply, an echo reply, protocol unreachable for a TCP segment and a dropped fragment.

## Mutations

Two defensive mutations survive as expected: destruction of resource-empty IPv6 tables,
and redundant clearing of an unselected TCP connection count. TCP layout is independently
gated and IPv6 connection addresses live in TCP chunks; a separate mutation proves the
no-TCP allocation budget stays independent of the caller's connection count.

## netstack_ipv4_test

`tests/ipv4_test_*.cpp` (`tests/ipv4_test.hpp` maps its sections to files) drives one host
from a raw peer: reassembly in reverse order, overlap rejection (the rest of an overlapped
datagram dropped until the timeout, then its identification free again), timeouts with
ICMP time exceeded, slot eviction, a failed address resolution reported as host
unreachable to a waiting ping, a UDP socket and a connect's timeout, a host unreachable
received ending only the ping it quotes, connections that wait to be accepted (as many
as the stack has, in order, unharmed by a SYN flood, gone when their peer resets them or
the listener closes), the listener contract (`tests/netstack_listener_test.cpp`:
`vtr/io/testing/listener_contract.hpp`), fragments without reassembly, option handling,
port unreachable delivered to the sender's socket, the ICMP token bucket, forged ICMP
errors outside the TCP window, path MTU discovery through a simulated router
(fragmentation needed with and without the next-hop MTU, a black hole, forged errors, UDP,
ageing back up), IGMP timers, suppression and Leave, address defense, and two probe series
on one stack (`probe_series`: neither reads nor ends the other's), and what a UDP socket
holds (as many as asked for, in order, over several blocks and with reads between; one
that is larger than a block; two blocks and no more while the reader is just
behind; all given back when they are read or the socket is closed).
`tests/netstack_tables_test.cpp` covers the tables (decision 0113 item 15): one run from
the page source, given back at destruction; a refused run thrown as `out_of_space`; each
limit refused past its bound with `invalid_argument` before a run is taken, and taken at
it; a run too large to count saturating; `limits()` as built; `bytes_at_limit` equal to
the runs a full table took (70 connections: the run and three chunks; 5: one chunk of
five), each as a rounding page source holds it, an IPv6 stack's addresses in each slot,
the run alone without TCP. The connection slots in chunks: through the stack, an idle
stack holding no chunk, the 33rd connection taking a second chunk, a burst's free chunks
given back at the next poll and not inside a release, one kept as a spare that serves the
next connection; a refused chunk answered as a full table (a cookie, a dropped SYN, an
eviction from a full chunk, `no_buffer_space` for an open); a stale handle (presented
through the tests' `net::testing::stack_access`) resolving to nothing once its slot is
taken again or its chunk has gone back; every table of an IPv4 and an IPv6 stack with
every count nonzero, and every slot of two chunks, inside its run (a page source that puts
guard bytes around each run finds them untouched). Through `slot_chunks` alone: the lowest
free slot, a chunk only when the held ones are full, no slot past the limit (a last chunk
partly past it, a chunk under 32 slots), a refused chunk while free slots of held chunks
are still served, trim keeping the lowest free chunk, generations that outlive a chunk
given back, the extra bytes after a chunk's slots, and a table of 157 chunks taken,
counted, trimmed and refilled through its bitmaps' summary levels. `bit_tree` alone, at
sizes from 1 to 300,001 bits: the lowest and next clear bit, the padding past the size
never returned, and a tree made full that finds a cleared bit. `port_index` alone: six
entries of eight ports in 16 buckets inserted and removed in a seeded random order, each
port's entries (a socket and a listener sharing slot numbers) found and no other, 32,000
lookups against a model, the buckets empty at the end. Through the stack
(`ipv4_test_tcp.cpp`, `netstack_test.cpp`): an open skipping the ports a UDP socket and a
listener hold and taking them once they close, UDP and TCP binding the same port, and
closing one of two listeners resetting its own interleaved half-open connections and not
the other's, a SYN to its port then reset; a connected UDP socket taking its peer's
datagrams whichever of it and the port's unconnected socket was bound first.
`tests/netstack_buffers_test.cpp` covers the connections' buffers (decision 0113 item 8)
over paged pools: a receive buffer leased per connection and returned when its slot is
freed, an idle stack holding none; and a stack whose pools are missing or too
small refused at construction.

`tests/netstack_room_test.cpp` and `tests/netstack_ipv6_room_test.cpp` cover who gives way
when the table is full (decision 0064): a port whose program does not
accept fills the table, and another port still serves its clients, the longest waiting one
reset for each; a port takes a place only where more clients wait than at itself; and an
open takes one from the port with the most.

`tests/netstack_readdress_test.cpp` gives the host another hardware address. With its IPv4
address: announced twice, the frame that waited for a resolution sent from the new one,
the connection going on, the groups reported again. And it takes the address away: a read
that waits fails with `connection_aborted`, no frame leaves (with a default route still
set), and what waited is dropped. An address replaced by another resets its connections
first; the same one with another gateway keeps them.

## netstack_ipv6_test

`tests/ipv6_test_*.cpp` (`tests/ipv6_test.hpp` maps its sections to files) drives an
IPv6 host from a raw peer:

- DAD and its failures, the defence, router solicitation, stable identifiers.
- Resolution with a parked reply, its failure, the stale, delay and probe states, the
  override flag.
- Another hardware address (`tests/netstack_ipv6_readdress_test.cpp`): one
  advertisement with Override for each usable address, none for a tentative one, the frame that waited sent
  from the new address, the groups reported again.
- A cable that goes out and comes back (`tests/netstack_ask_routers_test.cpp`): no check
  and no question while it is out; how often and how soon routers are asked; what a router
  repeats stays and what it does not goes; another link, with the addresses checked anew,
  one that was taken on the last link too.
- SLAAC and the prefixes it refuses, lifetimes and the two-hour rule, router removal,
  redirects.
- `set_ipv6_events`: told when an address may be used, is another host's, is removed or
  runs out, not while it is tentative; one taker at a time, none after it ends; a
  router's name servers with their lifetime, 0 included.
- MLD joins, leaves and queries; acceptance rules; a stack without IPv6 ignoring it.
- UDP: the datagram contract between two IPv6 hosts (`udp6_socket` through an adapter
  whose `local_endpoint()` names the link-local address in place of the unspecified
  one), delivery both ways, mapped IPv4, slot reuse across families, bad datagrams, port
  unreachable and the error rate limit, the multicast hop limit, and refusals.
- TCP: the stream contract between two IPv6 hosts (also over loss, duplication and
  jitter), endpoints (each connection's own, with two peers), IPv4 clients of a dual-stack
  listener, connecting to a mapped address, early refusals and resets, and an open
  skipping only a port whose IPv6 four-tuple a connection holds (the port shared with
  another destination port).
