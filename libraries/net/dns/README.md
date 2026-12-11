# dns

Status: preview (0.1.0). Decision 0043 (the resolver for IPv6 and NTP by name, phase 9).

- `vtr/dns/message.hpp`: the DNS message codec (RFC 1035), shared with `mdns` (moved from
  there 2026-12-10): header, names with bounded compression (backward pointers only, 64
  hops, 255 bytes), questions, records, a bounds-checked writer.
- `vtr/dns/resolver.hpp`: `dns::build_query`, `dns::parse_response`, and
  `dns::resolver<Sockets, Timers, Slots, Frames>`, a stub resolver with a cache, generic
  over a `socket_source` (fresh datagram sockets on ephemeral ports:
  `net::udp_socket_source` and `net::udp6_socket_source` for the native stack) and any
  `io::timer_service`.

Behaviour: `resolve(host, type)` for A or AAAA records. A cached answer is returned while
its TTL runs (names compare without case). Otherwise each server set by `set_servers`
(up to 3) is asked in order, each with its own socket, so its own ephemeral port, and a
random ID (RFC 5452 9.2, 10), waiting `timeout` (2 s), doubling every round, for
`attempts` (2) rounds. An answer counts only from the server's address and port 53, with
the ID and question repeated (RFC 5452 9.1). SERVFAIL, REFUSED, FORMERR, NOTIMP or a
truncated answer moves to the next server. CNAME chains in the answer are followed (up to
eight links; a loop or a longer chain is refused), and the TTL is the least of the chain
and the addresses. TTLs with the top bit set count as 0 (RFC 2181 8). Answers are
cached for at most `max_ttl` (1 day); a TTL of 0 is used once and not kept. NXDOMAIN and
no-data answers are cached for the least of the SOA's TTL and its MINIMUM (RFC 2308 5),
at most `max_negative_ttl` (1 hour), and not at all without an SOA. A full cache gives up
the entry that ends first. IDs come from a generator keyed by `config::seed` (no default).

Example: `examples/dns_example.cpp` (a query built, an answer through a CNAME parsed).

Untrusted input: DNS responses from the network, fuzzed by its own target (`dns_message_fuzz`)
Footprint gate: `dns_footprint`

## Not supported

TCP (a truncated answer is a failure: another server may answer in full; RFC 7766), EDNS
(RFC 6891), DNSSEC validation, record types other than A and AAAA, search lists,
`/etc/hosts`, merging concurrent identical lookups (each asks on its own), and more than
`max_addresses` (4) addresses per answer (the rest are counted in `response::dropped`).

## Ownership, cancellation, allocation
The resolver borrows the socket source, timer service and buffer pool; a socket lives for
one query. A lookup stops at once when its token is canceled. No allocation.

## Limits and frames
- Fixed limits: 3 servers, `Slots` cached answers (8 by default; 0 keeps none), 4
  addresses per answer, 8 CNAME links.
- Allocation: none. One buffer lease for the query and one per datagram received.
- Frames: from the resolver's `Frames` allocator (a template parameter, the default pool
  by default).

## Known hazards
- **No TCP.** A name whose answer does not fit in 512 bytes (large address sets) cannot
  be resolved; the servers' truncated answers count as failures.
- **No buffer for a receive.** After a query is sent, a pool with no buffer for its
  answer ends that attempt at once instead of waiting it out (bounded by attempts times
  servers, so not a spin; the send's own check, which waits, fails first in practice).
  Its mutation survives for that reason.
- **The cache is flushed by `set_servers`.**
- **`named_endpoint` over IPv6 is untested.** `dns::named_endpoint` (a service given by
  name, for `ntp::client::run_named`) asks for AAAA records when the resolver's sockets
  are IPv6 ones; the tests run it over IPv4 only.

## Verification
`tests/dns_test.cpp`: scripted servers on the native stack over a simulated segment:
answers and caching to the TTL, CNAME chains, AAAA, TTL caps and TTL 0, eviction,
negative caching with and without an SOA, no data, server failover on SERVFAIL, REFUSED and
truncation, timeouts with doubling waits and fresh IDs and ports, forged answers (another
ID, question or port), an empty buffer pool, and the parser's refusals and limits. Each
rule's mutation is killed but one (above; `build/dns-mut.json`). `fuzz/message_fuzz.cpp`
(`dns_message_fuzz`) fuzzes the reader, a name round trip and `parse_response`, seeded
from `fuzz/corpus/`.

## Benchmarks

2026-12-10, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), clang 20
optimized (linux-clang), fastest of 5 runs at a 1-minute load average near 1.6.
Reproduce with `tools/bench/collect.py dns_bench`. Parsing walks the answers once per
CNAME link and compares names without case, so a chained answer costs a few hundred
nanoseconds; a lookup happens once per TTL, not per packet.

| Benchmark | ns/op |
|---|---|
| build query | 4.4 |
| parse response (CNAME and two addresses) | 629.8 |
