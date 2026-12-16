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
- A connect by name: the name's addresses tried in turn through a stream source, each
  attempt bounded, the ways it can fail told apart as values.

API: `vtr/dns/message.hpp`; `vtr/dns/resolver.hpp`
(`dns::resolver<Sockets, Timers, Slots, Frames, Streams>`, `dns::build_query`,
`dns::parse_response`, `named_endpoint`, `named_pool`, `located_set`);
`vtr/dns/connect.hpp` (`dns::connector`, `connect_status`, `connection`); for tests and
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
chosen at compile time) it asks AAAA, then A (not after an NXDOMAIN, RFC 8020), and tries
the addresses with the families interleaved, IPv6 first (RFC 8305 4), the A records' at
their mapped addresses; the lookups and the attempts one at a time (RFC 8305's racing is
not done). With no address the status is the first failed lookup's, or `name_not_found`
when each said the name has none. It ends with a `connect_status`, a value: `connected`
(the stream and the peer), `name_not_found` (NXDOMAIN, no data, an answer with no address,
or a name that is not valid), `resolver_timeout`, `resolver_failure` (SERVFAIL, REFUSED, a
truncated answer without TCP, no servers, no socket), `connect_failed` (every address
refused, unreachable or past its bound) or `canceled`.

Compliance: `research/protocols/compliance/rfc1035.md` (the resolver rows: RFC 1035 7,
RFC 1123 6.1.3, RFC 2181 8, RFC 2308, RFC 5452).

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
  dual-stack streams.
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

## Verification
`dns_test` runs scripted servers on the native stack over a simulated segment: caching,
CNAME chains, negative caching, failover, timeouts, forged answers, an empty pool, and
the TCP retry against a server that answers, refuses, resets, stalls or lies about the
length. It also runs the socket and stream source contracts and the parser's limits, and
`named_pool` (every address, the span's bound, a failed lookup; AAAA then A mapped).
`dns_connect_test` connects by name over the native stack: a name connected to, not
found, a silent or failing server, a refusal, addresses tried in turn, an address that
never answers given up at its bound, a stop; and the testing server's rotating pool.
`dns_connect_dual_test` (11 cases) connects over dual-stack streams among IPv6 hosts:
AAAA first, A alone at the mapped address, a refusing IPv6 address falling back, the
families interleaved, NXDOMAIN with A not asked, a timeout, SERVFAIL, a stop.
`dns_resolv_conf_test` parses resolv.conf texts (order, comments, IPv6 and bad addresses
skipped, overflow; into IPv6 addresses, IPv4 mapped and link-local skipped).
`dns_message_fuzz` fuzzes the reader and `parse_response`; `dns_resolv_conf_fuzz` the
resolv.conf parser. `examples/sntp-tool` resolves
an NTP server by name, against dnsmasq and in its simulated twin `sntp_sim`. Per-test
evidence and the one surviving mutant are in `tests/README.md`; the mutation specs are in
`tests/mutations.json`.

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
