# mdns

Status: preview (0.4.0). Decisions 0021, 0022.

- `vtr/mdns/dns.hpp`: DNS message codec (RFC 1035) shared with the later `dns` library:
  header, names with bounded compression (backward pointers only, 64 hops, 255 bytes),
  questions, records, a bounds-checked writer.
- `vtr/mdns/responder.hpp`: `mdns::responder<Socket, Timers>`, an RFC 6762 responder for one
  host name's A record, generic over any `io::datagram_socket` bound to 5353 and joined to
  224.0.0.251. It runs over native UDP and over an io_uring UDP socket alike.

Behaviour: waits for an address; after a random 0-250 ms delay (keyed generator, `seed` has
no default) probes three times at 250 ms (first probe QU); a lost simultaneous-probe
tie-break (A rdata) waits 1 s and probes again; a response defending the name while we
probe renames to `name-2`, `name-3`, ... (1 s apart, within RFC 6762 8.1's limit); a
conflicting response after probing sends the same name back to probing (section 9);
goodbyes (TTL 0) are ignored as claims. Two announcements a second apart; answers
multicast queries with cache-flush records rate-limited to once per second (probes are
answered at once), QU questions by unicast (by multicast when the record was not
multicast within a quarter of its TTL, section 5.4), and legacy unicast queries (source port not
5353) with the question echoed and TTL 10. Queries for other types of our name (AAAA, TXT,
...) get an NSEC record listing only A; A answers carry it as additional data (section
6.1). Known-answer suppression applies when the querier's TTL is at least half of ours.
Everything is sent with IP TTL 255 (section 11) when the socket has `set_ttl` (the native
stack and io_uring sockets do).
Goodbye packets for the announced record on stop, rename and loss of the address (10.1);
a new address is announced with the cache-flush bit instead (8.4). Messages with a nonzero
OPCODE or RCODE, responses from ports other than 5353, unicast responses not answering
our QU probe of the last 2 s, and (with `config::on_link`) unicast messages from off the
subnet are ignored. A truncated query's answer waits 400-500 ms for its known-answer
continuation (7.2), a multi-question query's 20-120 ms (6.3); our record seen with under
half its TTL is announced again (6.6). Requirement-level status:
`research/protocols/compliance/rfc6762.md` and `rfc1035.md`.
`link_changed(true)` from the composition probes and announces the name again (section 13).
The address is read every `config::address_poll` (1 s); a composition that calls
`address_changed()` whenever it may have changed sets it to zero, and an idle responder
then takes no timer wakeups. A third template parameter, an observer with
`state_changed(state, hostname)`, is told of every state change (the default compiles
away).

Example: `examples/mdns_example.cpp` (the codec: a query and an answer written and read
back).

Untrusted input: DNS messages from the network, fuzzed by its own target (`dns_message_fuzz`)
Footprint gate: `mdns_footprint`

## Ownership, cancellation, allocation

The responder borrows its socket, timer service and a `buffer_pool`; each receive or send
takes one lease from the pool, which the socket operation owns until it completes, and a
query is answered from the received lease before it goes back. When the pool is empty
the responder sleeps until its next action (at most a second) and tries again, and an
answer it cannot get a buffer for is not sent (mDNS tolerates loss). A probe or
announcement that does not go out (no buffer, or the send fails) is not counted: it is
sent again at the next interval, so the name is never claimed without its probes having
been sent. `responder_stats::send_failures` counts the messages that did not go out. `run(stop)` returns
when `stop` is canceled, after sending goodbyes; every wait inside it is canceled with it
(a linked source). The codec reads and writes spans; names are fixed 255-byte buffers.
Nothing allocates.

## Not supported

Services (PTR/SRV/TXT, DNS-SD: deferred, decision 0022), AAAA (no IPv6), response
aggregation delays (20-120 ms) for shared records (A is unique, so it answers at once), a
record cache, multiple host names or interfaces.

## Limits and frames
- Fixed limits: names up to 255 bytes (`dns::max_name`), one hostname, one A record; one
  planned (delayed) answer at a time, which later plans merge into; multicast answers
  per record at most once a second (probes exempt); a conflict renames up to `name-N`
  one second apart.
- Allocation: none. Buffers are leases from the caller's pool (one per receive or send
  in flight, so the responder needs at most two at once).
- Frames: from the responder's `Frames` allocator (a template parameter, the default pool
  by default; the object a constructor argument), every frame of the responder. At most
  5 are live at once with GCC 14 (the largest 2016 bytes) and 2 with Clang 20 -O2, which
  merges callee frames (the largest 2424 bytes); `mdns_test` "the responder's coroutine
  frames all come from its Frames allocator" checks the bound of 5.

## Known hazards
- **Pool empty and timer heap full at once.** Each alone is handled: an empty pool waits
  up to a second, a full heap leaves the receive waiting for a packet. Both together make
  `io::pause_until` yield instead of sleep, so the loop lets other work run but keeps the
  core busy until either recovers. Size the executor's timer heap for every deadline of
  the composition (`web_app::executor_timers`) so the heap never fills.
- **One planned answer.** A deferred answer (a truncated query, or a QU question answered
  late) is one slot. A second querier's plan merges into it, and its destination stays
  the first querier's unless either asked for multicast. The second querier then gets no
  unicast answer and must ask again (queriers retry within a second).

## Verification

`tests/mdns_test.cpp` on a simulated three-host segment: probe and announce counts, every
query kind, rate limiting, known-answer suppression, simultaneous-probe conflict and rename,
three hosts starting together with one name (five seeds), post-probe conflicts and a
defended late prober, NSEC answers, goodbyes, re-probe on link return, late address
assignment, and codec
compression and pointer loops. `fuzz/dns_fuzz.cpp` (`dns_message_fuzz`) fuzzes the reader
and a name round trip from `fuzz/corpus/`. The web-app integration
tests resolve the name with `dig` against both the native stack and io_uring sockets.

## Benchmarks

2026-12-07, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), clang 20
optimized (linux-clang), fastest of 5 runs at a 1-minute load average of 4.2 to 6.6 (the
machine is shared). Reproduce with `tools/bench/collect.py mdns_bench`.

| Benchmark | ns/op |
|---|---|
| write an A query for vtr.local | 11.0 |
| read a query (header, question) | 20.3 |
| write and read an A answer | 28.7 |
