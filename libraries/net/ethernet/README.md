# ethernet

Status: preview (0.4.0).

Names: target `vtr::ethernet`, include `<vtr/ethernet/...>`, namespace `vtr::ethernet`.

Ethernet II headers and ARP for IPv4 (RFC 826), and a bounded cache of the neighbours on a
link. Portable, header-only and sans-I/O: the caller hands in bytes and the time, and
sends what comes out. It is not a network stack: `netstack` is, and uses it.
[USAGE.md](USAGE.md) shows it in use.

- Header codec: refuses a runt and an 802.3 frame (a length instead of a type).
- ARP codec: refuses what is cut off, not IPv4 over Ethernet, or neither a request nor a
  reply.
- `neighbor_cache<N>`: N addresses with an expiry, a retry schedule and a report of those
  that never answered. An expired address stays in use while it is asked for again (as
  RFC 4861 7.3.3 has it for IPv6). The least recently used one is evicted, but never one
  that is being resolved, and those take at most half of the places.
- Advice from a transport that a neighbour may be gone (`suspect`, RFC 1122 3.3.1.4).

API: `vtr/ethernet/ethernet.hpp` (`parse`, `write`, `header`, `parse_arp`, `write_arp`,
`arp_packet`, `neighbor_cache<N>`, `type_ipv4`, `type_arp`, `type_ipv6`).

Untrusted input: frames from the network, fuzzed by `netstack_input_fuzz` (every received frame goes through `ethernet::parse`, ARP through `parse_arp`).
Footprint gate: `ethernet_footprint`.
Compliance matrices (`research/protocols/compliance/`): `ieee802.3.md`, `rfc826.md`, `rfc1122.md`.

## Ownership, cancellation, allocation
The codecs take spans of the caller's memory and return values. `neighbor_cache<N>` holds
its entries by value and allocates nothing. The time is a parameter of each call, so it
has no clock and nothing to cancel.

### Errors
The parsers return nothing for a frame they refuse, without a reason: a peer chooses how
often that happens, so it is a value. The writers cannot fail (their precondition is under
"Known hazards"). Every function is `noexcept`; so must be the two callbacks of `service`.

## Limits and frames
- `neighbor_cache<N>`: N entries, of which `want_request` starts to resolve half at a
  time. By default an entry is reachable for 60 s, and an unanswered request goes again
  every second, 3 times (`config`); one retry interval after the last, `service` reports
  the failure. An expired entry serves for those 4 s more, not longer.
- The 14-byte header alone: no tag, no padding to the minimum frame, no frame check
  sequence.
- No coroutines, no frames.

## Known hazards
- **ARP is unauthenticated.** A packet from any host on the link updates the cache, as
  RFC 826 requires, so a forged one redirects traffic. The defence is the network's (port
  security, static entries), not this library's.
- **Without `service`, a resolution can stay open for good.** `want_request` answers no
  after the last retry, and only `service` drops the entry so that it can start again.
  Half of the entries stuck so refuse every new address.
- **An address can be refused.** `want_request` answers no, and `known` is false after it,
  while half of the entries are being resolved. Nothing reports that address later, so a
  caller that keeps packets drops this one.
- **Strangers can push out a neighbour.** Any host that asks for our address in many names
  takes the place of those not used lately, a router too if it is idle.
- **`lookup` alone ages an entry.** `want_request` answers no for a complete entry,
  however old, until a `lookup` has found it expired, so a caller that polls whether a
  host is there calls `lookup`.
- **Buffers are not checked on output.** `write` needs 14 bytes and `write_arp` 28.

## Not supported
- VLAN tags (802.1Q): a tagged frame parses as type 0x8100, its real type unread. 802.3
  frames with a length field are refused.
- ARP for anything but IPv4 over Ethernet, RARP, proxy ARP. IPv6 neighbours are
  `netstack`'s.
- Address probes, announcements and defence (RFC 5227), which are in `netstack`.

## Verification
- `tests/ethernet_test.cpp` (13 cases): codec round trips, the refusal of bad input,
  multicast mappings; the cache resolving, expiring, retrying, evicting and taking advice,
  a constant sender past the expiry, and addresses that nobody has. The mutations it
  kills are in `tests/mutations.json`.
- `netstack_input_fuzz` (Ethernet and ARP through the stack), and the `netstack` tests
  (ARP answers, hostile frames).

## Benchmarks

2026-12-07, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), clang 20
optimized (linux-clang), fastest of 5 runs at a 1-minute load average of 4.2 to 6.6 (the
machine is shared). Reproduce with `tools/bench/collect.py ethernet_bench`.

| Benchmark | ns/op |
|---|---|
| parse header and ARP | 17.1 |
| neighbor lookup, 16 entries | 9.2 |
