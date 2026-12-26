# mdns tests

The evidence behind the Verification summary in `../README.md`. The mutations are in
`mutations.json` (`tools/mutate.py --spec libraries/net/mdns/tests/mutations.json`).

## mdns_test

`tests/mdns_test.cpp` on a simulated three-host segment: probe and announce counts, every
query kind, rate limiting, known-answer suppression, simultaneous-probe conflict and
rename, three hosts starting together with one name (five seeds), post-probe conflicts
and a defended late prober, NSEC answers, goodbyes, re-probe on link return, late address
assignment, and codec compression and pointer loops.

`tests/mdns_rerun_test.cpp`: `run` called again after a stop and after an exception, and
the hostnames that are refused, and a socket that refuses its TTL.
`tests/mdns_reach_test.cpp`: askers from off the subnet (another port, a QU question), and
an address that goes before the stop or comes back.

`tests/mdns_sweep_test.cpp`: at each 50 ms of a responder's life, alone and beside a host
with its name, a stop and a second run, another address, a link's return, or three seconds
without a buffer. A model of a neighbor's cache says what others believe after it. Also each
frame refused, 1,000 queries a second (one answer a second), and a rival for every name (a
name a second at most). Left out: a year of simulated time. The responder looks at its
addresses each second, 31 million steps, and has no other timer that comes again.

`mdns_frames` (ctest) holds the coroutine frames to `tests/frames.json`.

## mdns6_test

`tests/mdns6_test.cpp`, a dual-stack responder with IPv6 on the native stack: probes and
announcements on both groups with A and AAAA, IPv6-only and IPv4-only sets, the other
family's records as additional data, the NSEC bitmap, per-record known answers, per-kind
rate limits, AAAA and A conflicts in both states, types we do not own, the sorted
tie-break, goodbyes for a lost family (through the other family only) and at a stop
(through both), a changed set without a goodbye, and unicast
sources over both families (link-local answered, off-link ignored). An observer's
`probe_sent` is told of each probe sent, and not of one whose send found no buffer.

## mdns_sd_test

`tests/mdns_sd_test.cpp`, DNS-SD with three service slots: the probe and announcement
contents, the enumeration once per type, an empty TXT, `set_services` refusals (count,
label length and characters, types, TXT form and size), browse, enumeration, SRV and TXT
answers with their additional records and the PTR answer delay, the instance NSEC,
known-answer suppression (answers and additional records), the PTR rate limit, legacy
unicast TTLs, instance conflicts while probing and after (SRV port, SRV target, TXT; our
own data in another case is none), the SRV target following a host rename, the instance
tie-break, goodbyes, and a label holding dots. Also: two QU browses merged into one plan,
continuations from other hosts, probe answers inside the second and 250 ms apart, the
probe definition, answers planned while announcing, the tie-break with long TXT, the
conflict class and address size, SRV priority and weight, the TXT half-TTL rule and a
renamed label cut on a UTF-8 boundary.

## mdns_split_test

`tests/mdns_split_test.cpp`, 7 cases, each with an IPv4 responder and a dual-stack one:
eight services of some 3,500 bytes, heard by a neighbor that does not reassemble. No
message passes the MTU, each probe holds all the records proposed for the names it asks
about, and every record of an announcement, an answer (multicast and unicast) and a
goodbye arrives once. An asker on another port gets one message, with TC when answers are
missing. The longest TXT that is taken, to the byte, by the MTU and by the buffer; a small
MTU and small buffers; and one part of a probe or an announcement that is not sent.

## mdns_browse_test and mdns_heard_test

`tests/mdns_browse_test.cpp` drives `browse_table` as a driver does, waking only when
`next_due` says so, and fails when it is woken for nothing. It reads what the table asks
from its messages, and gives it a printer's: whole, in parts, backwards, with a goodbye,
moved, silent, cut at each byte. Strangers fill the places, from one address and from many.

`tests/mdns_heard_test.cpp` puts the table behind a responder's observer, on one socket of
the native stack, beside a second responder and a host that sends from another port.

## mdns_shared_test

`tests/shared_cable.hpp` has cables on virtual time whose computers run several programs
on port 5353, as a system lets them: a group's message reaches each, the sender too, a
unicast one the last that came. The other program is played by the messages that Avahi 0.8
was seen to send: the IPv4 address alone, as a defence and as a probe. One name on two links
is two responders whose observers agree; the test ends when they rename each other without
end, which would otherwise take all memory.

## Compositions and interop

The web-app twin (`m1_sim`) browses `_http._tcp` after each resolve through its faults.
The interop tests (`interop_linux_sockets`, `interop_linux_tap`, `interop_uefi`) have
Avahi's `avahi-browse -r` find and resolve the service, and resolve the name with `dig`
against both the native stack and io_uring sockets.

## Fuzzing

`mdns_responder_fuzz` drives the responder itself (it traps if `run()` does not end or a
buffer is not returned); `mdns_browse_fuzz` drives a `browse_table` through messages and
time (it traps on more places than allowed, a place that is not returned, a wakeup without
progress, and a question that cannot be read back); the codec's fuzz target
(`dns_message_fuzz`) is in the `dns` library.

## Mutations not in mutations.json

The mutation runs that proved these tests were kept in scratch specs, of which only the
IPv6 one survived; `mutations.json` holds the entries of it that still apply.

- The DNS-SD logic: 52 mutants, 51 killed and one equivalent, plus 15 for the cases
  listed last under `mdns_sd_test`, all killed. Their specs are lost; they are not
  reconstructed here.
- The IPv6 logic: one of its mutants was equivalent, and the record does not say which.
  Eight entries of that spec no longer match the code (the additional-data rule of RFC
  6762 6.2 and its NSEC-only case, answering on the query's family, per-record known
  answers, the per-kind and per-family rate limits, and, in `netstack`, the Neighbor
  Advertisement to an off-link solicitor); they need writing again against the current
  `responder.hpp` and `stack_ipv6.cpp`.
