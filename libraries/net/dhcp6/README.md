# dhcp6

Status: preview (0.1.0). Decision 0043.

DHCPv6 client (RFC 8415) in `vtr/dhcp6/dhcp6.hpp`: message codec, and
`dhcp6::client<Socket, Timers, Host, Frames>` generic over any `io::datagram_socket` with
IPv6 endpoints bound to port 546 (`net::udp6_socket`), any `io::timer_service`, and a
`dhcp6_host` that reports the router advertisements' flags, applies and removes the
leased address and takes the DNS servers (`net::dhcp6_host_adapter` for the native
stack). Requirement-level status: `research/protocols/compliance/rfc8415.md`.

Two modes, chosen by the last router advertisement (RFC 4861 4.2; decision 0043):

- **Managed (M):** Solicit (a random wait up to 1 s; Advertises collected for the first RT,
  the highest preference chosen, 255 taken at once), Request (REQ_MAX_RC 10), the address
  added tentative and DAD's verdict read `dad_wait` (2 s) later, then every `dad_poll`
  (250 ms) while the host still has it tentative (`dhcp6_host::tentative`): in use, a
  Decline and `failure_wait` (10 s) before soliciting again. Bound: Renew to the server
  at T1, Rebind at T2, the address removed at the end of its valid lifetime. T1 and T2 of
  0 are 0.5 and 0.8 of the preferred lifetime, at least 1 s (RFC 8415 14.2: never at
  once). NoBinding to a Renew sends a Request; an address given a valid lifetime of 0 is
  removed. One IA_NA, one address.
- **Other only (O):** Information-request for DNS servers, repeated after the refresh
  time (86400 s by default, at least 600 s).
- **Neither:** nothing is sent. `net::report_router_flags(stack, client)` wakes the client
  when a flag changes; a bound client keeps its lease until it ends.

Retransmission follows RFC 8415 15 (RAND in [-0.1, 0.1], the first Solicit's above 0)
with SOL_MAX_RT and INF_MAX_RT taken from servers (60 to 86400 s). Transaction IDs and
jitter come from a generator keyed by `config::seed` (no default). The DUID is DUID-LL
from the MAC (RFC 8415 11.4); the IAID is `config::iaid` (1). Transmissions are rate
limited (RFC 8415 14.1): a token bucket of `config::rate_limit` (20) per
`config::rate_window` (20 s); one over it is not sent (`stats().rate_limited`).

- **Link state:** `link_changed(up)`. On return a bound client sends a Confirm (NotOnLink
  removes the address; no answer keeps it, RFC 8415 18.2.3); an unbound one starts over.
- **Stop:** `run(token)` returns when the token is canceled. Bound, it sends a Release
  (unless `release_on_stop` is false), waits `release_linger` (100 ms), and removes the
  address.

Example: `examples/dhcp6_example.cpp` (the codec: a Solicit built, an Advertise parsed).

Untrusted input: DHCPv6 messages from servers, fuzzed by its own target (`dhcp6_message_fuzz`)
Footprint gate: `dhcp6_footprint`

## Not supported

Rapid Commit, Reconfigure (discarded) and authentication, IA_TA, prefix delegation
(IA_PD), more than one IA_NA or address, relays, Server Unicast, DUID-LLT and DUID-EN,
stored leases across restarts (the client always solicits), the domain search list
(option 24). More than `max_dns_servers` (3) DNS servers (the rest are dropped).

## Ownership, cancellation, allocation
The client borrows the socket, timer service, host and buffer pool. No allocation.

## Limits and frames
- Fixed limits: one address; three DNS servers; Request tried 10 times, Decline 4,
  Confirm for 10 s.
- Allocation: none. One buffer lease per send or receive in flight; a send needs a buffer
  of at least `max_request_size` (310) bytes.
- Frames: from the client's `Frames` allocator (a template parameter, the default pool by
  default), every frame of the client; the run loop's states share one block.
  `dhcp6_test` "the client's coroutine frames all come from its Frames allocator" checks
  none is left and none fell back.

## Known hazards
- **A failure with the timer heap full.** As in `dhcp`: a retry after a failed receive
  then yields instead of sleeping, and sends nothing meanwhile (`sends_suppressed`). A
  receive whose deadline cannot be armed is a failure of the attempt, waited out the same
  way. With a timer service that cannot yield either (no `yield()`), nothing could
  suspend: `run` returns and `stalled()` is true, rather than spin the core.
- **An address the table cannot hold is declined.** The host reports an address DAD
  marked duplicate or that could not be added (the stack's address table full) as in
  use, so the client declines it; a table too small for the lease declines every address
  a server offers. Size `stack_limits::ipv6_addresses` for the link-local, SLAAC's
  addresses and one more.
- **Release is sent once.** The client is stopping; a lost Release leaves the binding on
  the server until its valid lifetime ends.

## Verification
`tests/dhcp6_test.cpp`: scripted servers on the native stack over a simulated segment and
a raw router port sending advertisements. Bind and renew, the Solicit's timing and
backoff, preference, SOL_MAX_RT, ignored Advertises, DAD and Decline, an exhausted Request,
Renew to Rebind, expiry, NoBinding, withdrawal, the information mode and its refresh,
flags arriving late, Confirm on link return, Release, an empty buffer pool, the codec's
rules, and the frames. Each rule's mutation is killed (`build/dhcp6-mut.json` lists
them). `fuzz/message_fuzz.cpp` (`dhcp6_message_fuzz`) fuzzes the parser and a build
check, seeded from `fuzz/corpus/`. `netstack_ipv6_test` covers the stack's side
(`set_ipv6_address`, the flags).

## Benchmarks

2026-12-10, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), clang 20
optimized (linux-clang), fastest of 5 runs at a 1-minute load average of 0.9 to 1.1.
Reproduce with `tools/bench/collect.py dhcp6_bench`.

| Benchmark | ns/op |
|---|---|
| build Request | 16.6 |
| parse Reply | 53.1 |
