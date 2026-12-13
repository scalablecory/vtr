# 0026: Address-family-generic endpoints in the I/O concepts

- Status: accepted (by the owner, 2026-12-08)
- Date: 2026-12-08
- Phase: 7
- Governs: `hal/linux/uring/`, `libraries/io/async-io/`, `libraries/io/simulation/`,
  `libraries/net/netstack/`

## Context
`io::stream_listener` and `io::datagram_socket` (`libraries/io/async-io`) name
`ipv4_endpoint` in their requirements, and `io::datagram_info` carries an `ipv4_endpoint`
source and an `ipv4_address` destination. IPv6 arrives in phase 9; with the type fixed in
the concepts, it would change every backend (netstack, uring, the simulator, the failing
test doubles) and every consumer at once, after the standalone releases have published
the API. Phase 7 settles the shape before those releases.

Use on 2026-12-08: 22 files name `ipv4_endpoint`, most of them backends (netstack 34
uses, uring 21, simulation 14) and three consumers (`mdns`, `dhcp`, `http` tests).
`dhcp` is IPv4 by definition (DHCPv6 is a different protocol); `mdns` and `http` are not.

## Alternatives
- A. One `io::endpoint` for every family (a 16-byte address, a family tag, port and scope
  id). Simple for consumers, but an IPv4-only composition then carries 16-byte addresses
  in every socket, `datagram_info` and connection table entry, and a family branch on
  every comparison: against pay-for-use.
- B. The endpoint as an associated type: each socket and listener names
  `typename T::endpoint_type`; the concepts require `local_endpoint()`, `send_to` and
  `datagram_info` in terms of it, and an `io::endpoint` concept states what every endpoint
  type offers (address and port access, comparison, formatting). `ipv4_endpoint` stays,
  `ipv6_endpoint` is added in phase 9, and a dual-stack backend may use an
  `ip_endpoint` holding either. A consumer that needs one family says so
  (`dhcp` requires `endpoint_type == ipv4_endpoint`); a generic one (`mdns`, `http`)
  takes any.
- C. The endpoint as a concept parameter (`datagram_socket<D, ipv4_endpoint>`). Same cost
  as B, but every consumer must spell a family even when it does not care, and a socket
  satisfies the concept for one family only by being asked.

## Decision
B.

- `io::endpoint<E>`: `E::address_type`, `e.address()`, `e.port()`, equality and ordering,
  `io::format(e, out)` (bounded text). `ipv4_endpoint` meets it unchanged in layout.
- `io::stream_listener<L>` and `io::datagram_socket<D>` require
  `typename T::endpoint_type` with `io::endpoint`, and use it for `local_endpoint()` and
  `send_to`. `io::datagram_info<E = ipv4_endpoint>` carries `E` as source and
  `typename E::address_type` as destination; `completion<datagram_info<E>>` follows.
- Stream sockets that report peers do so with their own `endpoint_type`.
- Backends today all declare `using endpoint_type = io::ipv4_endpoint;`. No layout or
  code size changes for them; the change is spelling in the concepts and in generic
  consumers.
- The contract suites take the endpoint type from the backend, so phase 9 runs the same
  suites over IPv6.

## Consequences
- Easier: phase 9 adds `ipv6_endpoint` and backends that use it without touching the
  concepts or IPv4-only compositions; consumers that do not care about the family compile
  against either.
- Harder: generic consumers spell `typename D::endpoint_type` where they wrote
  `ipv4_endpoint`; `datagram_info` becomes a template (with a default, so existing
  IPv4 code reads the same).
- Pay-for-use: none. No field grows and no branch is added for a composition that uses
  one family.
- Revisit if most consumers end up needing a dual-stack type anyway: then a default
  `ip_endpoint` for generic code may be worth its size.

## Evidence
- `git grep -c ipv4_endpoint` on 2026-12-08 (counts above).
- RFC 8415 (DHCPv6) is a separate protocol from RFC 2131, so `dhcp` stays IPv4-typed.
