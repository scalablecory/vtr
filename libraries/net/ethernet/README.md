# ethernet

Status: preview (0.4.0). Decision 0240.

Names: target `vtr::ethernet`, include `<vtr/ethernet/...>`, namespace `vtr::ethernet`.

Ethernet II frames and ARP for IPv4 (RFC 826), and the way from an IPv4 address to a
machine on the link. Portable, header-only and sans-I/O: the caller hands in bytes and the
time, and sends what comes out. It is not a network stack: `netstack` is, and uses it.
[USAGE.md](USAGE.md) shows it in use.

- Whole frames in one call, filled up to 60 bytes, with a VLAN tag (802.1Q) if wanted; the
  answer to an ARP question.
- `resolver<N>`: the router or the receiver, its MAC address, the questions to find it, and
  who did not answer, for IPv4.
- Header codec: refuses a runt and an 802.3 frame (a length instead of a type).
- ARP codec: refuses what is cut off, not IPv4 over Ethernet, or neither a request nor a
  reply.
- `neighbor_cache<N>`, which the resolver is made of: N addresses with an expiry, a retry
  schedule and a report of those that never answered. An expired address stays in use while
  it is asked for again (as RFC 4861 7.3.3 has it for IPv6). The least recently used one is
  evicted, but never one that is being resolved, and those take at most half of the places.
- Advice from a transport that a neighbour may be gone (`suspect`, RFC 1122 3.3.1.4).

API: `vtr/ethernet/frame.hpp` (`write_frame`, `write_arp_frame`, `write_arp_reply`,
`payload_of`, `vlan_tag`, `parse_tag`), `vtr/ethernet/resolver.hpp` (`resolver<N>`),
`vtr/ethernet/ethernet.hpp` (`parse`, `write`, `header`, `parse_arp`, `write_arp`,
`arp_packet`, `neighbor_cache<N>`, `type_ipv4`, `type_arp`, `type_ipv6`, `type_vlan`).

Untrusted input: frames from the network, fuzzed by `ethernet_frame_fuzz` (frames, tags and ARP packets through a `resolver`) and `netstack_input_fuzz` (every received frame goes through `ethernet::parse`, ARP through `parse_arp`).
Footprint gate: `ethernet_footprint`.
Compliance matrices (`research/protocols/compliance/`): `ieee802.3.md`, `rfc826.md`, `rfc1122.md`.

## Ownership, cancellation, allocation
The codecs take spans of the caller's memory and return values. The data of a frame may lie
in the buffer that is written, anywhere; `payload_of` is where it need not be moved.
`resolver<N>` and `neighbor_cache<N>` hold their entries by value and allocate nothing, and
keep no packets. The time is a parameter of each call, so they have no clock and nothing to
cancel.

### Errors
The parsers return nothing for a frame they refuse, without a reason: a peer chooses how
often that happens, so it is a value. The writers of `frame.hpp` return the frame or an
`ip::error` (`no_room`), and then leave the buffer as it was; a tag out of range panics.
`resolver::next_output` panics on a buffer under 60 bytes. `write` and `write_arp` cannot
fail (their precondition is under "Known hazards"). Every function is `noexcept`; so must
be the two callbacks of `service`.

## Limits and frames
- `resolver<N>` and `neighbor_cache<N>`: N entries, of which half at a time are being
  resolved. By default an entry is reachable for 60 s, and an unanswered request goes again
  every second, 3 times (`config`); one retry interval after the last, the failure is
  reported. An expired entry serves for those 4 s more, not longer. With N 16 a `resolver`
  has 824 bytes on a 64-bit machine, a `neighbor_cache` 800.
- No frame check sequence: the device adds it. `write` makes the 14-byte header alone.
- No coroutines, no frames.

## Known hazards
- **ARP is unauthenticated.** A packet from any host on the link updates the cache, as
  RFC 826 requires, so a forged one redirects traffic. The defence is the network's (port
  security, static entries), not this library's.
- **Without `next_output` or `service`, a resolution can stay open for good.** Only these
  give up an address that does not answer, so that it can be asked for again. Half of the
  entries stuck so refuse every new address.
- **An address can be refused.** While half of the entries are being resolved, `find`
  answers `too_many`, and `want_request` no, with `known` false after it. Nothing reports
  that address later, so a caller that keeps packets drops this one.
- **Strangers can push out a neighbour.** Any host that asks for our address in many names
  takes the place of those not used lately, a router too if it is idle.
- **`lookup` alone ages an entry.** `want_request` answers no for a complete entry,
  however old, until a `lookup` has found it expired, so a caller that polls whether a
  host is there calls `lookup`. `resolver::find` does.
- **`write` and `write_arp` do not check their buffer.** They need 14 and 28 bytes.

## Not supported
- `resolver` is for IPv4 only. The list of a program's IPv6 neighbours is its own work, or
  `netstack`'s.
- 802.3 frames with a length field are refused. Of several tags `parse_tag` reads one at a
  time.
- ARP for anything but IPv4 over Ethernet, RARP, proxy ARP.
- Address probes, announcements and defence (RFC 5227), which are in `netstack`.
  `resolver::learn` reports a conflict, and answers those who ask whether an address of ours
  is free.

## Verification
- `tests/ethernet_test.cpp` (13 cases): codec round trips, the refusal of bad input,
  multicast mappings; the cache resolving, expiring, retrying, evicting and taking advice,
  a constant sender past the expiry, and addresses that nobody has.
- `tests/ethernet_resolver_test.cpp` (19 cases): whole frames, tags and ARP answers; the
  resolver's way for each kind of address, its questions, its limits, what it learns and
  what it refuses. The mutations that both files kill are in `tests/mutations.json`.
- `ethernet_who_has_runs`: Linux looks for the guide's first program through a TAP device,
  and what must get no answer gets none. `ethernet_ping_runs`: Linux finds and pings the
  second, which does not answer a ping in a frame for another card.
- `fuzz/frame_fuzz.cpp` (`ethernet_frame_fuzz`): frames and times through a small resolver.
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
