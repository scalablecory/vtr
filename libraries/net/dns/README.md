# dns

Status: preview (0.1.0). Decision 0043 (the resolver for IPv6 and NTP by name, phase 9).

- `vtr/dns/message.hpp`: the DNS message codec (RFC 1035), shared with `mdns` (moved from
  there 2026-12-10): header, names with bounded compression (backward pointers only, 64
  hops, 255 bytes), questions, records, a bounds-checked writer.
- `vtr/dns/resolver.hpp`: `dns::build_query`, `dns::parse_response`, and
  `dns::resolver<Sockets, Timers, Slots, Frames>`, a stub resolver with a cache, generic
  over a `socket_source` (fresh datagram sockets on random ephemeral ports:
  `net::udp_socket_source` and `net::udp6_socket_source` for the native stack, which is
  also the simulated one, and `uring::udp_socket_source` for Linux kernel sockets; each
  passes the contract in `vtr/io/testing/socket_source_contract.hpp`) and any
  `io::timer_service`. A fifth parameter, `Streams`, a `stream_source` (TCP connections:
  `net::tcp_stream_source`, `net::tcp6_stream_source`, `uring::tcp_stream_source`, each
  passing `vtr/io/testing/stream_source_contract.hpp`), adds the TCP retry of a
  truncated answer (RFC 7766); the default, `no_streams`, has none of its code or fields.

Behaviour: `resolve(host, type)` for A or AAAA records. A cached answer is returned while
its TTL runs (names compare without case). Otherwise each server set by `set_servers`
(up to 3) is asked in order, each with its own socket, so its own ephemeral port drawn at
random by the socket source, and a random ID (RFC 5452 9.2, 10), waiting `timeout` (2 s),
doubling every round, for `attempts` (2) rounds. An answer counts only from the address
and port the query went to (the server's configured port, 53 when given as 0), with the ID
and question repeated (RFC 5452 9.1). A truncated answer (TC set) is asked again over
TCP when the resolver has a stream source (RFC 7766 5, RFC 1123 6.1.3.2): one connection
to the same server and port for that one question, a fresh ID, each message behind its
two-byte length (RFC 1035 4.2.2), the connection closed once the answer is in. The
exchange, from the connect to the answer's last byte, is bounded by the attempt's wait
(2 s, then 4 s); its answer is judged as a UDP one, and cached from when the TCP query
went out. A refused, reset or early-ended connection, a length under a DNS header (12) or
past the pool's lease, an answer with TC set again or not matching the query fails the
attempt at once and the next server is asked; a deadline that runs out is a timeout
(`resolver_tcp_stats`: `queries`, `failures`, `timeouts`, `too_long`). Without a stream
source a truncated answer is a failure. SERVFAIL, REFUSED, FORMERR or NOTIMP moves to
the next server, as does an empty NOERROR without an SOA that is a
referral (NS records in the authority section) or comes from a server that does not
recurse (RA clear: a lame server; RFC 2308 2.2, RFC 1034 5.3.3); an empty NOERROR without
an SOA or NS records from a recursive server is no data (RFC 2308 2.2, type 3), not
cached. A receive deadline that cannot be armed (the timer heap full) fails the attempt
at once: the lookup ends with `no_resources` after the other attempts rather than waiting
with nothing to end it. CNAME chains in the answer are followed (up to
eight links; a loop or a longer chain is refused), and the TTL is the least of the chain
and the addresses. TTLs with the top bit set count as 0 (RFC 2181 8). Answers are
cached for at most `max_ttl` (1 day); a TTL of 0 is used once and not kept. NXDOMAIN and
no-data answers are cached for the least of the SOA's TTL and its MINIMUM (RFC 2308 5),
at most `max_negative_ttl` (1 hour), and not at all without an SOA. A full cache gives up
the entry that ends first. IDs come from a generator keyed by `config::seed` (no default).
`named_endpoint` gives a service's endpoint by name: A for IPv4 endpoints; AAAA for IPv6
ones, then the A record at its mapped address when the name has no AAAA (no data).

Compliance: `research/protocols/compliance/rfc1035.md` (the resolver rows: RFC 1035 7,
RFC 1123 6.1.3, RFC 2181 8, RFC 2308, RFC 5452).

Example: `examples/dns_example.cpp` (a query built, an answer through a CNAME parsed).

Untrusted input: DNS responses from the network, fuzzed by its own target (`dns_message_fuzz`)
Footprint gate: `dns_footprint`

## Not supported

TCP for anything but a truncated answer's retry (no TCP-first queries, no pipelining or
connection reuse, RFC 7766 6.2.1: each retry opens its own connection), EDNS
(RFC 6891), DNSSEC validation, record types other than A and AAAA, search lists,
`/etc/hosts`, merging concurrent identical lookups (each asks on its own), and more than
`max_addresses` (4) addresses per answer (the rest are counted in `response::dropped`).

