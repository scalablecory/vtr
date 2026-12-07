# mdns

Status: experimental (0.1.0). Decisions 0021, 0022.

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
answered at once), QU questions by unicast, and legacy unicast queries (source port not
5353) with the question echoed and TTL 10. Queries for other types of our name (AAAA, TXT,
...) get an NSEC record listing only A; A answers carry it as additional data (section
6.1). Known-answer suppression applies when the querier's TTL is at least half of ours.
Goodbye packets for the announced record on stop, rename and address change (10.1).
`link_changed(true)` from the composition probes and announces the name again (section 13).

Not supported: services (PTR/SRV/TXT), AAAA, response aggregation delays (20-120 ms) for
shared records (A is unique, so it answers at once), a record cache.

## Verification
`tests/mdns_test.cpp` on a simulated three-host segment: probe and announce counts, every
query kind, rate limiting, known-answer suppression, simultaneous-probe conflict and rename,
three hosts starting together with one name (five seeds), post-probe conflicts and a
defended late prober, NSEC answers, goodbyes, re-probe on link return, late address
assignment, and codec
compression and pointer loops. `fuzz/dns_fuzz.cpp` (`dns_message_fuzz`) fuzzes the reader
and a name round trip from `fuzz/corpus/`. The web-app integration
tests resolve the name with `dig` against both the native stack and io_uring sockets.
