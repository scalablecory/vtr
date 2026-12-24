# dhcp6

Status: preview (0.1.0). Decision 0043.

Names: target `vtr::dhcp6`, include `<vtr/dhcp6/...>`, namespace `vtr::dhcp6`.

A DHCPv6 client (RFC 8415) and its message codec, for a machine whose network stack is in
the program. It gets one address, or the name servers alone, as the router's
advertisements say. It is not a server or a relay, and does not make addresses from a
router's prefix, which the stack does. [USAGE.md](USAGE.md) shows it in use.

- A client generic over any `io::datagram_socket` with IPv6 endpoints bound to port 546,
  any `io::timer_service`, a host that reports the router's flags and applies the
  address, and an allocator for its frames.
- Managed mode: the exchange for one non-temporary address (IA_NA), with duplicate
  address detection before use, renewal, rebinding, expiry and Confirm on a returned link.
- Information mode: the DNS servers alone, asked for again after the refresh time.
- Retransmission and rate limits of RFC 8415 14.1 and 15.

API, all in `vtr/dhcp6/dhcp6.hpp`:

- `dhcp6::client<Socket, Timers, Host, Frames>`: `run`, `current`, `bound`,
  `current_lease`, `configuration`, `stats`, `client_duid`, `mode_changed`,
  `link_changed`; `config`, `lease`, `other_config`, `client_stats`, `state`.
- The concept it asks for: `dhcp6_host` (`net::dhcp6_host_adapter` is the native stack's,
  and `net::report_router_flags` wakes the client when a flag changes).
- The codec: `dhcp6::parse`, `dhcp6::build`, `message`, `request_fields`, `duid`,
  `max_request_size`.

Untrusted input: DHCPv6 messages from servers, fuzzed by its own target (`dhcp6_message_fuzz`).
Footprint gate: `dhcp6_footprint`.
Compliance matrices (`research/protocols/compliance/`): `rfc8415.md`.

## Files
- `include/vtr/dhcp6/dhcp6.hpp`: the messages, the host's concept, the configuration and
  the client, declared with their contracts.
- `include/vtr/dhcp6/detail/dhcp6_impl.hpp`: the bodies of `parse`, `build` and the
  client's member functions.

## Ownership, cancellation, allocation
The client borrows the socket, the timer service, the host and the buffer pool, which must
outlive it. It allocates nothing but its coroutine frames. `run(token)` returns when the
token is canceled; the client must live until it has.

The last router advertisement chooses the mode (RFC 4861 4.2; decision 0043).
`net::report_router_flags(stack, client)` wakes the client when a flag changes; a bound
client keeps its lease until it ends. With neither flag nothing is sent.

### Managed (M)
- Solicit after a random wait up to 1 s; Advertises are collected for the first RT and the
  highest preference chosen, 255 taken at once. Then Request, at most 10 times.
- One IA_NA, one address: its first that a host may be given, so not the unspecified,
  loopback, an IPv4-mapped, multicast or link-local one. An Advertise with none is
  ignored.
- The host is given the address (`bind`) tentative, and DAD's verdict is read `dad_wait`
  (2 s) later, then every `dad_poll` (250 ms) while the host still has it tentative
  (`dhcp6_host::tentative`). In use: a Decline and `failure_wait` (10 s) before soliciting
  again.
- Bound: Renew to the server at T1, Rebind at T2, the address removed at the end of its
  valid lifetime. T1 and T2 of 0 are 0.5 and 0.8 of the preferred lifetime, at least 1 s
  (RFC 8415 14.2: never at once).
- NoBinding to a Renew sends a Request; a Reply without our IA is waited out as if none
  had come (18.2.10.1); an address given a valid lifetime of 0 is removed.

### Other only (O)
Information-request for DNS servers, repeated after the refresh time (86400 s by default,
at least 600 s).

