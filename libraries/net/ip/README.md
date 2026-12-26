# ip

Status: preview (0.4.0). Decisions 0043, 0240.

Names: target `vtr::ip`, include `<vtr/ip/...>`, namespace `vtr::ip`.

IPv4 and IPv6 packets and their control messages, read with each RFC's validity checks and
written into the caller's memory. Portable, header-only, no allocation. The neighbor
caches, timers and routing that use them are the netstack's (decision 0043).
[USAGE.md](USAGE.md) shows it in use.

- Whole packets in one call each way, by the same names for both families, with a reason
  for each refusal; pings, and the answer to a neighbor solicitation;
- cut packets put together, several at a time, in the object's memory or the caller's, and
  IPv4 packets cut, in place;
- IPv4 headers, options and ICMP;
- IGMPv3 queries of all three versions and reports, with IGMPv1 and IGMPv2 messages;
- the Internet checksum, incremental and eight bytes at a time, also while copying;
- the next hop for one interface with a router, and whom an answer can reach;
- IPv6 headers and the extension chain a host walks;
- ICMPv6, neighbor discovery and MLDv2 messages.

API: `vtr/ip/packet.hpp` (`write_packet`, `carried_by`, `carriage`), `vtr/ip/echo.hpp`
(`parse_echo`, `write_echo`, `quoted_echo`, `icmp6::nd::write_reply`), `vtr/ip/error.hpp`
(`error`, `describe`, `verify`, `offload`), `vtr/ip/reassembler.hpp` (`reassembler`,
`reassembler_in`), `vtr/ip/pieces.hpp` (`pieces_of`), `vtr/ip/fragment_table.hpp`
(`fragment_table`), `vtr/ip/ipv4.hpp` (`parse`, `write`, `checksum`, `check_options`,
`icmp::parse_error`, `interface_config`), `vtr/ip/reassembly.hpp` (`fragment_tracker`),
`vtr/ip/igmp.hpp` (`igmp::parse_query`), `vtr/ip/ipv6.hpp` (`v6::parse`, `v6::write`,
`v6::walk`), `vtr/ip/icmp6.hpp` (`icmp6::verify`, `icmp6::seal`, `icmp6::nd`,
`icmp6::mld`).

Untrusted input: packets from the network, fuzzed by `netstack_input_fuzz` (headers, options, ICMP and IGMP, fragments through reassembly), `ip_pieces_fuzz` (packets of both families through the reassemblers, `carried_by` and `parse_echo`), `igmp_query_fuzz` (IGMP queries and the Router Alert walk) and `ipv6_packet_fuzz` (IPv6 headers, the extension chain, ICMPv6, ND and MLD).
Footprint gate: `ip_footprint`.
Compliance matrices (`research/protocols/compliance/`): `rfc791.md`, `rfc792.md`, `rfc1122.md`,
`rfc2236.md`, `rfc3376.md`, `rfc3810.md`, `rfc4443.md`, `rfc4861.md`, `rfc8200.md`.

## Files

- `include/vtr/ip/error.hpp`: `error`, which `udp`, `tcp` and `ethernet` use too, its
  `describe`, `written`, `verify` and `offload`.
- `include/vtr/ip/packet.hpp`: the contract of every writer of whole packets, `carriage`,
  `write_packet`, and `carried_by`: what a whole packet carries for one protocol, behind
  IPv6's extension headers too.
- `include/vtr/ip/echo.hpp`: pings and their answers as whole packets, the ping that an
  ICMP error quotes, and the answer to a neighbor solicitation.
- `include/vtr/ip/fragment_table.hpp`: which piece belongs to which packet, how long it is
  waited for and who goes when all places are taken, over places and memory of the caller.
- `include/vtr/ip/reassembler.hpp`: `reassembler` and `v6::reassembler`, whole packets from
  that table, with the header of the first piece and the ECN marks of all (RFC 3168 5.3).
- `include/vtr/ip/pieces.hpp`: `pieces_of`, the pieces of an IPv4 packet that is larger
  than a link takes, one after the other in the packet's own memory.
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

Codecs take and return spans into caller buffers (`parsed::payload` and `options` view the
input). The data of a whole-packet writer may lie in the buffer that it writes, anywhere;
views into it are then no longer valid. A `reassembler` holds its packets' memory by
value, and what `add` returned is valid until the next `add`. A `reassembler_in` takes
each packet's buffer from its `Store` and gives it back once. `pieces_of` writes into the
packet that it cuts, which must outlive it; a piece is valid until the next is asked for.
A `fragment_tracker` writes into a buffer the caller owns and keeps at most 8 piece
descriptors by value; its timeout is the caller's. Nothing allocates, blocks or is
cancellable.

