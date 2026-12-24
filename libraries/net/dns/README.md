# dns

Status: preview (0.1.0). Decision 0043 (the resolver for IPv6 and NTP by name).

A DNS stub resolver with a cache, for A and AAAA records, over any datagram socket
source and timer service, and the DNS message codec it shares with `mdns`. It is not a
recursive resolver or a server.

- The message codec (RFC 1035): names with bounded compression, questions, records, a
  bounds-checked writer.
- A resolver asking up to three servers in turn, each query on a fresh socket on a random
  ephemeral port with a random ID (RFC 5452), with positive and negative caching.
- Optional TCP retry of a truncated answer (RFC 7766) through a stream source; without
  one, none of its code or fields.
- A connect by name: over IPv4 the name's addresses tried in turn, over a dual-stack
  stream source Happy Eyeballs (RFC 8305: both lookups at once, attempts raced), each
  attempt bounded, the ways it can fail told apart as values.

API: `vtr/dns/message.hpp`; `vtr/dns/resolver.hpp`
(`dns::resolver<Sockets, Timers, Slots, Frames, Streams>`, `dns::build_query`,
`dns::parse_response`, `named_endpoint`, `named_pool`, `located_set`);
`vtr/dns/connect.hpp` (`dns::connector<Resolver, Streams, Timers, Frames>`,
`connect_status`, `connection`, `connect_config`); `vtr/dns/happy_eyeballs.hpp`
(`dns::happy_eyeballs`, RFC 8305's decisions with the time passed in,
`happy_eyeballs_config`, `destination_precedence`, `destination_scope`); for tests and
twins, `vtr/dns/testing/server.hpp` (a scripted server). Socket sources:
`net::udp_socket_source`, `net::udp6_socket_source`, `uring::udp_socket_source`,
`uring::udp6_socket_source` (contract `vtr/io/testing/socket_source_contract.hpp`); stream
sources: `net::tcp_stream_source`, `net::tcp6_stream_source`, `uring::tcp_stream_source`,
`uring::tcp6_stream_source` (contract `vtr/io/testing/stream_source_contract.hpp`).

