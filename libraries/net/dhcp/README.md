# dhcp

Status: preview (0.4.0). Decisions 0021, 0022.

DHCPv4 client (RFC 2131, options RFC 2132) in `vtr/dhcp/dhcp.hpp`: message codec (with
option overload into `file` and `sname`), and `dhcp::client<Socket, Timers, Host, Store>`
generic over any `io::datagram_socket` bound to port 68, any `io::timer_service`, a
`dhcp_host` that applies leases and probes addresses (`net::dhcp_host_adapter` for the
native stack), and an optional `lease_store`. A host that declares
`bool broadcast_replies()` (`dhcp::broadcast_host`: one that may hold an IPv4 link-local
address, decision 0112) has the BROADCAST flag set in what the client sends while it
returns true; any other host's messages leave it clear.

States: INIT, SELECTING, REQUESTING, address probe (RFC 5227 2.1.1: a random wait up to 1
s, three ARP probes 1-2 s apart, 2 s for late answers; DECLINE on conflict, 10 s back-off,
60 s after ten conflicts), BOUND, RENEWING (unicast to the server at T1), REBINDING
(broadcast at T2), expiry (interface unconfigured, back to INIT), and INIT-REBOOT /
REBOOTING (RFC 2131 3.2) to confirm a known address. Retransmission backs off
exponentially from 4 s to 64 s with +/-1 s jitter. A NAK restarts from INIT: the first
since an address was bound at once, each further one after the same backoff, so a server
that always refuses is not asked in a loop. An offer or an ACK with an address that no
host may have is ignored: one in 0/8 or 127/8, multicast, 255.255.255.255, and the
network's own or its broadcast address under the mask sent, or under the /24 assumed
without one (RFC 1122 3.2.1.3; not on a /31 or /32). The router is taken as sent: a wrong
one acts like one that does not answer. Transaction IDs and jitter come from a generator
keyed by `config::seed` (no default). T1 and T2 default to 0.5 and 0.875 of the lease with
a random fuzz, and server values out of order are replaced by the defaults, as is a T1
under `least_renewal_wait` (60 s) or, for a lease shorter than 120 s, under half of it. A
lease of a few seconds is taken as sent and renewed at half of it; one that runs out
before its address is probed is not used; one of 0 s is no lease, and its ACK is ignored.
`address_lost()` (wired to the stack's address-lost hook with `net::report_address_loss`)
drops a lease another host took and starts over. Requirement-level status:
`research/protocols/compliance/rfc2131.md`, `rfc2132.md`, `rfc3396.md`, `rfc3442.md`,
`rfc3927.md` (the BROADCAST flag a link-local host asks for) and `rfc5227.md`.

- **Options:** every option is read as the concatenation of its instances, across the
  options field, `file` and `sname` in that order (RFC 3396). The lease carries the
  interface MTU (option 26) and up to four classless static routes (option 121, RFC 3442):
  past four, the most specific are kept and the others counted in
  `lease_info::routes_dropped` (a dropped route's traffic then follows a wider route or the
  default). With option 121, its default route is the router and option 3 is ignored.
  `net::dhcp_host_adapter` applies both to the stack (`set_interface_mtu`, `set_routes`)
  and removes them on unbind. A renewal that changes neither address, prefix nor gateway
  leaves the stack's address alone: no ARP cache flush and no new announcement (RFC 5227
  2.3 announces a newly configured address).
