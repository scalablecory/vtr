# dhcp

Status: preview (0.4.0). Decisions 0021, 0022.

Names: target `vtr::dhcp`, include `<vtr/dhcp/...>`, namespace `vtr::dhcp`.

A DHCPv4 client (RFC 2131, options RFC 2132) and its message codec, for a machine whose
network stack is in the program. It gets an address, checks that nobody uses it, renews it
and gives it back. It is not a server, a relay or a DHCPv6 client (`dhcp6` is that).
[USAGE.md](USAGE.md) shows it in use.

- A client generic over any `io::datagram_socket` bound to port 68, any
  `io::timer_service`, a host that applies leases and probes addresses, an optional lease
  store and an allocator for its frames.
- Every state of RFC 2131: discovery, renewal at T1, rebinding at T2, expiry, and
  INIT-REBOOT for a stored address or a returned link.
- Address conflict detection before use (RFC 5227), and discovery again when another host
  takes the address.
- The interface MTU (option 26) and classless static routes (option 121, RFC 3442).
- Long options and options that continue in other fields (RFC 3396, option overload).

API, all in `vtr/dhcp/dhcp.hpp`:

- `dhcp::client<Socket, Timers, Host, Store, Frames>`: `run`, `current`, `lease`, `stats`,
  `link_changed`, `address_lost`, `start_over`, `set_mac`; `config`, `lease_info`,
  `client_stats`, `state`.
