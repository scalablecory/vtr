# mdns

Status: preview (0.4.0). Decisions 0021, 0022, 0044.

- The DNS message codec it uses is `vtr/dns/message.hpp` in the `dns` library (moved
  there 2026-12-10).
- `vtr/mdns/responder.hpp`: `mdns::responder<Socket, Timers>`, an RFC 6762 responder for one
  host name's address records, generic over any `io::datagram_socket` bound to 5353. Over
  an IPv4 socket joined to 224.0.0.251 it owns the A record. Over a dual-stack IPv6 socket
  (`net::udp6_socket`) joined to ff02::fb and 224.0.0.251 it also owns an AAAA record for
  each usable IPv6 address (up to `max_ipv6_addresses`, 4), read through
  `ipv6_options::addresses` (`net::interface_ipv6_addresses` for the native stack), and
  `ipv6_options::on_link` (`net::interface_on_link6`) for IPv6 unicast sources. It runs
  over native UDP and over an io_uring UDP socket alike.

Over both families (decision 0044): probes and announcements carry every record and go to
the group of each family in which the host has an address; a multicast answer goes to the
group of the family the query came on; an answer for one family's records carries the
other's as additional data (RFC 6762 6.2); known answers take out only the records they
name; A, AAAA and NSEC answers are rate-limited separately, per family; a record of our
name of a type we own whose data is not ours is a conflict (a type we do not own is not);
the simultaneous-probe tie-break compares both sides' A and AAAA records sorted (8.2);
when every address of a family goes, its records get a goodbye, and a changed set is
announced with the cache-flush bit. Link-local IPv6 sources are on the link.

DNS-SD (RFC 6763, decision 0044 step 2): a fifth template parameter, `MaxServices` (0 by
default, at most 8), gives the responder room for that many service instances, set with
`set_services(span<const mdns::service>)` before `run` (instance label, `_name._tcp` or
`_name._udp` type, port, TXT data; all borrowed). It refuses control characters in a
label, malformed types (RFC 6335 5.1) and TXT data, and a set whose largest message (every
record, names at their longest) would not fit one buffer of the pool. Each instance gets a
shared PTR (`<type>.local`, TTL 4500), unique SRV (port, the current host name) and TXT
records (TTL 120 and 4500), and each type one `_services._dns-sd._udp.local` PTR. The
instance names are probed with the host name (ANY questions, SRV and TXT proposed), and
announced, answered, suppressed by known answers, rate-limited and said goodbye to as
the host records are. An answer holding a shared PTR waits 20-120 ms (RFC 6762 6); a PTR
answer carries the SRV, TXT and address records as additional data and an SRV answer the
addresses (RFC 6763 12), less any the querier listed as known. Another type of an instance
name gets an NSEC naming TXT and SRV. A conflicting SRV or TXT for an instance renames it
`Name (2)`, `Name (3)`, ... while probing (the host name is kept) and sends it back to
probing after; the tie-break compares the instance's sorted SRV and TXT records. With
`MaxServices` zero none of this is in the binary (`mdns_footprint`). Requirement-level
status: `research/protocols/compliance/rfc6763.md`. The M1 web app advertises its HTTP
server as `_http._tcp` under its host label (`path=/`).

Behaviour: waits for an address; after a random 0-250 ms delay (keyed generator, `seed` has
no default) probes three times at 250 ms (first probe QU); a lost simultaneous-probe
tie-break (A rdata) waits 1 s and probes again; a response defending the name while we
probe renames to `name-2`, `name-3`, ... (1 s apart, within RFC 6762 8.1's limit); a
conflicting response after probing sends the same name back to probing (section 9);
goodbyes (TTL 0) are ignored as claims. Two announcements a second apart; answers
multicast queries with cache-flush records rate-limited to once per second (a probe, a
query whose authority section names a name it asks about, inside that second but at most
every 250 ms, RFC 6762 6), QU questions by unicast (by multicast when the record was not
multicast within a quarter of its TTL, section 5.4), and legacy unicast queries (source port not
5353) with the question echoed and TTL 10. Queries for other types of our name (TXT, AAAA
on IPv4, ...) get an NSEC record listing the types we have (A, AAAA); address answers carry
it as additional data (section 6.1). Known-answer suppression applies when the querier's TTL is at least half of ours.
Everything is sent with IP TTL 255 (section 11) when the socket has `set_ttl` (the native
stack and io_uring sockets do).
Goodbye packets for the announced record on stop, rename and loss of the address (10.1);
a new address is announced with the cache-flush bit instead (8.4). Messages with a nonzero
OPCODE or RCODE, responses from ports other than 5353, unicast responses not answering
our QU probe of the last 2 s, and (with `config::on_link`) unicast messages from off the
subnet are ignored; in a response, records of another class or addresses of the wrong
size are no conflict. A truncated query's answer waits 400-500 ms for its known-answer
continuation (7.2), from the same host only while the plan is that one querier's; a
multi-question query's 20-120 ms (6.3); our record seen with under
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

Untrusted input: DNS messages from the network, fuzzed by `mdns_responder_fuzz`
(`fuzz/responder_fuzz.cpp`: the responder's `handle()` with two services, IPv4 or dual
stack, over time; seeds in `fuzz/corpus/`) and the `dns` library's codec target
(`dns_message_fuzz`)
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

A record cache and browsing (the responder advertises, it does not look services up),
DNS-SD subtypes and unicast DNS domains, more than 8 services, multiple host names or
interfaces, more than 4 IPv6 addresses (the rest are not announced), name compression
(an instance name is written up to four times in a message; `set_services` sizes for
that), and in a rival's probe of the host name, records other than A and AAAA (the
tie-break compares those two types only).

