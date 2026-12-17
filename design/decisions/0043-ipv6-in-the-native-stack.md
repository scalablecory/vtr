# 0043: IPv6 in the native stack

- Status: auto-accepted (decided by Claude under the owner's delegation, 2026-12-10)
- Date: 2026-12-10
- Phase: 9
- Governs: `examples/web-app/`, `libraries/net/dhcp6/`, `libraries/net/dns/`,
  `libraries/net/ip/`, `libraries/net/netstack/`

## Context
Phase 9 adds IPv6, ICMPv6, neighbor discovery, SLAAC, DHCPv6 and IPv6 path MTU discovery
to the native stack (`libraries/net/netstack`, decision 0019). The stack is IPv4
throughout: connection slots, datagram queues, the 4-tuple index, path MTU and
reassembly tables hold `ipv4_endpoint`s and `ipv4_address`es, and every socket type
declares `endpoint_type = io::ipv4_endpoint`. Decision 0026 made the endpoint an
associated type so IPv6 could arrive without changing the concepts. `dhcp` requires
`ipv4_endpoint` sockets (DHCPv4 is IPv4 by definition). The M1 compositions are
footprint-gated and use IPv4 only.

The stack already selects protocols by table size: `stack_limits` sizes the tables of a
`sized_stack<L>`, and TCP, reassembly and IGMP are reached only through hooks the sized
stack picks at compile time, so a composition with zero slots for one links none of its
code (`netstack_udp_only` gates it).

## Alternatives
1. **Make every socket and slot dual-stack** (16-byte addresses everywhere, IPv4
   mapped). One code path, but every IPv4-only composition pays 12 more bytes per
   address in every slot, queue entry and index key, and `dhcp`'s sockets change type.
   Against pay-for-use.
2. **A per-build switch** (`VTR_NET_IPV6`, as decision 0042 did for TCP features).
   Static, but the netstack is one library per preset: a build would choose IPv6 for
   every composition in it, and testing both needs the stack's sources compiled twice.
3. **Table sizes and hooks, as the stack already does.** `stack_limits::ipv6_addresses`
   (0 by default) sizes the IPv6 tables (addresses, neighbor cache, prefixes, routers,
   per-connection IPv6 addresses, path MTUs, reassembly, MLD groups); 0 leaves them out
   and the IPv6 input, output and timer code is reached only through hooks, so it is not
   linked. Connection slots keep their IPv4 endpoints; an IPv6 connection's addresses sit
   in a parallel table indexed like the slots (a flag in the slot's padding says which).
   IPv4 sockets keep their types and behavior.

## Decision
3, with these parts:
- **Sockets.** New dual-stack handles with `endpoint_type = io::ipv6_endpoint`:
  `udp6_socket` (`stack::udp6_bind`), `tcp6_listener` (`tcp6_listen`, accepting IPv4
  and IPv6 on its port, IPv4 peers mapped) and `tcp6_stream` (`tcp6_connect`; a mapped
  address connects over IPv4). They share the IPv4 handles' implementation. The IPv4
  API (`udp_bind`, `tcp_listen`, `tcp_connect`) is unchanged; one port is bound by either
  family's listener, not both.
- **Addresses (RFC 4862, RFC 7217).** A link-local address and, from Router
  Advertisements, one address per autonomous prefix (up to the table), each with
  Duplicate Address Detection (one Neighbor Solicitation, a RetransTimer apart, before it
  is used). Interface identifiers are RFC 7217 stable-privacy values, not EUI-64: they do
  not reveal the MAC. Their key is `ipv6_config::stable_secret`, a secret the composition
  keeps across restarts (RFC 7217 5: per installation, not per boot; amended 2026-12-11,
  phase 9 review P9R-9: a subkey of the per-boot `stack_config::secret` changed the
  addresses at every boot). A duplicate tries the next DAD counter (RFC 7217 6, three
  retries a second apart), and DAD carries an RFC 7527 nonce. Static addresses may be
  configured too.
- **Neighbor discovery (RFC 4861).** Neighbor Solicitation and Advertisement with the
  reachability states (incomplete, reachable, stale, delay, probe), Router Solicitation
  at start, Router Advertisements giving the default routers, prefixes, MTU and hop
  limit. Redirects are processed for on-link targets. Packets waiting for resolution
  are parked in IPv6's own table (four frames; the IPv4 pending queue is keyed by IPv4
  address and sized for IPv4-only stacks, so sharing it would grow those).
- **MLDv2 (RFC 3810) reports** for every group the interface listens to (all-nodes is
  never reported, solicited-node groups are), unsolicited on join, answering queries;
  switches with MLD snooping otherwise drop the solicitations.
- **ICMPv6 (RFC 4443).** Echo, the errors the stack generates (port unreachable,
  parameter problem, reassembly time exceeded) under the IPv4 token bucket, and Packet
  Too Big lowering a per-destination path MTU (RFC 8201) with the IPv4 table's aging.
- **Extension headers (RFC 8200).** Hop-by-hop first only, options by their action bits;
  routing headers with segments left are refused with a parameter problem (a host
  forwards nothing; RFC 5095 for type 0); fragments reassembled (RFC 8200 4.5, overlap
  drops the datagram, RFC 5722) into leases of the pool every IPv6 stack is given at
  construction (`ipv6_config::reassembly`, at least 1548 bytes a lease: RFC 8200 5's
  1500 octets is a MUST, so reassembly is not optional with IPv6; amended 2026-12-11);
  atomic fragments taken as whole datagrams (RFC 6946). UDP over the path MTU is
  fragmented at the source.
- **DHCPv6 (RFC 8415)** is a separate library, as DHCPv4 is: an information-request
  client for DNS servers when RAs set the O flag, and a stateful client (IA_NA) when they
  set M.
- **Codecs** for all of it are header-only in `ip` (`ipv6.hpp`, `icmp6.hpp`), fuzzed,
  so the netstack stays the only stateful part.

## Consequences
- An IPv4-only composition is unchanged: no field grows, no code is linked (gated by a
  footprint check that names no IPv6 symbol: `netstack_udp_only` for a stack without TCP,
  and `m1_footprint_tap` and `m1_footprint_uefi` for the M1 images, IPv4 with TCP, since
  2026-12-11). `stack_config::ipv6_dad_transmits` is a byte in padding the configuration
  already had (`netstack_test` "the configuration's small fields sit in padding"; review
  P9R-6, P9R-12).
- A composition that wants IPv6 sets `ipv6_addresses`, gives the constructor an
  `ipv6_config` (a stable secret it stores, a reassembly pool) and uses the v6 handles;
  its generic consumers (`http`, `mdns`) take the endpoint type from the socket. The
  routers, prefixes and destination entries are `stack_limits` too (`ipv6_routers`,
  `ipv6_prefixes`, `ipv6_destinations`), and the application's group joins are capped at
  `ipv6_groups`, beside the addresses' solicited-node groups.
- Two socket families with one implementation: the v6 handles wrap the v4 ones and
  convert endpoints; a v4 connection seen through a v6 handle reports mapped addresses.
- Not offered (recorded in the matrices): temporary addresses (RFC 8981), optimistic DAD
  (RFC 4429), multiple interfaces and zones, router preferences and route information
  options (RFC 4191), SEND, flow labels (RFC 6437 permits a source that sets none), an
  echo request API (RFC 4443 4.1, a SHOULD), MLD source filtering.
- Revisit if a composition needs IPv6 without IPv4, or if the parallel table's lookups
  show in the TCP benchmarks.

## Evidence
- `stack.hpp` (2026-12-10): `stack_limits`, `protocol_hooks`, `hooks_for<L>`;
  `netstack_udp_only` footprint test.
- Decision 0026 (endpoints as associated types), decision 0042 (per-build TCP features,
  for comparison).
- RFC 8200, 4443, 4861, 4862, 7217, 3810, 8201, 8415, 6946, 5722, 5095.
