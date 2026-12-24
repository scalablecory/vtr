# Changelog: dhcp6

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- Added: a usage guide, `USAGE.md`, and its examples: a first address, the name servers
  alone, why there is no address, what can go wrong with one, a program's test on a
  simulated network, and the memory that the client takes. The README has the common shape.

- Hazards that were there before, and that the README now names:
  "A bound address is not yet a usable one",
  "The router-flags hook outlives the client",
  "Silence keeps an address in the wrong network",
  "Another address in a renewal is bound unchecked",
  "Clang's frame is 30 KB" and
  "Whoever answers is believed".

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
