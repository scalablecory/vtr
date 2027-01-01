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
  `current_lease`, `configuration`, `stats`, `client_duid`, `first_mac`, `mode_changed`,
  `link_changed`, `start_over`; `config`, `lease`, `other_config`, `client_stats`,
  `state`.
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
- `start_over()`, for a machine that was carried to another network: the address goes, and
  the client solicits. Nothing is released, for the old server may be out of reach.
- When `run` stops bound, it removes the address and then sends a Release, up to four times,
  until the server's Reply, whatever its status (RFC 8415 18.2.7, 18.2.10.2). A server that
  answers ends `run` one round trip after the stop. With none it takes 12 to 18.5 s, which
  `config::release_limit` shortens; a second stop does not.
- A stop between a Request and its Reply first waits for the Reply, 1 s at most from when
  the Request was sent, and releases what it gives. A stop during a Decline (or the Release
  of an address that the host did not take) begins that anew, within the same limit.
- With `release_on_stop` false `run` ends at once. A `run` after a stop starts as the first
  did.
- A link that returns, or `start_over()`, ends a Decline or a Release that is under way
  while the client runs: its server may be on the link that was left.

### Errors
No failure of the network or of a server ends `run`: it goes on trying, and `client_stats`
counts what it met. An empty pool (`send_no_buffer`, `receive_no_buffer`), a pool of
buffers that are too short (`send_short_buffer`), a send that the socket refused
(`send_errors`) and a failed receive (`receive_errors`) each wait out the attempt's time,
so none becomes a loop. `no_addresses` counts the servers' answers without an address that
the client can use, and `ignored` every message that it passed over. `releases` counts
each Release that was sent, the repeated ones too. `parse` returns nullopt for what is no
server message: a value, because a peer chooses how often it comes.

An address that the host does not take (the stack's table is full, or IPv6 is off) is
released and not declined, for no neighbor uses it: `address_refused`. The client then
waits `failure_wait` and solicits again.

A refused coroutine frame leaves `run` as `out_of_space` (`no_space`), after the host's
`unbind` if an address was bound. No Release is sent then. `run` can be called again.

## Limits and frames
- One address; three DNS servers; Request tried 10 times, Decline and Release 4,
  Confirm for 10 s.
- The stack needs room for the address: size `stack_limits::ipv6_addresses` for the
  link-local, SLAAC's addresses and one more.
- One buffer lease per send or receive in flight; a send needs a buffer of at least
  `max_request_size` (310) bytes.
- Frames: from the client's `Frames` allocator (a template parameter, the default pool by
  default), every frame of the client. `dhcp6_test` "the client's coroutine frames all
  come from its Frames allocator" checks that none is left and none fell back.
- `run` has a small frame, and the states share one block of the largest state's size
  (decision 0040), with both compilers: 2.9 KB in all with Clang 20 -O2, 2.3 KB in GCC
  14's debug build, counted by `examples/dhcp6_cost.cpp`. The test `dhcp6_frames` holds
  each to `tests/frames.json`. Clang puts a frame that is awaited at once into its
  caller's (coro's `VTR_CORO_AWAIT_ELIDABLE`), so `run` awaits each state by name.

## Known hazards
- **A stop can take 20 seconds.** A server that is gone answers no Release, and `run` sends
  it for up to 18.5 s, after up to 1 s for an open Request. A program that must end sooner
  sets `config::release_limit`, before the client is made.
- **A server that hears no Release keeps the address** until its valid lifetime ends: when
  all four are lost, when `release_limit` ends them early, or when the Reply to the last
  Request was lost or came later than a stopped `run` waits for it.
- **A bound address is not yet a usable one.** The host's `bind` comes before DAD has
  ended. The address may be used when `current()` has left `checking`.
- **The router-flags hook outlives the client.** `net::report_router_flags` leaves the
  stack a pointer to the client. If the stack lives longer, call
  `set_router_flags_hook(nullptr, nullptr)` before the client goes.
- **Silence keeps an address in the wrong network.** A Confirm without an answer keeps the
  address (RFC 8415 18.2.3), also where the network is another one. A machine that moves
  calls `start_over()`.
- **Whoever answers is believed.** Without authentication, any host on the link can give
  this one an address and a name server.

## Not supported

Rapid Commit, Reconfigure (discarded) and authentication, IA_TA, prefix delegation
(IA_PD), more than one IA_NA or address, relays, Server Unicast, DUID-LLT and DUID-EN,
stored leases across restarts (the client always solicits), the domain search list
(option 24). More than `max_dns_servers` (3) DNS servers (the rest are dropped).

## Verification
`tests/dhcp6_test.cpp` (42 cases): scripted servers on the native stack over a simulated
segment and a raw router port sending advertisements. Bind and renew, the Solicit's timing
and backoff, preference, SOL_MAX_RT, ignored Advertises, DAD and Decline, an exhausted
Request, Renew to Rebind, expiry, NoBinding, withdrawal, a Reply without our IA, addresses
no host may be given, the information mode, flags arriving late, Confirm on link return,
`start_over`, Release, stops and reruns, an empty pool, short buffers, a full address
table, a network card that refuses, a socket whose every operation fails, and the frames,
whose sizes `dhcp6_frames` checks. `tests/dhcp6_sweep_test.cpp` (20 cases): a stop, a
link's return, `start_over` or an empty pool at each step of the client's time, a stop at
each 10 ms of a slow link, how long a stop waits for a Reply, each frame refused, a server
that insists on a used address, a year; and the Release and the Decline, lost, answered
late or not at all, interrupted, and limited. `tests/dhcp6_codec_test.cpp` (4 cases): what
`parse` refuses. `dhcp6_message_fuzz` fuzzes the parser and a build check. The examples
run each against its expected output: `dhcp6_first` and `dhcp6_watch` with dnsmasq on a
TAP device, the others on the simulated network. `netstack_ipv6_test` covers the stack's
side (`set_ipv6_address`, the flags). The mutation spec is `tests/mutations.json`.

## Benchmarks

2026-12-10, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), clang 20
optimized (linux-clang), fastest of 5 runs at a 1-minute load average of 0.9 to 1.1.
Reproduce with `tools/bench/collect.py dhcp6_bench`.

| Benchmark | ns/op |
|---|---|
| build Request | 16.6 |
| parse Reply | 53.1 |
