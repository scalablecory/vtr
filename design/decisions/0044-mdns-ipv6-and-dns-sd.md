# 0044: mDNS over IPv6, AAAA records and DNS-SD

- Status: auto-accepted (decided by Claude under the owner's delegation, 2026-12-10; the owner
  has not reviewed it)
- Date: 2026-12-10
- Phase: 9
- Governs: `examples/web-app/`, `libraries/net/mdns/`

## Context
The M1 responder (`mdns::responder`) answers one host name's A record over an IPv4 socket
joined to 224.0.0.251. Phase 9's `dns` item asks for mDNS over IPv6, AAAA records and
DNS-SD, so that the web application's HTTP service can be browsed and its host reached
over IPv6 (decision 0043 gave the stack IPv6 and a dual-stack `udp6_socket`). RFC 6762
6.2 asks that a host answering for one address family put its other family's addresses
in the additional section; RFC 6762 8.2 compares a host's whole unique record set in a
tie-break; RFC 6763 names a service instance with PTR, SRV and TXT records and lists
service types under `_services._dns-sd._udp.local`.

## Alternatives
1. **A second responder per family**, sharing nothing. Two probes of one name that can
   conflict with each other; no cross-family additional records. Rejected.
2. **One responder generic over the socket's endpoint type** (decision 0043's rule for
   consumers). An IPv4 socket gives today's responder; a dual-stack `udp6_socket` joined
   to both groups hears 224.0.0.251 (as mapped addresses) and ff02::fb, and the responder
   owns one record set: A for the IPv4 address and AAAA for each usable IPv6 address.
   Chosen.
3. **A general record database** (any names, any types, registered at run time). More
   than a device needs, and it costs storage and code in every composition. Rejected:
   services are fixed at construction.

For DNS-SD, the services are a fixed array in the configuration, bounded by a template
parameter (`MaxServices`, 0 by default) so that a composition with none carries no
storage or code for them.

## Decision
- `responder<Socket, ...>` takes `endpoint = Socket::endpoint_type`. With
  `io::ipv6_endpoint` it also reads the interface's IPv6 addresses through a second
  callback (up to `max_ipv6_addresses`, 4) and owns their AAAA records.
- Probes and announcements go to every group of a family in which the host has an
  address (ff02::fb and, mapped, 224.0.0.251). A multicast answer goes to the group of
  the family the query came in on; QU and legacy unicast answers go to the querier.
- The host's unique records are its A and AAAA records: a received record of our name of
  either type whose data is not one of ours is a conflict. The tie-break compares the
  records sorted as RFC 6762 8.2 says (class, type, then rdata bytes).
- An answer for A carries the AAAA records as additional data and the reverse (6.2); the
  NSEC record's bitmap names the types we have.
- DNS-SD (RFC 6763): each configured service (instance label, service type such as
  `_http._tcp`, port, TXT data) gives a shared PTR from the type to the instance, a unique
  SRV (to the host name) and TXT, and a shared PTR from `_services._dns-sd._udp.local` to
  the type. SRV and TXT are probed and announced with the host's records; a conflict on an
  instance renames it `Instance (2)`, `(3)`, ... (RFC 6763 13 style, as RFC 6762 9 asks).
  Answers for PTR queries carry the SRV, TXT and address records as additional data
  (RFC 6763 12).
- Done in two steps: IPv6 and AAAA first, then DNS-SD.
- (Step 2, 2026-12-10.) The services are a fifth template parameter, `MaxServices` (0 by
  default, at most 8), set with `set_services` before `run`; with 0 the code and fields
  are not instantiated. `set_services` refuses what RFC 6763 forbids (control characters
  in the label, malformed types and TXT data) and a set whose largest message would not
  fit one pool buffer, since a message that does not fit is not sent. Known answers also
  take records out of the additional data. The M1 web app advertises `_http._tcp`.

## Consequences
- An IPv4 responder with no services keeps its size: no field for IPv6 addresses or
  services (the footprint check `mdns_footprint` stays as it is).
- Answers grow: an A answer for a dual-stack host carries up to four AAAA records.
- Not done: services changed while the responder runs, subtypes (RFC 6763 7.1), the
  responder as a querier (browsing other hosts), unicast DNS-SD, and more than one
  interface.
- Revisit if a composition needs to add services at run time.

## Evidence
- RFC 6762 (6, 6.2, 8.1, 8.2, 9, 10.1), RFC 6763 (4, 6, 7, 9, 12, 13).
- Decision 0043 (endpoint types from the socket; `udp6_socket` is dual-stack).