- **Option 26 below 576** (decided by Claude under the delegation, 2026-12-11, review
  P9A-7): a value from 68 (RFC 2132 5.1, RFC 791's least link MTU) to the device's MTU is
  the interface MTU as given, not raised to 576: 576 is the datagram every host must
  reassemble (RFC 1122 3.3.3), not a floor on links, and raising it would send datagrams
  the link cannot carry. The stack's own UDP and ICMP sizes follow it, and so does TCP:
  new connections offer and send within `mtu - 40`, live ones send within it at once
  (`tcp::connection::set_link_mtu`, which has no 536 floor: the floor guards against a
  forged ICMP message, not the host's own link). What a live connection already advertised
  as its MSS cannot change (RFC 9293 3.7.1 sends it only in the SYN): a peer may still send
  segments sized for the old MTU, which the link's router reports to it (RFC 1191).

- **Initial delay:** `config::initial_delay_max` (default zero) waits a random time up to
  that long before the first DISCOVER (RFC 2131 4.4.1 asks for 1 to 10 s). Zero keeps the
  boot-to-ready target; set it where many machines boot together. A returning link ends it.
- **Lease storage:** a `Store` (`load`, `save`, `clear`) makes the client start with
  INIT-REBOOT for the stored address. The default `no_lease_store` compiles that path out.
  The TAP composition keeps the lease in a file (`--lease-file`); the bootable image has no
  storage.
- **Link state:** `link_changed(up)` from the composition. Link loss keeps the lease; link
  return confirms it with INIT-REBOOT (NAK: back to INIT; no answer: the running lease is
  kept, RFC 2131 3.2) or, without a lease, restarts discovery at once.
- **Another hardware address:** `set_mac(mac)`, for a device that was replaced. A server
  knows a client by it, so the lease belongs to the old one: it is given up inside the
  call, and discovery starts at once. It neither asks with INIT-REBOOT, which a server
  without a record of the client leaves unanswered (RFC 2131 4.3.2), nor wishes for the
  old address, which stays allocated to the old identity (4.3.1).
- **Stop:** `run(token)` returns when the token is canceled. Holding a lease, it sends
  DHCPRELEASE (unless `release_on_stop` is false), keeps the address for
  `release_linger` (100 ms) so the unicast can resolve, then unbinds.

Example: `examples/dhcp_example.cpp` (the codec: a DISCOVER built and parsed).

Untrusted input: DHCP messages from servers, fuzzed by its own target (`dhcp_message_fuzz`)
Footprint gate: `dhcp_footprint`

## Not supported

INFORM (no static configuration in M1, decision 0022), relays' giaddr, more than one
interface, DHCPv6. More than `max_static_routes` (4) routes of option 121 (the most
specific are kept, the rest counted in `lease_info::routes_dropped`).

## Ownership, cancellation, allocation
The client borrows the socket, timer service, host and buffer pool, and owns its `Store`
value. No allocation.

## Limits and frames
- Fixed limits: one lease, one gateway (option 121's default route, else the first router
  offered, decision 0022), four static routes;
  REQUESTs tried `request_attempts` times (4); retransmission
  from 4 s doubling to 64 s; at most `max_conflicts` (10) declines before the 60 s rate
  limit (RFC 5227 2.1.1).
- Allocation: none. One buffer lease per send or receive in flight. A send needs a pool
  buffer of at least `max_request_size` (344) octets: `build` writes nothing into a
  shorter one, and the client counts `stats().send_short_buffer` and sends nothing.
- Frames: from the client's `Frames` allocator (a template parameter, the default pool by
  default; the object a constructor argument), every frame of the client. At most 5 are
  live at once with GCC 14 (the largest 752 bytes). Clang 20 -O2 elides every frame the
  client awaits at once into its caller's (coro's `VTR_CORO_AWAIT_ELIDABLE`): `run`
  awaited at once takes none from the allocator, all of it in the awaiting frame;
  `dhcp_test` "the client's coroutine frames all come from its Frames allocator" checks
  the bound of 5.

## Known hazards
- **No lease storage by default.** `load()` of the default store returns nothing, so a
  reboot always starts with DISCOVER; a composition that wants INIT-REBOOT after a power
  cycle provides a store.

## Verification
`tests/dhcp_test.cpp`: a scripted server on a simulated segment, covering bind and
renewal, silence with backoff, NAK, address conflict and DECLINE, lease expiry after
server loss, RELEASE on stop, INIT-REBOOT from storage (ACK and NAK), link return (ACK,
NAK, silence), and option overload. `tests/dhcp_readdress_test.cpp`: another hardware
address, before a run and while bound, with a server that keeps records and is silent to a
client it does not know, or sends it a NAK. `tests/dhcp_lease_times_test.cpp`: T1 and
leases too short to work with, zero included, and that a lease ended by a NAK or by its
time ends the connections from its address. `tests/dhcp_refusal_test.cpp`: a server that
refuses once or always, and offers, ACKs and renewals with an address no host may have.
`fuzz/message_fuzz.cpp` (`dhcp_message_fuzz`) fuzzes the parser and a build/parse round
trip, seeded from `fuzz/corpus/`. The TAP integration test in `examples/web-app` takes a
lease from dnsmasq. Buffer bounds: "the longest message build writes is max_request_size",
"build into a buffer shorter than max_request_size writes nothing" and "a pool of buffers
too short for a message sends nothing, paced". Mutations: `tests/mutations.json`
(`tools/mutate.py --spec`), each killed.

## Benchmarks

2026-12-07, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), clang 20
optimized (linux-clang), fastest of 5 runs at a 1-minute load average of 4.2 to 6.6 (the
machine is shared). Reproduce with `tools/bench/collect.py dhcp_bench`.

| Benchmark | ns/op |
|---|---|
| build REQUEST | 25.1 |
| parse message | 27.3 |