- The concepts it asks for: `dhcp_host` (`net::dhcp_host_adapter` is the native stack's),
  `broadcast_host`, `lease_store` (`stored_lease`, `no_lease_store`); and the optional
  ones a host may meet to follow the exchange: `state_host` (each change of state) and
  `wait_host` (what it waits on, `wait`: an offer, an answer or the conflict check's
  timer, with the deadline of the timer armed; decision 0244).
- The codec: `dhcp::parse`, `dhcp::build`, `message`, `request_fields`,
  `max_request_size`.

Untrusted input: DHCP messages from servers, fuzzed by its own target (`dhcp_message_fuzz`).
Footprint gate: `dhcp_footprint`.
Compliance matrices (`research/protocols/compliance/`): `rfc2131.md`, `rfc2132.md`, `rfc3396.md`, `rfc3442.md`, `rfc3927.md`, `rfc5227.md`.

## Files
- `include/vtr/dhcp/dhcp.hpp`: the messages, the concepts, the configuration and the
  client, declared with their contracts.
- `include/vtr/dhcp/detail/dhcp_impl.hpp`: the bodies of `parse`, `build` and the client's
  member functions.

## Ownership, cancellation, allocation
The client borrows the socket, the timer service, the host and the buffer pool, which must
outlive it, and keeps `config::hostname` as a pointer. It owns a copy of its `Store`. It
allocates nothing but its coroutine frames. `run(token)` returns when the token is
canceled; the client must live until it has.

### Getting an address
- INIT, SELECTING and REQUESTING retransmit on a backoff from 4 s to 64 s, with a random
  second more or less. `config::initial_delay_max` (default zero) waits a random time up
  to that long before the first DISCOVER (RFC 2131 4.4.1 asks for 1 to 10 s). Zero keeps
  the boot-to-ready target; set it where many machines boot together. A returning link
  ends it.
- Transaction IDs and jitter come from a generator keyed by `config::seed`, which has no
  default.
- An offer or an ACK with an address that no host may have is ignored: one in 0/8 or
  127/8, multicast, 255.255.255.255, and the network's own or its broadcast address under
  the mask sent, or under the /24 assumed without one (RFC 1122 3.2.1.3; not on a /31 or
  /32). The router is taken as sent: a wrong one acts like one that does not answer.
- The address is probed before use (RFC 5227 2.1.1): a random wait up to 1 s, three ARP
  probes 1 to 2 s apart, 2 s for late answers. On a conflict the client sends DECLINE and
  starts over after 10 s, or 60 s after ten conflicts in a row.
- A NAK restarts from INIT: the first since an address was bound at once, each further one
  after the same backoff, so a server that always refuses is not asked in a loop.
- A host that declares `bool broadcast_replies()` (`dhcp::broadcast_host`: one that may
  hold an IPv4 link-local address, decision 0112) has the BROADCAST flag set in what the
  client sends while it returns true; any other host's messages leave it clear.

### Keeping it
- BOUND, RENEWING (unicast to the server at T1), REBINDING (broadcast at T2), expiry: the
  interface is unconfigured, and discovery starts again.
- T1 and T2 default to 0.5 and 0.875 of the lease with a random fuzz. Values of the server
  out of order are replaced by the defaults, as is a T1 under `least_renewal_wait` (60 s)
  or, for a lease shorter than 120 s, under half of it. A lease of a few seconds is taken
  as sent and renewed at half of it; one that runs out before its address is probed is not
  used; one of 0 s is no lease, and its ACK is ignored.
- `address_lost()` drops a lease that another host took and starts over.
  `net::report_address_loss` wires it to the native stack.
- `link_changed(up)`: link loss keeps the lease; link return confirms it with INIT-REBOOT
  (NAK: back to INIT; no answer: the running lease is kept, RFC 2131 3.2) or, without a
  lease, restarts discovery at once.
- `set_mac(mac)`, for a device that was replaced. A server knows a client by its hardware
  address, so the lease belongs to the old one: it is given up inside the call, and
  discovery starts at once. It neither asks with INIT-REBOOT, which a server without a
  record of the client leaves unanswered (RFC 2131 4.3.2), nor wishes for the old address,
  which stays allocated to the old identity (4.3.1).
- `start_over()`, for a machine that was carried to another network: the address goes,
  stored copy included, and discovery starts at once, without a wish for the old address.
  Nothing is released, for the old server may be out of reach.
- When `run` stops holding a lease, it sends DHCPRELEASE and clears the store (unless
  `release_on_stop` is false), keeps the address for `release_linger` (100 ms) so the
  unicast can resolve, then unbinds. A stop during the probes lets them end first, which
  takes up to 7 s: a release is a unicast from the address (RFC 2131 4.4.4), and an
  unchecked address may not be used (RFC 5227 2.1). A stop between a REQUEST and its
  answer first waits for the answer, up to `initial_retransmit` (4 s) from when the
  REQUEST was sent; an ACK then goes through the probes to its release. With
  `release_on_stop` false it ends at once. A `run` after that starts as the first did.

### Keeping it over a restart
A `Store` (`load`, `save`, `clear`) makes the client start with INIT-REBOOT for the stored
address. It uses the address once the server has confirmed it and the probes are done.
After `request_attempts` requests without an answer (60 s) it starts from INIT, and asks
for that address in its DISCOVER (RFC 2131 4.4.1). The stored copy stays until a server
refuses the address or another is bound. `save` is called at each renewal too. The default
`no_lease_store` compiles the path out.

### Options
Every option is read as the concatenation of its instances, across the options field,
`file` and `sname` in that order (RFC 3396). Up to four classless static routes are kept,
the most specific ones, and the others counted in `lease_info::routes_dropped`: a dropped
route's traffic then follows a wider route or the default. With option 121, its default
route is the router and option 3 is ignored. `net::dhcp_host_adapter` applies the MTU and
the routes to the stack and removes them on unbind. A renewal that changes neither
address, prefix nor gateway leaves the stack's address alone: no ARP cache flush and no
new announcement (RFC 5227 2.3 announces a newly configured address).

An option 26 from 68 (RFC 2132 5.1, RFC 791's least link MTU) to the device's MTU is the
interface MTU as given, not raised to 576: 576 is the datagram that every host must
reassemble (RFC 1122 3.3.3), not a floor on links, and raising it would send datagrams
that the link cannot carry. The stack's UDP, ICMP and TCP follow it: new connections offer
and send within `mtu - 40`, live ones send within it at once
(`tcp::connection::set_link_mtu`). What a live connection already advertised as its MSS
cannot change (RFC 9293 3.7.1 sends it only in the SYN): a peer may still send segments
sized for the old MTU, which the link's router reports to it (RFC 1191).

### Errors
No failure of the network or of a server ends `run`: it goes on trying, and
`client_stats` counts what it met. An empty pool (`send_no_buffer`, `receive_no_buffer`),
a pool of buffers that are too short (`send_short_buffer`), a send that the socket refused
(`send_errors`) and a failed receive (`receive_errors`) each wait out the attempt's time,
so none becomes a loop. `unusable_acks` counts the ACKs that gave no lease. `ignored` also
counts what a server broadcasts to other clients while this one waits for an answer.
`releases` counts those that were sent. `parse` returns nullopt for what is no DHCP
message, and `build` 0 for a buffer that is too short: values, because a peer chooses how
often they come.

A refused coroutine frame leaves `run` as `out_of_space` (`no_space`), after the host's
`unbind` if an address was bound. No release is sent then. `run` can be called again.

## Limits and frames
- One lease, one gateway (option 121's default route, else the first router offered,
  decision 0022), four static routes, one name server.
- `request_attempts` (4) REQUESTs for an offer; retransmission from 4 s doubling to 64 s;
  at most `max_conflicts` (10) declines before the 60 s rate limit (RFC 5227 2.1.1). Two
  DISCOVERs are at most 65 s apart.
- One buffer lease per send or receive in flight. A send needs a pool buffer of at least
  `max_request_size` (344) octets: `build` writes nothing into a shorter one. The client
  tells servers that it takes messages of 1500 octets.
- Frames: from the client's `Frames` allocator (a template parameter, the default pool by
  default; the object a constructor argument), every frame of the client. `run` has a
  small one, and the states share one block of the largest state's size (decision 0040),
  with both compilers: 1.6 KB in all with Clang 20 -O2, 2.2 KB in GCC 14's debug build,
  counted by `examples/dhcp_cost.cpp`. The test `dhcp_frames` holds each to
  `tests/frames.json`. Clang puts a frame that is awaited at once into its caller's
  (coro's `VTR_CORO_AWAIT_ELIDABLE`), so `run` awaits each state by name.

## Known hazards
- **No lease storage by default.** `load()` of the default store returns nothing, so a
  reboot always starts with DISCOVER; a composition that wants INIT-REBOOT after a power
  cycle provides a store.
- **The address-lost hook outlives the client.** `net::report_address_loss` leaves the
  stack a pointer to the client. If the stack lives longer, call
  `set_address_lost_hook(nullptr, nullptr)` before the client goes.
- **A stored address costs a minute in another network.** A server that does not know the
  client says nothing to its request (RFC 2131 4.3.2), and the client waits 60 s for it.
- **Silence keeps an address in the wrong network.** A link return without an answer keeps
  the running lease (RFC 2131 3.2), also where the network is another one. A machine that
  moves calls `start_over()`.
- **A stopped `run` may take seconds to end.** Up to 7 s, when the stop comes during the
  probes and a release is due; up to 4 s for the answer to a REQUEST, and then the probes
  if it is an ACK. The client must live until then.
- **A stop can leave a lease at the server.** An ACK that is lost, or comes later than a
  stopped `run` waits for it, gives an address that nobody releases. Nor does a release
  arrive if the server's link address takes longer than `release_linger` (100 ms) to
  resolve. The address stays the client's until the lease ends: asked again, a server
  gives it the same one (RFC 2131 4.3.1).
- **Whoever answers is believed.** DHCP has no authentication: any host on the link can
  give this one an address, a router and a name server.

## Not supported

INFORM (no static configuration in M1, decision 0022), relays' giaddr, more than one
interface, DHCPv6, authentication (RFC 3118). More than `max_static_routes` (4) routes of
option 121. Only the first name server of a lease is kept, and only the first router. The
hostname is sent when an address is asked for or confirmed, and not in a renewal.

## Verification
`dhcp_test` runs the client against scripted servers on a simulated segment, in five
files: `tests/dhcp_test.cpp` (53 cases: the codec, binding and renewal, silence, NAK,
conflicts, expiry, release, INIT-REBOOT, link return, options, buffers and frames),
`tests/dhcp_refusal_test.cpp` (34 cases: a server that refuses once or always, or is away
(the DISCOVER's and a stored address's REQUEST's waits), addresses no host may have, a
network card that refuses its messages, stops, reruns and `start_over`),
`tests/dhcp_sweep_test.cpp` (19 cases: a stop, a link's return, a lost address or an empty
pool at each quarter of a second, a stop at each 10 ms of a slow link, how long a stop
waits for an answer, each frame refused, a stranger's replies, a year),
`tests/dhcp_lease_times_test.cpp` (12 cases: T1, short leases, a host told each state
change once, a renewal sent again being none, the waits a host is told with their
deadlines, and that the end of a lease ends its connections) and
`tests/dhcp_readdress_test.cpp` (4 cases: another hardware address). `dhcp_frames` checks
the frames' sizes in that binary. `dhcp_message_fuzz` fuzzes the parser and a build and
parse round trip. The examples run each against its expected output: `dhcp_first` and
`dhcp_watch` with dnsmasq on a TAP device, the others on the simulated network. The TAP
integration test in `examples/web-app` takes a lease from dnsmasq too. The mutation spec
is `tests/mutations.json`.

## Benchmarks

2026-12-07, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), clang 20
optimized (linux-clang), fastest of 5 runs at a 1-minute load average of 4.2 to 6.6 (the
machine is shared). Reproduce with `tools/bench/collect.py dhcp_bench`.

| Benchmark | ns/op |
|---|---|
| build REQUEST | 25.1 |
| parse message | 27.3 |
