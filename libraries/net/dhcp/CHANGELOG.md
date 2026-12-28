# Changelog: dhcp

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- Added: a host may follow what the client waits on (`wait_host`: optional
  `waiting(const wait&)` and `waited()`): an offer or an answer until its retransmission,
  or the conflict check's timer, each with the deadline of the timer armed; a state change
  ends it. A host without them costs nothing (decision 0244 amendment A4).
Usage guide unchanged: the guide's programs show no wait; a host that draws them is the
web host's.

- The usage guide's first program gets its address from dnsmasq on a TAP device
  (`dhcp_first`), and the second says there what it meets (`dhcp_watch`): a server that
  comes late, one without an address left, and one that changes its mind. The servers with
  bad manners are `dhcp_manners`, under "Testing your program".
- Both have their card, clock and Ctrl-C from `desk-board`, and show the network stack that
  they make. A TAP device that is taken down or deleted is waited for.

- Changed: `dhcp_cost` and its usage guide give the frame bytes with `VTR_ASYNC_FRAMES` (on
  in Linux's presets, `cmake/vtr.cmake`): each frame's header is 16 bytes larger.
- Added: a host may follow the exchange (`state_host`: an optional
  `state_changed(from, to, address)`, told of each change of the client's state after its
  bind or unbind, with the address the new state is about), so a log shows a lease's
  exchange as one operation (decision 0244). A host without it costs nothing; a state set
  again (a renewal sent again) is not a change.
- Usage guide unchanged: its hosts need no exchange to work, and the guide is another
  session's.
- Fixed: a stop between a REQUEST and its ACK left the address given to the client for the
  whole lease. `run` now waits for the answer, 4 s at most, and gives the address back;
  with `release_on_stop` false it ends at once, as before. The hazards "A stopped `run`
  may take seconds to end" and "A stop can leave a lease at the server" say what is left.
- Fixed: on a host that takes a link-local address while it has no lease
  (`broadcast_host`), the client's messages with ciaddr 0 left from that address once it
  was bound, against RFC 2131 4.1, and a server whose host drops datagrams from a source
  it has no route to (Linux's reverse-path filter) never saw the REQUEST: no lease came
  while the link-local address was held. With a socket that names its source
  (`unspecified_source`: the native stack's `send_from`) they leave from 0.0.0.0, on
  every host: INIT-REBOOT's REQUEST after the link returns also left from the lease it
  confirms on a host that is not a `broadcast_host`. A renewal still leaves from the
  lease. `unspecified_source` is now a concept of the socket alone
  (`unspecified_source<Socket>`). The usage guide's cost example now takes at most 1696
  bytes of frames at once with Clang (1616 before: the send's awaiter of either source),
  2328 with GCC as before; no call it shows changes.

- Added: a usage guide, `USAGE.md`, and its examples: a first address, why there is none,
  the address kept over a power cut, what can go wrong with it, a program's test on a
  simulated network, and the memory that the client takes. The README has the common shape.

- Hazards that were there before, and that the README now names:
  "A stop can leave a lease at the server",
  "The address-lost hook outlives the client",
  "A stored address costs a minute in another network",
  "Silence keeps an address in the wrong network" and
  "Whoever answers is believed".

- Added: `client::start_over`, for a machine that was carried to another network.

- Fixed: a stored address was erased when no server answered within a minute of the start,
  so a power cut that restarted the router too lost it. It stays until a server refuses it
  or another is bound, and DISCOVER asks for it.

- Fixed: a client stopped during the probes released nothing. It now lets the probes end
  and releases the address. New hazard: "A stopped `run` may take seconds to end".

- Fixed: a second `run` after a stop with an address asked no server until the old lease's
  T1. It starts as the first did.

- Fixed: with Clang, `run`'s frame held every state's frame side by side, 5.0 KB. The
  states share one block, as with GCC: 1.6 KB in all.

- Changed: `client_stats` counts `send_errors` and `unusable_acks`, and in `releases` only
  those that were sent. An exception out of `run` comes after the host's `unbind`.

- Fixed: a server that offers an address and refuses each request for it (DHCPNAK) was
  asked again without a pause, 12,500 broadcast DISCOVERs a second on a simulated network.
  The first NAK since an address was bound still starts over at once; from the second on
  the client waits, on the retransmission's backoff (4 s, doubling to 64 s).

- Fixed: the client configured an address that no host may have, if a server gave it one:
  127.0.0.1, or the network's own or its broadcast address under the mask sent (or under
  the /24 assumed without one). Such an offer or ACK, and one of 0/8, is now ignored. On a
  /31 and a /32 every address is taken.

- Changed: `link_changed(true)` during the initial delay starts discovery at once, as it
  does at any other time without a lease. It was kept until the delay's end, and the client
  then began twice.

- Added: `client::set_mac`, for a device that was replaced: the lease, which is the old
  hardware address's, is given up at once and discovery starts again.

- Fixed: a server's T1 (option 58) of 0 made the client renew without a pause, once a
  round trip. A T1 under `least_renewal_wait` (60 s), or under half of a lease shorter than
  120 s, now gets the default, as one out of order does. An ACK with a lease of 0 s is no
  lease: it is ignored, and a lease already held lasts to its own end. A lease that runs
  out while its address is probed is no longer configured for a moment.

- `dhcp::broadcast_host`: a host with `bool broadcast_replies()` has the BROADCAST flag
  (RFC 2131 4.1) set in the client's messages while it returns true, so a server's
  replies reach a host holding an IPv4 link-local address (decision 0112). Other hosts
  are unchanged.

- `request_fields::broadcast` defaults to false, the value the client always sent; the
  client no longer sets it in three places. A caller of `build` that wants the BROADCAST
  bit sets it.

- `build` wrote up to 344 octets into whatever span it was given (its comment said "at
  least 548"), and the client passed a pool buffer of any size. `max_request_size` (344)
  is the bound; `build` returns 0 and writes nothing below it, and the client counts
  `stats().send_short_buffer` (and `send_no_buffer` for an empty pool) and sends
  nothing (phase 13h A5).

- Decision 0093 (arming a timer cannot fail): `stats().timer_failures` and
  `stats().sends_suppressed` are removed, and with them the send suppression and the
  untimed-receive path; every wait is `io::pause_until`.
- Review P9A: an option 26 MTU from 68 up is the interface MTU as given, no longer raised
  to 576 (P9A-7, decided by Claude under the delegation; the clamp is the stack's); a
  renewal that changes nothing no longer flushes the ARP cache or announces the address
  again (P9A-8, `net::dhcp_host_adapter`); past four option 121 routes the most specific
  are kept, and `lease_info::routes_dropped` (16 bits, saturating) counts the others
  (P9A-14). TCP on a link under 576 now follows option 26 too, live connections
  included (the stack's `set_interface_mtu`; the hazard noted here before is gone).

- Long options (RFC 3396): every option is the concatenation of its instances, across the
  overloaded areas too. Two message-type options are now no message type (the last one
  was taken).
- Option 26 (interface MTU) and option 121 (classless static routes, RFC 3442) are
  requested and carried in `lease_info` (`mtu`, `routes`, `route_count`); with option 121,
  option 3 is ignored. The parameter request list is now 1, 121, 3, 6, 26, 51, 58, 59.

## 0.4.0 (2026-12-09, milestone M2)

- Preview: meets the [M2 definition](../../../plan/milestones.md#m2-definition); the M1c definition still holds. Moved to `libraries/net/` (decision 0024).
- Known hazards (README): a failure with the timer heap full; no lease storage by default.

## 0.3.0 (2026-12-08, milestone M1c)

- Preview: meets the [M1c definition](../../../plan/milestones.md#m1c-definition) (M1, hardened).

- Fix: a receive that failed while the timer heap was full returned at once, and each pass of the retry loop broadcast another DISCOVER. After such a failure nothing is sent until a wait is timed again (stat `sends_suppressed`).

- `config::initial_delay_max` (default zero): a random wait before the first DISCOVER (RFC 2131 4.4.1), for deployments that boot many machines together.

- `config::frames`: the client's coroutine frames come from this resource (default: the profile's).
- Fix: a receive that failed (empty buffer pool, socket error) ended the attempt at once, so the retry loops never suspended and spun the core. The client now waits out the attempt's time; failures are counted (`receive_no_buffer`, `receive_errors`).
- A deadline or wait that cannot be armed (timer heap full) is counted (`timer_failures`); the receive then waits for the next packet, and a failed wait yields (`io::pause_until`), so the client is never left spinning.
- Fix: the RFC 5227 conflict count was never reset, so one conflict per lease eventually rate-limited every later attempt. It restarts after a successful bind.

## 0.2.0 (2026-12-07, milestone M1b)

- Preview: meets the M1b release criteria ([milestones](../../../plan/milestones.md#m1b-definition)): standalone build, tests on GCC, Clang and ASan, example, benchmark, README, footprint gate.
- Option overload, RELEASE, INIT-REBOOT with lease storage, renewal after link return.
- Transaction IDs and delays from the entropy source.
- RFC 2131 compliance matrix; NAK to a renewal tested.

## 0.1.0 (2026-12-06, milestone M1)

- First version, on the M1 path.
