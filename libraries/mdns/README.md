# mdns

Status: experimental (0.1.0).

- `vtr/mdns/dns.hpp`: DNS message codec (RFC 1035) shared with the later `dns` library:
  header, names with bounded compression (backward pointers only, 64 hops, 255 bytes),
  questions, records, a bounds-checked writer.
- `vtr/mdns/responder.hpp`: `mdns::responder<Socket, Timers>`, an RFC 6762 responder for one
  host name's A record, generic over any `io::datagram_socket` bound to 5353 and joined to
  224.0.0.251. It runs over native UDP and over an io_uring UDP socket alike.

Behaviour: waits for an address; probes three times at 250 ms (first probe QU); simultaneous
probe tie-break on the A rdata; renames to `name-2`, `name-3`, ... on conflict; two
announcements a second apart; answers multicast queries with cache-flush records rate-limited
to once per second, QU questions by unicast, and legacy unicast queries (source port not
5353) with the question echoed and TTL 10. Known-answer suppression applies when the
querier's TTL is at least half of ours. Address changes restart probing.

Not supported: services (PTR/SRV/TXT), NSEC negative answers, goodbye packets, AAAA,
response aggregation delays (20-120 ms) for shared records (A is unique, so it answers at once).

## Verification
`tests/mdns_test.cpp` on a simulated three-host segment: probe and announce counts, every
query kind, rate limiting, known-answer suppression, simultaneous-probe conflict and rename,
late address assignment, and codec compression and pointer loops. The web-app integration
tests resolve the name with `dig` against both the native stack and io_uring sockets.