### Errors
Every refusal is a value, because a peer chooses how often it happens, and a full buffer
is exhaustion. Reading or writing a whole packet returns a `std::expected` with an `error`
(`describe` is its text); a writer that refuses leaves its buffer as it was. `v6::walk`
sets a `chain_error` with what an ICMPv6 parameter problem would say; the parsers of
single messages return nothing, without a reason. A reassembler counts what it drops in
`stats()`. The writers of single headers cannot fail (their preconditions are under "Known
hazards"). `pieces_of` panics on what is not one whole packet without options, which only
a mistake of the program gives it. Every function is `noexcept`.

## Limits and frames
- `reassembler<P, B>`: P packets at a time with at most B bytes of data each, and beside
  the data about 180 bytes for each packet (`v6::reassembler`: 220) on a 64-bit machine; 60
  s for each packet from its first piece on (`reassembly_limit`).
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
  `carried_by` none, and `icmp::parse_error` and `icmp6::parse_error` do not check their
  message's. `parse_echo` checks its own.
- **An ICMP error may quote a later fragment.** Then `error_info::transport` holds data of
  the middle, not a transport header; `icmp::parse_error` does not tell.
- **The writers of single headers check no length.** `write`, `v6::write` and the builders
  of messages need a buffer that holds what they write, and `total_length` and
  `payload_length` are written as given. The writers of whole packets refuse.
- **A piece from `pieces_of` is overwritten by the next.** A send that is still under way
  when the loop goes on, as on a card's ring, sends the wrong bytes: copy the piece first.
- **The number of the pieces can be guessed.** Who does can slip in a piece of their own.
  `pieces_of` takes the number from its caller. One count that begins at random hides it
  only from who never gets a cut packet; a count for each destination, each from a random
  start, hides it from all but the receiver.
- **A flood of fragments can push out a real datagram.** A peer that sends first fragments
  and never the rest holds a place for each until its time is over. When all are taken the
  oldest gives way, and one that writes many source addresses can take them all.
  Reassembly is optional: without a `reassembler`, `carried_by` refuses the pieces.

## Not supported

Forwarding (and so option processing beyond validation, and cutting packets of others or
with options), cutting an IPv6 packet into fragments, writing IPv4 options or IPv6
extension headers other than the fragment and Router Alert headers, reporting a packet
whose pieces did not all come (RFC 792's and RFC 4443's "time exceeded"), multiple
interfaces or a routing table (one interface with a gateway), IGMP's router messages
beyond the query parser's, IPv6 jumbograms.

## Verification

- `tests/ip_test.cpp` (10 cases): checksum (RFC 1071 example; the wide, SSE2 and (on
  AArch64) NEON sums against the bytewise one at every length to 300, every offset,
  carry-heavy data and chaining), header round trip and validation, options, reassembly in
  every order and every rejection path, ICMP error parsing, the subnet's broadcast address
  up to the /30, /31 and /32.
- `tests/ip_packet_test.cpp` (14 cases): whole packets of both families: each refusal with
  its reason, `carriage`, data that lies in the buffer already, `carried_by` behind
  extension headers, and pings.
- `tests/ip_reassembler_test.cpp` (13 cases): pieces in every order, overlaps, time, who
  gives way, ECN marks, and the buffers of a store.
- `tests/ip_pieces_test.cpp` (6 cases): what `pieces_of` cuts where, what it leaves alone
  and refuses, and the reassembler's packet from the pieces, up to 65,535 bytes.
- `fuzz/checksum_fuzz.cpp` (`ip_checksum_fuzz`): the same differential comparison on
  fuzzed data, offsets and chained piece lengths, and copying while summing.
- `fuzz/pieces_fuzz.cpp` (`ip_pieces_fuzz`): a list of packets and times through both
  reassemblers.
- `tests/ip_igmp_test.cpp`: the IGMP codecs, the Router Alert walk, and
  `igmp_query_fuzz`'s oracle (`fuzz/igmp_fuzz_check.hpp`). Mutations:
  `tests/mutations.json`.
- `tests/ipv6_test.cpp` (11 cases): the IPv6 header, the extension chain, ICMPv6, ND and
  MLD.
- `ip_ping_runs` and `ip_ping_large_runs`: Linux's `ping` asks the guide's first two
  programs through a TUN device, with up to 65,507 bytes and with pieces in every order,
  and what must get no answer gets none.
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
