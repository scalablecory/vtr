# mdns

Status: preview (0.4.0). Decisions 0021, 0022, 0044.

- The DNS message codec it uses is `vtr/dns/message.hpp` in the `dns` library.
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
away); one that also has `addresses_changed(change, hostname)` is told after each change
of the records' addresses the whole set they hold and the addresses gained and lost
(`address_change`), before the state change it causes (a log's reason for probing again),
and one without it compiles none of that.

Example: `examples/mdns_example.cpp` (the codec: a query and an answer written and read
back).

Untrusted input: DNS messages from the network, fuzzed by `mdns_responder_fuzz`
(`fuzz/responder_fuzz.cpp`: the responder's `handle()` with two services, IPv4 or dual
stack, over time; seeds in `fuzz/corpus/`) and the `dns` library's codec target
(`dns_message_fuzz`)
Footprint gate: `mdns_footprint`

## Files

- `include/vtr/mdns/names.hpp`: the host label, service type and TXT checks the responder
  applies to what its composition gives it.
- `include/vtr/mdns/responder.hpp`: `responder`, `config`, `service`, `ipv6_options`,
  `responder_stats`, declared with their contracts.
- `include/vtr/mdns/detail/responder_impl.hpp`: the bodies of `responder`'s setup,
  probing, announcing and record writing.
- `include/vtr/mdns/detail/responder_answer.hpp`: the bodies of `responder`'s handling of a
  received message: conflicts, tie-breaks, known answers, rate limits, deferred answers.

## Ownership, cancellation, allocation

The responder borrows its socket, timer service and a `buffer_pool`. `run()` takes one
lease for its receives when it starts and holds it until it ends, reusing it after each
message (a query is answered from it, into a send lease of its own), so the receive loop
never finds the pool dry; with no lease to be had at start `run()` returns at once,
counted in `responder_stats::no_buffer` (decision 0124: exhaustion is answered, never
waited out). A receive failure the socket throws gives the lease back as it unwinds: after
the failure's pause the next receive takes one again, and with none `run()` ends the same
way. Each send takes one lease, which the socket operation owns until it completes; an
answer it cannot get a buffer for is not sent (mDNS tolerates loss). A probe or
announcement that does not go out (no buffer, or the send fails) is not counted: it is
sent again at the next interval, so the name is never claimed without its probes having
been sent. `responder_stats::send_failures` counts the messages that did not go out.
`run(stop)` returns when `stop` is canceled, after sending goodbyes; every wait inside it
is canceled with it (a linked source). The codec reads and writes spans; names are fixed
255-byte buffers. Nothing allocates.

## Not supported

A record cache and browsing (the responder advertises, it does not look services up),
DNS-SD subtypes and unicast DNS domains, more than 8 services, multiple host names or
interfaces, more than 4 IPv6 addresses (the rest are not announced), name compression
(an instance name is written up to four times in a message; `set_services` sizes for
that), and in a rival's probe of the host name, records other than A and AAAA (the
tie-break compares those two types only).

## Limits and frames
- Fixed limits: names up to 255 bytes (`dns::max_name`), one hostname of 1 to
  `max_hostname` (50) bytes, so that a rename's `-N` fits the 63-byte label (a longer or
  empty one is refused, never cut: `run()` returns at once; `valid_hostname()` in
  `vtr/mdns/names.hpp`), one A record and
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
- **One planned answer.** A deferred answer (a truncated query, or a QU question answered
  late) is one slot. A second querier's plan merges into it; when the two would be
  answered at different unicast destinations, the merged answer goes by multicast (both
  queriers hear it; since 2026-12-11, review P9A-4: before, the second querier got
  nothing), and known-answer continuations no longer edit it.

## Verification

- `mdns_test`: a simulated three-host segment: probing, announcing, every query kind,
  rate limits, known answers, conflicts and renames, goodbyes, a dry pool; the codec's
  limits are its second source, `tests/mdns_codec_test.cpp`.
- `mdns6_test`: a dual-stack responder on the native stack, both families' records,
  conflicts, tie-break, goodbyes and unicast sources.
- `mdns_sd_test`: DNS-SD browse, enumeration, SRV and TXT, refusals, conflicts and
  renames of instances.
- The web-app twin (`m1_sim`) browses through its faults; the interop tests have Avahi
  and `dig` find the service and the name on the native stack and on io_uring sockets.
- `mdns_responder_fuzz` drives the responder; the codec is fuzzed in `dns`.
- Per-test evidence is in `tests/README.md`; the mutation specs are in
  `tests/mutations.json`, which holds only the IPv6 logic's and the hostname refusal's
  (`tests/README.md` says what was lost).

## Benchmarks

2026-12-07, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), clang 20
optimized (linux-clang), fastest of 5 runs at a 1-minute load average of 4.2 to 6.6 (the
machine is shared). Reproduce with `tools/bench/collect.py mdns_bench`.

| Benchmark | ns/op |
|---|---|
| write an A query for vtr.local | 11.0 |
| read a query (header, question) | 20.3 |
| write and read an A answer | 28.7 |