## Limits and frames
- Fixed limits: names up to 255 bytes (`dns::max_name`), one hostname, one A record and
  up to 4 AAAA records (an IPv4 responder has no storage for them), `MaxServices` service
  instances (at most 8: a 32-bit mask holds their four records each); one
  planned (delayed) answer at a time, which later plans merge into; multicast answers
  per record at most once a second (to probes every 250 ms); a conflict renames up to `name-N`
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
  late) is one slot. A second querier's plan merges into it; when the two would be
  answered at different unicast destinations, the merged answer goes by multicast (both
  queriers hear it; since 2026-12-11, review P9A-4: before, the second querier got
  nothing), and known-answer continuations no longer edit it.

## Verification

`tests/mdns_test.cpp` on a simulated three-host segment: probe and announce counts, every
query kind, rate limiting, known-answer suppression, simultaneous-probe conflict and rename,
three hosts starting together with one name (five seeds), post-probe conflicts and a
defended late prober, NSEC answers, goodbyes, re-probe on link return, late address
assignment, and codec
compression and pointer loops. `tests/mdns6_test.cpp` (`mdns6_test`), a dual-stack
responder with IPv6 on the native stack: probes and announcements on both groups with A
and AAAA, IPv6-only and IPv4-only sets, the other family's records as additional data,
the NSEC bitmap, per-record known answers, per-kind rate limits, AAAA and A conflicts in
both states, types we do not own, the sorted tie-break, goodbyes for a lost family, a
changed set without a goodbye, and unicast sources over both families (link-local
answered, off-link ignored). Every mutant of the IPv6 logic is killed but one equivalent
(`build/mdns6-mut.json`). `tests/mdns_sd_test.cpp` (`mdns_sd_test`), DNS-SD with three
service slots: the probe and announcement contents, the enumeration once per type, an
empty TXT, `set_services` refusals (count, label length and characters, types, TXT form
and size), browse, enumeration, SRV and TXT answers with their additional records and the
PTR answer delay, the instance NSEC, known-answer suppression (answers and additional
records), the PTR rate limit, legacy unicast TTLs, instance conflicts while probing and
after (SRV port, SRV target, TXT; our own data in another case is none), the SRV target
following a host rename, the instance tie-break, goodbyes, and a label holding dots;
every mutant of the DNS-SD logic is killed (51 of 52, the other one equivalent; specs
`build/mdns-sd-mut*.json`). Review P9A (2026-12-11) added two QU browses merged into one
plan, continuations from other hosts, probe answers inside the second and 250 ms apart,
the probe definition, answers planned while announcing, the tie-break with long TXT, the
conflict class and address size, SRV priority and weight, the TXT half-TTL rule and a
renamed label cut on a UTF-8 boundary; its 15 mutants are all killed. The web-app
twin (`m1_sim`) browses `_http._tcp` after each resolve through its faults, and the
interop tests (`interop_linux_sockets`, `interop_linux_tap`, `interop_uefi`) have Avahi's
`avahi-browse -r` find and resolve the service. `mdns_responder_fuzz` drives the
responder itself (it traps if `run()` does not end or a buffer is not returned); the
codec's fuzz target (`dns_message_fuzz`) is in the `dns` library. The web-app integration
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
