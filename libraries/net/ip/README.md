# ip

Status: preview (0.4.0).

Names: target `vtr::ip`, include `<vtr/ip/...>`, namespace `vtr::ip`.

IPv4 and IPv6 packets and their control messages, read with each RFC's validity checks and
written into the caller's memory. Portable, header-only, no allocation. The caches, timers
and routing that use them are the netstack's (decision 0043). [USAGE.md](USAGE.md) shows
it in use.

- IPv4 headers, options and ICMP;
- IGMPv3 queries of all three versions and reports, with IGMPv1 and IGMPv2 messages;
- the Internet checksum, incremental and eight bytes at a time;
- IPv4 fragment reassembly for one datagram over a caller-owned buffer;
- the next hop for one interface with a router;
- IPv6 headers and the extension chain a host walks;
- ICMPv6, neighbor discovery and MLDv2 messages.

API: `vtr/ip/ipv4.hpp` (`parse`, `write`, `checksum`, `check_options`,
`icmp::parse_error`, `interface_config`), `vtr/ip/reassembly.hpp` (`fragment_tracker`),
`vtr/ip/igmp.hpp` (`igmp::parse_query`), `vtr/ip/ipv6.hpp` (`v6::parse`, `v6::write`,
`v6::walk`), `vtr/ip/icmp6.hpp` (`icmp6::verify`, `icmp6::seal`, `icmp6::nd`,
`icmp6::mld`).

Untrusted input: packets from the network, fuzzed by `netstack_input_fuzz` (headers, options, ICMP and IGMP, fragments through reassembly), `igmp_query_fuzz` (IGMP queries and the Router Alert walk) and `ipv6_packet_fuzz` (IPv6 headers, the extension chain, ICMPv6, ND and MLD).
Footprint gate: `ip_footprint`.
Compliance matrices (`research/protocols/compliance/`): `rfc791.md`, `rfc792.md`, `rfc1122.md`,
`rfc2236.md`, `rfc3376.md`, `rfc3810.md`, `rfc4443.md`, `rfc4861.md`, `rfc8200.md`.

## Files

- `include/vtr/ip/ipv4.hpp`: header codec with validation; the Internet checksum
  (incremental: every piece but the last of a chained sum must have an even length; eight
  bytes at a time, `detail/checksum.hpp`; pseudo-header sums for TCP and UDP); option
  validation (`check_options`: syntax checked, unknown options ignored, source routes
  flagged for the stack to drop, decision 0022); ICMP constants, error classification and
  `icmp::parse_error` (the quoted header and 8 bytes); `has_router_alert`; one-interface
  addressing and routing.
- `include/vtr/ip/igmp.hpp`: IGMP for a host (RFC 3376): `parse_query`, which tells the
  three versions apart (7.1), the IGMPv1 and IGMPv2 messages, and the IGMPv3 report's
  header and group records; declared with their contracts.
- `include/vtr/ip/detail/igmp_impl.hpp`: the bodies of `igmp.hpp`'s parser and builders.
- `include/vtr/ip/detail/checksum.hpp`: the checksum's sum three ways (two bytes at a
  time as the reference, eight at a time, SSE2 or NEON); `checksum_add` uses the wide
  one.
- `include/vtr/ip/reassembly.hpp`: `fragment_tracker`, reassembly state for one datagram
  over a caller-owned buffer: any arrival order, exact duplicates ignored, overlaps,
  contradictory ends and more than 8 disjoint pieces discard the datagram.
- `include/vtr/ip/ipv6.hpp` (decision 0043): the IPv6 fixed header (RFC 8200 3; no
  jumbograms), the extension chain as a host walks it (`v6::walk`: hop-by-hop first only,
  options by their action bits, Router Alert noted, routing headers with segments left
  refused, fragments found, atomic fragments passed through, RFC 6946), parameter problem
  codes and pointers for what it refuses, the upper-layer pseudo-header sum, the fragment
  and Router Alert headers.
- `include/vtr/ip/icmp6.hpp`: ICMPv6 (RFC 4443) errors (quoting within the minimum MTU,
  parsing the quote through its extension headers) and echo; neighbor discovery (RFC 4861)
  router advertisements, neighbor solicitations and advertisements and redirects with each
  validity check of 6.1, 7.1 and 8.1, options (link-layer addresses, prefix information,
  MTU, RDNSS from RFC 8106), builders for RS, NS and NA; MLDv2 (RFC 3810) queries of both
  versions and reports; declared with their contracts.
- `include/vtr/ip/detail/icmp6_impl.hpp`: the bodies of `icmp6.hpp`'s parsers and
  builders.

## Ownership, cancellation, allocation