### Retransmission and identity
Retransmission follows RFC 8415 15 (RAND in [-0.1, 0.1], the first Solicit's above 0) with
SOL_MAX_RT and INF_MAX_RT taken from servers (60 to 86400 s; 3600 s by default, so a
client may take an hour to find a server that was away for long). Transaction IDs and
jitter come from a generator keyed by `config::seed` (no default). The DUID is DUID-LL
from the MAC (RFC 8415 11.4); the IAID is `config::iaid` (1). Transmissions are rate
limited (RFC 8415 14.1): a token bucket of `config::rate_limit` (20) per
`config::rate_window` (20 s); one over it is not sent (`stats().rate_limited`).

### Link state and stop
- `link_changed(up)`: on return a bound client sends a Confirm (NotOnLink removes the
  address; no answer keeps it, RFC 8415 18.2.3); an unbound one starts over.
- When `run` stops bound, it sends a Release (unless `release_on_stop` is false), waits
  `release_linger` (100 ms), and removes the address.

### Errors
No failure of the network or of a server ends `run`: it goes on trying, and
`client_stats` counts what it met. An empty pool (`receive_no_buffer`) and a failed
receive (`receive_errors`) wait out the attempt's time, so neither becomes a loop. Not
counted: a send that found no buffer or that the socket refused, and a Reply to a Request
that gives no address. `ignored` counts every message that the client could not use, a
server's that has no address left included. `releases` counts the attempt: also a release
that found no buffer or was not sent. `parse` returns nullopt for what is no server
message: a value, because a peer chooses how often it comes.

A refused coroutine frame leaves `run` as `out_of_space` (`no_space`). An address that was
bound then stays configured: call the host's `unbind`.

## Limits and frames
- One address; three DNS servers; Request tried 10 times, Decline 4, Confirm for 10 s.
- One buffer lease per send or receive in flight; a send needs a buffer of at least
  `max_request_size` (310) bytes.
- Frames: from the client's `Frames` allocator (a template parameter, the default pool by
  default), every frame of the client. `dhcp6_test` "the client's coroutine frames all
  come from its Frames allocator" checks that none is left and none fell back.
- GCC's debug build has at most about 7 KB of frames at once: the run loop's states share
  one block. An optimized Clang 20 elides them into `run`'s frame side by side, which
  takes about 30 KB for as long as the client runs. `examples/dhcp6_cost.cpp` counts both.

## Known hazards
- **An address the table cannot hold is declined.** The host reports an address DAD
  marked duplicate or that could not be added (the stack's address table full) as in
  use, so the client declines it; a table too small for the lease declines every address
  a server offers. Size `stack_limits::ipv6_addresses` for the link-local, SLAAC's
  addresses and one more.
- **Release is sent once.** The client is stopping; a lost Release leaves the binding on
  the server until its valid lifetime ends.
- **A bound address is not yet a usable one.** The host's `bind` comes before DAD has
  ended. The address may be used when `current()` has left `checking`.
- **The router-flags hook outlives the client.** `net::report_router_flags` leaves the
  stack a pointer to the client. If the stack lives longer, call
  `set_router_flags_hook(nullptr, nullptr)` before the client goes.
- **Silence keeps an address in the wrong network.** A Confirm without an answer keeps the
  address (RFC 8415 18.2.3), also where the network is another one. A machine that moves
  needs a new client (`examples/dhcp6_moved.cpp`).
- **Another address in a renewal is bound unchecked.** When a server answers the Request
  after NoBinding with another address, the client goes on as `bound` while the host has
  it tentative, and does not read DAD's verdict.
- **Clang's frame is 30 KB.** See "Limits and frames".
- **Whoever answers is believed.** Without authentication, any host on the link can give
  this one an address and a name server.

## Not supported

Rapid Commit, Reconfigure (discarded) and authentication, IA_TA, prefix delegation
(IA_PD), more than one IA_NA or address, relays, Server Unicast, DUID-LLT and DUID-EN,
stored leases across restarts (the client always solicits), the domain search list
(option 24). More than `max_dns_servers` (3) DNS servers (the rest are dropped).

## Verification
`tests/dhcp6_test.cpp` (33 cases): scripted servers on the native stack over a simulated
segment and a raw router port sending advertisements. Bind and renew, the Solicit's timing
and backoff, preference, SOL_MAX_RT, ignored Advertises, DAD and Decline, an exhausted
Request, Renew to Rebind, expiry, NoBinding, withdrawal, a Reply without our IA, addresses
no host may be given, the information mode, flags arriving late, Confirm on link return,
Release, an empty pool, a socket whose every operation fails, the codec's rules, and the
frames. `dhcp6_message_fuzz` fuzzes the parser and a build check. The examples run on the
simulated network, each against its expected output. `netstack_ipv6_test` covers the
stack's side (`set_ipv6_address`, the flags). The mutation spec is `tests/mutations.json`.

## Benchmarks

2026-12-10, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), clang 20
optimized (linux-clang), fastest of 5 runs at a 1-minute load average of 0.9 to 1.1.
Reproduce with `tools/bench/collect.py dhcp6_bench`.

| Benchmark | ns/op |
|---|---|
| build Request | 16.6 |
| parse Reply | 53.1 |
