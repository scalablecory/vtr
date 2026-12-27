# Changelog: dhcp6

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- The usage guide's first program gets its address from dnsmasq on a TAP device
  (`dhcp6_first`), and the second says there what it meets (`dhcp6_watch`): a router that
  comes late, a server without an address left, and a network with other addresses. The
  servers with bad manners are `dhcp6_manners`, under "Testing your program".
- Both have their card, clock and Ctrl-C from `desk-board`, and show the network stack that
  they make. A TAP device that is taken down or deleted is waited for.

- Changed: `dhcp6_cost` and its usage guide give the frame bytes with `VTR_ASYNC_FRAMES` (on
  in the Linux development presets, `cmake/vtr.cmake`): each frame's header is 16 bytes
  larger.
- `client::first_mac`: the DUID of a client that was made before its card had an address.
Usage guide unchanged: its machines have their address from the start.

- Fixed: the Release went out once, with the address still on the interface. The address now
  leaves first, and the Release is sent up to four times, until the Reply (RFC 8415 18.2.7);
  so is the Release of an address that the host did not take. A stop with a server that is
  gone therefore takes up to 18.5 s. `config::release_limit` (20 s), which shortens it,
  replaces `config::release_linger`. New: `state::returning`. `client_stats::releases`
  counts the repeated ones. The hazard "Release is sent once" is gone; "A stop can take 20
  seconds" and "A server that hears no Release keeps the address" are new.

- Fixed: a stop cut a Decline short, and a change of the router's flags did too.

- Fixed: a stop between a Request and its Reply left the address given to the client for
  its valid lifetime. `run` now waits for the Reply, 1 s at most, and releases the address;
  with `release_on_stop` false it ends at once, as before.

- Added: a usage guide, `USAGE.md`, and its examples: a first address, the name servers
  alone, why there is no address, what can go wrong with one, a program's test on a
  simulated network, and the memory that the client takes. The README has the common shape.

- Hazards that were there before, and that the README now names:
  "A bound address is not yet a usable one",
  "The router-flags hook outlives the client",
  "Silence keeps an address in the wrong network" and
  "Whoever answers is believed".

- Added: `client::start_over`, for a machine that was carried to another network.

- Fixed: another address in the Reply to a Request after NoBinding was bound without the
  duplicate check, and the old one stayed on the host.

- Fixed: an address that the host had no room for was declined to the server as if a
  neighbor used it, and so was each further one. It is released instead, and counted
  (`address_refused`). The hazard "An address the table cannot hold is declined" is gone.

- Fixed: with Clang, `run`'s frame held every state's frame side by side, 30 KB. The states
  share one block, as with GCC, and hold one received message each: 3.3 KB in all, and 2.5
  KB with GCC, which had 7 KB.

- Changed: `client_stats` counts `send_no_buffer`, `send_short_buffer`, `send_errors` and
  `no_addresses`, and in `releases` only those that were sent. An exception out of `run`
  comes after the host's `unbind`.

- Fixed: the client configured `::1` or an IPv4-mapped address if a server gave it one.
  `parse` passes over such an address, and over the unspecified, multicast and link-local
  ones the client refused already, for the next in the IA; an Advertise with no other
  address is ignored, so another server's is chosen.
- Fixed: a server that answered each Renew and Rebind without our IA was asked about once a
  second, as fast as the rate limit allowed. Such a Reply now counts as none (RFC 8415
  18.2.10.1): the client asks again after 10 s, then at doubling intervals.

- Decision 0093 (arming a timer cannot fail): `stats().timer_failures`,
  `stats().sends_suppressed` and `client::stalled()` are removed; `run` no longer ends
  on a timer service that can neither time nor yield.
- Fixes from the phase 9 review (`plan/reviews/2026-12-11-p9-ipv6.md`, P9V6-5, -9, -15;
  `2026-12-11-p9-rules.md` P9R-10). Breaking: `dhcp6_host` needs `tentative(a)`. DAD's
  verdict waits while the address is tentative (`config::dad_poll`); T1 and T2 the
  client chooses are at least 1 s; transmissions are rate limited (`config::rate_limit`,
  `rate_window`, `stats().rate_limited`, RFC 8415 14.1); a receive deadline that cannot be
  armed is a failed attempt; a timer service that can neither time nor yield stops the
  client (`stalled()`) instead of spinning.

## 0.1.0 (2026-12-10, unreleased; phase 9)

- First version: DHCPv6 client (RFC 8415, decision 0043 step F). A stateful client for one IA_NA
  address when router advertisements set M, an information-request client for DNS
  servers when they set only O; codec, retransmission per section 15, DAD before use with
  Decline, Renew, Rebind, Confirm on link return, Release on stop. The native stack's host
  is `net::dhcp6_host_adapter`, woken by `net::report_router_flags`.