Behaviour: `resolve(host, type)` for A or AAAA records. A cached answer is returned while
its TTL runs (names compare without case). Otherwise each server set by `set_servers` (up
to 3) is asked in order, each with its own socket, so its own ephemeral port drawn at
random by the socket source, and a random ID (RFC 5452 9.2, 10), waiting `timeout` (2 s),
doubling every round, for `attempts` (2) rounds. An answer counts only from the address
and port the query went to (the server's configured port, 53 when given as 0), with the ID
and question repeated (RFC 5452 9.1). A truncated answer (TC set) is asked again over TCP
when the resolver has a stream source (RFC 7766 5, RFC 1123 6.1.3.2): one connection to
the same server and port for that one question, a fresh ID, each message behind its
two-byte length (RFC 1035 4.2.2), the connection closed once the answer is in. The
exchange, from the connect to the answer's last byte, is bounded by the attempt's wait (2
s, then 4 s); its answer is judged as a UDP one, and cached from when the TCP query went
out. A refused, reset or early-ended connection, a length under a DNS header (12) or past
the pool's lease, an answer with TC set again or not matching the query fails the attempt
at once and the next server is asked; a deadline that runs out is a timeout
(`resolver_tcp_stats`: `queries`, `failures`, `timeouts`, `too_long`). Without a stream
source a truncated answer is a failure. SERVFAIL, REFUSED, FORMERR or NOTIMP moves to the
next server, as does an empty NOERROR without an SOA that is a referral (NS records in the
authority section) or comes from a server that does not recurse (RA clear: a lame server;
RFC 2308 2.2, RFC 1034 5.3.3); an empty NOERROR without an SOA or NS records from a
recursive server is no data (RFC 2308 2.2, type 3), not cached. Every receive has its
deadline (arming one cannot fail, decision 0093). CNAME chains in the answer are followed
(up to eight links; a loop or a longer chain is refused), and the TTL is the least of the
chain and the addresses. TTLs with the top bit set count as 0 (RFC 2181 8). Answers are
cached for at most `max_ttl` (1 day); a TTL of 0 is used once and not kept. NXDOMAIN and
no-data answers are cached for the least of the SOA's TTL and its MINIMUM (RFC 2308 5), at
most `max_negative_ttl` (1 hour), and not at all without an SOA. A full cache gives up the
entry that ends first. IDs come from a generator keyed by `config::seed` (no default).
`named_endpoint` gives a service's endpoint by name: A for IPv4 endpoints; AAAA for IPv6
ones, then the A record at its mapped address when the name has no AAAA (no data).
`named_pool` gives every address of a name (an NTP pool's): A records for IPv4 endpoints;
AAAA then A, mapped, for IPv6 ones; at most the span's size, with the answers' earliest
expiry (`located_set`), or nullopt when no lookup gave an address.
`connector::connect(host, port, token)` resolves the name's A records and connects to each
address in the answer's order until one takes the connection, each attempt bounded by
`connect_config::attempt_timeout` (5 s). Over a dual-stack stream source (IPv6 endpoints,
chosen at compile time) it is Happy Eyeballs (RFC 8305): the AAAA query and at once the A
query are in flight together; a positive AAAA answer starts the first attempt at once, a
positive A answer first waits `happy_eyeballs_config::resolution_delay` (50 ms) for AAAA.
The addresses, the A records' mapped, are sorted by RFC 6724 6's rules 6 (the default
policy table's precedence), 8 (the smaller scope) and 10 (the order received), then the
families interleaved from the first's (a First Address Family Count of one); an answer
that comes once attempts run joins the addresses not yet tried, the other family than the
last attempt's next. Attempts start `attempt_delay` (250 ms; 100 ms to 2 s) apart while
one is in flight, or 10 ms after the last once none is, and run concurrently, each to its
`attempt_timeout`. The first connection wins: every other attempt and a lookup still
asked are canceled, and the connect returns once each has ended, closing an attempt that
connected after the win. NXDOMAIN or a bad name with no address yet ends it at once (RFC
8020). With no address the status is the first failed lookup's (AAAA's before A's), or
`name_not_found` when each said the name has none. It ends with a `connect_status`, a
value: `connected`
(the stream and the peer), `name_not_found` (NXDOMAIN, no data, an answer with no address,
or a name that is not valid), `resolver_timeout`, `resolver_failure` (SERVFAIL, REFUSED, a
truncated answer without TCP, no servers, no socket), `connect_failed` (every address
refused, unreachable or past its bound) or `canceled`.

Compliance: `research/protocols/compliance/rfc1035.md` (the resolver rows: RFC 1035 7, RFC
1123 6.1.3, RFC 2181 8, RFC 2308, RFC 5452); `research/protocols/compliance/rfc8305.md`
(Happy Eyeballs, the dual-stack connector).

Example: `examples/dns_example.cpp` (a query built, an answer through a CNAME parsed).

`dns::parse_resolv_conf(text, out)` (`vtr/dns/resolv_conf.hpp`) gives the IPv4
`nameserver` addresses of a resolv.conf(5) text, in order, or, into IPv6 addresses, those
of both families (IPv4 mapped, link-local ones skipped); the host reads the file
(`platforms/web-host/linux`).

Untrusted input: DNS responses from the network, fuzzed by its own target (`dns_message_fuzz`); resolver configuration text, fuzzed by `dns_resolv_conf_fuzz`
Footprint gate: `dns_footprint`

## Files
- `include/vtr/dns/message.hpp`: names, the header, the reader and the writer.
- `include/vtr/dns/resolver.hpp`: the response parser, the resolver, the socket and
  stream source concepts, `named_endpoint`, `named_pool`, declared with their contracts.
- `include/vtr/dns/detail/resolver_impl.hpp`: the bodies of `parse_response` and of
  `resolver`'s, `named_endpoint`'s and `named_pool`'s member functions.
- `include/vtr/dns/connect.hpp`: `connector`, a connection by name, over IPv4 or
  dual-stack streams; the IPv4 connect's body.
- `include/vtr/dns/detail/connect_impl.hpp`: the dual-stack connect's bodies: the driver
  of `happy_eyeballs` and its lookup and attempt children.
- `include/vtr/dns/detail/race.hpp`: the race's children, coroutines the connect starts
  and does not await, which wake it when they end.
- `include/vtr/dns/happy_eyeballs.hpp`: RFC 8305's decisions with the time passed in,
  and RFC 6724's precedence and scope of a destination.
- `include/vtr/dns/resolv_conf.hpp`: `parse_resolv_conf`, the name servers of a
  resolv.conf text.
- `include/vtr/dns/testing/server.hpp`: a scripted server over any datagram socket, for
  tests and simulated twins, which answers A and AAAA records and can answer a name as a
  rotating pool (`answer_max`, `rotate`).

## Not supported

TCP for anything but a truncated answer's retry (no TCP-first queries, no pipelining or
connection reuse, RFC 7766 6.2.1: each retry opens its own connection), EDNS
(RFC 6891), DNSSEC validation, record types other than A and AAAA, search lists,
`/etc/hosts`, merging concurrent identical lookups (each asks on its own), and more than
`max_addresses` (4) addresses per answer (the rest are counted in `response::dropped`).
Of Happy Eyeballs (RFC 8305, `research/protocols/compliance/rfc8305.md`): RFC 6724 6's
rules that need each destination's source address (1 to 5, 7 and 9: no stream source
gives it), answers processed after the connect for the cache (section 5's 1 s), servers
ordered by family or more than three (section 3.1), NAT64 and DNS64 (section 7), and a
First Address Family Count other than one.

## Ownership, cancellation, allocation
The resolver borrows the socket source, timer service and buffer pool (and the stream
source, with TCP); a socket lives for one query, a TCP connection for one retry, and its
lease holds the query and then the answer. A canceled token ends the lookup's wait at once
(the send and the receive both take it), and the lookup returns `status::canceled`. No
allocation. The connector borrows the resolver, the stream source and the timer service. A
dual-stack connect owns its lookups and attempts: their state is in its frame, it cancels
them once the race is over (or the caller's token is), and returns only after each has
ended, so a canceled attempt's socket is closed after its terminal completion and a stream
that connected after the win is closed by the connect. It must be awaited to its end
(destroying it while children run is a contract violation, asserted).

### Errors
`connector::connect` returns every outcome as a `connect_status` value. It throws only
what the resolver or the stream source throws; over dual-stack streams the first such
exception ends the race, is kept (one exception slot) while the other children are
canceled and end, then rethrown, and later ones are released. A refused frame (the
connect's, a lookup's or an attempt's) throws `out_of_space` (`no_space`), the children's
likewise once the others have ended. With throw-trace's capture linked, a child's
exception from a task it awaits records the task and the child (a child has no async frame
header and ends the chain: decision 0107 item 1); one thrown in the child's own body
records no chain at the child and gets the connect's chain at its rethrow
(`dns_connect_trace_test`).

## Limits and frames
- Fixed limits: 3 servers, `Slots` cached answers (8 by default; 0 keeps none), 4
  addresses per answer, 8 CNAME links.
- Allocation: none. One buffer lease for the query and one per datagram received.
- Frames: from the resolver's `Frames` allocator (a template parameter, the default pool
  by default). A dual-stack connect takes from the connector's `Frames` (likewise) its own
  frame (unless awaited into its caller's under an optimizing Clang), one per lookup (2)
  and one per attempt started (at most 2 x `max_addresses`, 8), each freed when it ends;
  `dns_connect_dual_test` counts them, and `dns_frames` holds the lookup's and the
  attempt's frames to their size with no async frame header (`tests/frames.json`). The
  IPv4 connect's frame is the default pool's.
- Concurrency: a dual-stack connect has at most 2 lookups and as many attempts as
  addresses in flight; its decisions (`happy_eyeballs`) hold 8 addresses.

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

## Verification
`dns_test` runs scripted servers over a simulated segment: caching, CNAME chains, negative
caching, failover, timeouts, forged answers, an empty pool, the TCP retry against a server
that answers, refuses, resets, stalls or lies about the length; the source contracts, the
parser's limits and `named_pool`. `dns_connect_test` connects by name: found, not found, a
silent or failing server, a refusal, addresses in turn, one given up at its bound, a stop,
the rotating pool. `dns_connect_dual_test` (24 cases) connects over dual-stack streams:
AAAA first, A alone at the mapped address, a refusing IPv6 address falling back, families
interleaved, NXDOMAIN, a timeout, SERVFAIL, a stop; and races over timed lookups and
simulated connections: both queries out before an answer, the Resolution Delay met and
missed, an IPv6 address dropping SYNs (IPv4 at 250 ms), the configured delay and one out
of range, a loser that connected closed, every refusal 10 ms apart, a stop mid-race, an
attempt past its bound, a throwing attempt, the frames, and each of them refused.
`dns_connect_trace_test` (2 cases) links throw-trace's capture: what a child's exception
records. `dns_happy_eyeballs_test` (15 cases) checks the decisions alone.
`dns_resolv_conf_test` parses resolv.conf texts (order, comments, bad addresses, overflow;
into IPv6 addresses, IPv4 mapped, link-local skipped). `dns_message_fuzz` fuzzes the
reader and `parse_response`, `dns_resolv_conf_fuzz` the resolv.conf parser.
`examples/sntp-tool` resolves an NTP server by name against dnsmasq and in its twin
`sntp_sim`. Per-test evidence and the one surviving mutant are in `tests/README.md`; the
mutation specs in `tests/mutations.json`.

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
