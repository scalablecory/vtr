# dns tests

The evidence behind the Verification summary in `../README.md`. The mutations are in
`mutations.json` (`tools/mutate.py --spec libraries/net/dns/tests/mutations.json`).

## dns_test

`tests/dns_test.cpp`: scripted servers on the native stack over a simulated segment.

- Answers and caching to the TTL, CNAME chains, AAAA, TTL caps and TTL 0, eviction,
  negative caching with and without an SOA, no data.
- Server failover on SERVFAIL, REFUSED and truncation, failover from a lame server or a
  referral, timeouts with doubling waits and fresh IDs and random ports, cancellation,
  forged answers (another ID, question or port).
- An address as the host, digits that are none, and `set_servers` and `flush` while a
  query is out.
- The TCP retry of a truncated answer (RFC 7766) against a scripted TCP server that
  answers (whole or a byte at a time), refuses, resets, stalls, sends a short or oversize
  length, ends early, truncates again or answers another ID; with no timer or buffer for
  it, cancellation and a dual-stack source.
- The stream source contract on the native stack; the socket source contract runs on the
  native stack here and on kernel sockets in `uring_test`.
- The parser's refusals and limits (question count and class, a CNAME of another class
  or running past its RDATA, a short SOA), a name of 127 labels, and one with as many
  pointers as it may have.
- `named_endpoint` over both families: over a dual-stack `udp6_socket` it asks for AAAA,
  falls back to A, and reaches an IPv4 server at its mapped address.

## dns_exhaustion_test

`tests/dns_exhaustion_test.cpp`: the buffers or the sockets are gone at each step of a
lookup (from the start, once the query has left, at the second server, at the TCP retry's
connect, write and read), or the stack itself ends a receive with `no_buffer_space`. Each
ends with `no_resources` at the simulated time it began, asks no further server and is
counted. A question that the stack refuses for want of room leaves when there is some,
also on `netstack` with a full card; it can be canceled meanwhile, and a card that stays
full is as a silent server. One free buffer is enough for a lookup. A last case makes
resolvers without naming their types, which is what GCC 14 refused.

## dns_sweep_test

`tests/dns_sweep_test.cpp`: a program that looks a name up again and again, 20 ms from its
servers, the first silent and the second answering over TCP alone. It is stopped at each 5
ms of a lookup (121 moments), and must end within a millisecond with every buffer, socket,
connection and frame back; the next lookups work. The same moments with `set_servers`. Each
frame refused; 1,000 forged answers a second; servers that fail for ever; servers at
addresses that none can have; three servers over a hundred rounds; a lookup an hour for a
year. Left out: a link that goes and comes back, of which the resolver keeps no state.

## dns_order_test, dns_words_test and dns_hosts_test

`tests/dns_order_test.cpp`: a resolver with `silent_last` on the native stack over a simulated
segment, with up to three scripted servers that die, fail, lose a packet and come back. What
each lookup costs in time and which server heard it: two lookups pay for a dead server, one
in five minutes tries it, and one of several at once. "No such name" from a server that
stands in is not remembered. `tests/dns_words_test.cpp`: the text of a name goes before the
lookup runs; limits against tokens; every outcome has a text of its own.
`tests/dns_hosts_test.cpp`: hosts files with comments, odd spaces, line ends and lines that are
none, each read from a heap copy of exactly its size; `known_here`'s order.

`tests/dns_edns_test.cpp`: the OPT record over UDP, with a socket for each question and with
shared ones, against a server that knows it, refuses it, says nothing to it, or says so late.

`tests/dns_question_stream_test.cpp`: the bytes of a stream's questions, and what a server
may do to it. `tests/dns_question_stream_model_test.cpp` runs 20,000 random scripts against
the slow model in `fuzz/stream_model.hpp`, and counts that each kind of answer came up.

## The fuzz targets

`fuzz/question_stream_fuzz.cpp` runs a script of questions and answers against the same model.
`fuzz/message_fuzz.cpp` fuzzes the reader, a name round trip and `parse_response`,
seeded from `fuzz/corpus/`. `fuzz/hosts_fuzz.cpp` fuzzes `find_in_hosts` and `known_here`,
seeded from `fuzz/hosts_corpus/`.

## dns_connect_dual_test and dns_happy_eyeballs_test

`tests/dns_connect_dual_test.cpp`: the dual-stack connector on the native stack over a
simulated segment. Its first cases ask a scripted server; the race's cases (RFC 8305)
use `timed_resolver`, whose AAAA and A answers come after set delays, and
`racing_streams`, the simulated connections with an address that drops SYNs, one that
completes late and one that throws, so each step of the race is checked at its exact
simulated time (the second attempt 250 ms after the first, IPv4 50 ms after A, the next
10 ms after a refusal). `counting_frames` as the connector's `Frames` counts the race's
frames. `tests/dns_happy_eyeballs_test.cpp` drives the decisions alone with the time
passed in: each order of answers, the delays, the sort and the interleaving, late
answers, the settings' ranges, RFC 6724's precedences and scopes. Mutations: the
`happy_eyeballs.hpp` and `detail/connect_impl.hpp` entries of `mutations.json`, all
killed.

## dns_connect_trace_test and dns_frames

`tests/dns_connect_trace_test.cpp` links throw-trace's capture (decision 0107) and races
two addresses with no network: a task the first attempt awaits throws, and its record's
awaited part is that task and the attempt and nothing more (the child's end link stops
the walk); or the second attempt's call throws in the attempt's own body, and its record
has no chain at the attempt (the group's store is not a wrapped boundary) but the
connect's and its awaiter's, from the connect's rethrow, with the attempt's resume
function among the machine frames. `dns_frames` (`tools/frames/frames.py check` on
`dns_connect_dual_test`, budgets in `frames.json`) holds the lookup's and the attempt's
own frames to their size with no async frame header, on linux-gcc and linux-clang.
Mutations: the `race.hpp` and `async_frame.hpp` entries of `mutations.json`, all killed.

## A composition

`examples/sntp-tool` (at the repository root) polls an NTP server by name (`poll-name`,
kernel sockets; against dnsmasq in `ntp_interop_chrony`), with its simulated twin in
`sntp_sim` (native stack, fixed seeds, link faults).

## Mutations not in mutations.json

"No timer" for the TCP retry: arming a deadline cannot fail (decision 0093), so the
resolver has no timer-acquisition branch left to mutate.