## Ownership, cancellation, allocation
The resolver borrows the socket source, timer service and buffer pool (and the stream
source, with TCP); a socket lives for one query, a TCP connection for one retry, and its
lease holds the query and then the answer. A canceled token ends the lookup's wait at once (the send and the receive both
take it), and the lookup returns `status::canceled`. No allocation.

## Limits and frames
- Fixed limits: 3 servers, `Slots` cached answers (8 by default; 0 keeps none), 4
  addresses per answer, 8 CNAME links.
- Allocation: none. One buffer lease for the query and one per datagram received.
- Frames: from the resolver's `Frames` allocator (a template parameter, the default pool
  by default).

## Known hazards
- **No TCP without a stream source.** A resolver built with the default `no_streams`
  cannot resolve a name whose answer does not fit in 512 bytes; the servers' truncated
  answers count as failures. With one, an answer over TCP is bounded by the pool's lease
  (2048 bytes in a typical pool; a longer one fails, `too_long`).
- **A TCP retry with no buffer fails at once.** Unlike a UDP send, which waits out its
  attempt, a TCP retry finding the pool empty ends the attempt (`no_resources`); bounded
  by attempts times servers, so not a spin.
- **No buffer for a receive.** After a query is sent, a pool with no buffer for its
  answer ends that attempt at once instead of waiting it out (bounded by attempts times
  servers, so not a spin; the send's own check, which waits, fails first in practice).
  Its mutation survives for that reason.
- **The cache is flushed by `set_servers`.**
- **A lookup without timers fails, it does not wait.** With the timer heap full a
  lookup ends with `no_resources` within the same instant (bounded by attempts times
  servers); a caller that retries at once without a timer of its own would spin.
  `ntp::client::run_named` backs off with its own pause, which ends it (`no_timer`) when
  that cannot be timed either.

## Verification
`tests/dns_test.cpp`: scripted servers on the native stack over a simulated segment:
answers and caching to the TTL, CNAME chains, AAAA, TTL caps and TTL 0, eviction,
negative caching with and without an SOA, no data, server failover on SERVFAIL, REFUSED and
truncation, failover from a lame server or a referral, timeouts with doubling waits and
fresh IDs and random ports, a full timer heap, cancellation, forged answers (another
ID, question or port), an empty buffer pool, the TCP retry of a truncated answer against
a scripted TCP server that answers (whole or a byte at a time), refuses, resets, stalls,
sends a short or oversize length, ends early, truncates again or answers another ID (and
with no timer or buffer for it, cancellation and a dual-stack source; RFC 7766), the
stream source contract on the native stack, the parser's refusals and limits (question
count and class, a CNAME of another class or running past its RDATA, a short SOA), and
`named_endpoint` over both families (over a dual-stack `udp6_socket` it asks for AAAA,
falls back to A, and reaches an IPv4 server at its mapped address). The socket source
contract runs on the native stack here and on kernel sockets in `uring_test`. Each rule's
mutation is killed but one (above; `build/dns-mut.json`, and review P9A's
`build/mut/dns.json`, 2026-12-11). The TCP retry's eight mutations are killed (2026-12-11:
no retry, the length checks under a header and past the lease, TC over TCP, the deadline
as a timeout and its bound, no timer, no buffer). `fuzz/message_fuzz.cpp`
(`dns_message_fuzz`) fuzzes the reader, a name round trip and `parse_response`, seeded
from `fuzz/corpus/`. A composition runs it: `examples/sntp-tool` polls an NTP server by
name (`poll-name`, kernel sockets; against dnsmasq in `ntp_interop_chrony`), with its
simulated twin in `sntp_sim` (native stack, fixed seeds, link faults; review P9R-13).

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
