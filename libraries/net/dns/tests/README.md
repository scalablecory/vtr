# dns tests

The evidence behind the Verification summary in `../README.md`. The mutations are in
`mutations.json` (`tools/mutate.py --spec libraries/net/dns/tests/mutations.json`).

## dns_test

`tests/dns_test.cpp`: scripted servers on the native stack over a simulated segment.

- Answers and caching to the TTL, CNAME chains, AAAA, TTL caps and TTL 0, eviction,
  negative caching with and without an SOA, no data.
- Server failover on SERVFAIL, REFUSED and truncation, failover from a lame server or a
  referral, timeouts with doubling waits and fresh IDs and random ports, cancellation,
  forged answers (another ID, question or port), an empty buffer pool.
- The TCP retry of a truncated answer (RFC 7766) against a scripted TCP server that
  answers (whole or a byte at a time), refuses, resets, stalls, sends a short or oversize
  length, ends early, truncates again or answers another ID; with no timer or buffer for
  it, cancellation and a dual-stack source.
- The stream source contract on the native stack; the socket source contract runs on the
  native stack here and on kernel sockets in `uring_test`.
- The parser's refusals and limits (question count and class, a CNAME of another class
  or running past its RDATA, a short SOA).
- `named_endpoint` over both families: over a dual-stack `udp6_socket` it asks for AAAA,
  falls back to A, and reaches an IPv4 server at its mapped address.

## dns_message_fuzz

`fuzz/message_fuzz.cpp` fuzzes the reader, a name round trip and `parse_response`,
seeded from `fuzz/corpus/`.

## A composition

`examples/sntp-tool` (at the repository root) polls an NTP server by name (`poll-name`,
kernel sockets; against dnsmasq in `ntp_interop_chrony`), with its simulated twin in
`sntp_sim` (native stack, fixed seeds, link faults).

## Equivalent mutants

The receive's wait when the pool has no buffer for the answer (`co_await wait_out(until,
stop)` before `co_return a` in the UDP attempt) survives: the send's own check, which
waits, fails first in practice (README, "Known hazards"). It is not in `mutations.json`.

## Mutations not in mutations.json

"No timer" for the TCP retry: arming a deadline cannot fail (decision 0093), so the
resolver has no timer-acquisition branch left to mutate.