Codecs take and return spans into caller buffers (`parsed::payload` and `options` view
the input). A `fragment_tracker` writes into a buffer the caller owns (the stack's
reassembly pool) and keeps at most 8 piece descriptors by value; its timeout is the
caller's. Nothing allocates, blocks or is cancellable.

### Errors
Every refusal is a value, because a peer chooses how often it happens: `parse` and
`v6::parse` return nothing and set a `parse_error` if asked, `v6::walk` a `chain_error`
with what an ICMPv6 parameter problem would say; the other parsers return nothing, without
a reason. `fragment_tracker::add` returns its `result`. The writers cannot fail (their
preconditions are under "Known hazards"). Every function is `noexcept`.

## Limits and frames
- A `fragment_tracker` keeps 8 disjoint ranges per datagram (adjacent fragments merge; a
  fragment that would make a ninth is refused, `too_many_holes`), and takes at most 65,515
  bytes of payload.
- ICMP errors are to quote at most 576 bytes in all (RFC 1812 4.3.2.3), ICMPv6 errors 1280
  (`max_error_size` of each).
- Neighbor discovery options: 4 prefixes and 3 name servers are kept (`nd::max_prefixes`,
  `nd::max_dns`); `nd::for_each_prefix` gives every prefix.
- No coroutines, no frames.

## Known hazards
- **The payload's checksum is the caller's.** `parse` checks the IPv4 header's sum alone,
  and `icmp::parse_error` and `icmp6::parse_error` do not check their message's.
- **The parsers of neighbor discovery do not look at the type.** `nd::parse_ns`,
  `parse_na`, `parse_ra` and `parse_redirect` check a message's length, code, checksum and
  hop limit, and read any type as their own: the caller compares the type first.
- **An ICMP error may quote a later fragment.** Then `error_info::transport` holds data of
  the middle, not a transport header; `icmp::parse_error` does not tell.
- **`subnet_broadcast` on a /31.** A link of two hosts (RFC 3021) has no broadcast
  address, and `interface_config::subnet_broadcast` returns one of the two.
- **Lengths are not checked on output.** The writers need a buffer that holds what they
  write, and `total_length` and `payload_length` are written as given.
- **Reassembly costs a buffer per datagram for 30 s.** A peer that sends first
  fragments and never the rest holds a reassembly slot until it times out; the stack
  evicts the oldest when all are busy, so a flood of fragments can push out a real
  datagram. Reassembly is optional (no pool, no reassembly).

## Not supported

Forwarding (and so option processing beyond validation), writing IPv4 options or IPv6
extension headers other than the fragment and Router Alert headers, multiple interfaces
or a routing table (one interface with a gateway), IGMP's router messages beyond the
query parser's, IPv6 jumbograms.

## Verification

- `tests/ip_test.cpp`: checksum (RFC 1071 example; the wide, SSE2 and (on AArch64) NEON
  sums against the bytewise one at every length to 300, every offset, carry-heavy data and
  chaining), header round trip and validation, options, reassembly in every order and
  every rejection path, ICMP error parsing.
- `fuzz/checksum_fuzz.cpp` (`ip_checksum_fuzz`): the same differential comparison on
  fuzzed data, offsets and chained piece lengths.
- `tests/ip_igmp_test.cpp`: the IGMP codecs, the Router Alert walk, and
  `igmp_query_fuzz`'s oracle (`fuzz/igmp_fuzz_check.hpp`). Mutations:
  `tests/mutations.json`.
- `tests/ipv6_test.cpp`: the IPv6 header, the extension chain, ICMPv6, ND and MLD.
- The stack-level behavior is in `netstack_ipv4_test`; hostile packets through
  `netstack_input_fuzz`.

## Benchmarks

2026-12-07, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), clang 20
optimized (linux-clang), fastest of 5 runs at a 1-minute load average of 4.2 to 6.6 (the
machine is shared). Reproduce with `tools/bench/collect.py ip_bench`.

| Benchmark | ns/op |
|---|---|
| write header | 2.6 |
| parse with checksum, 1500 B | 17.4 |
| checksum over 1460 B | 381 |

The checksum, 2026-12-08, same machine at a load average of about 1, after the change to
eight bytes at a time (`checksum_add` is the wide version):

| Sum over | bytewise (was) | wide | SSE2 (not used) |
|---|---|---|---|
| 20 B | 6.9 | 5.8 | 6.1 |
| 1460 B | 378 | 74 | 77 |
| 64 KiB | 15824 | 2956 | 3363 |

SSE2 is no faster than the wide loop, which the compiler vectorizes itself; at 64 KiB both
run near cache bandwidth. It is kept, unused, so the comparison stays reproducible. A NEON
version (UADALP into four accumulators, 2026-12-09) is compiled on AArch64 and checked by
the same test and fuzz target; it is not used until an Arm core shows it beats the wide
loop (phase 14: qemu-user's emulation is no measure).
