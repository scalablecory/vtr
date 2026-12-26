# Changelog: ip

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- `pieces.hpp`: `pieces_of` cuts an IPv4 packet of one's own for a link, in place. The
  guide's second program, `ip_ping_large`, answers pings of any size with it. New hazards:
  - A piece from `pieces_of` is overwritten by the next.
  - The number of the pieces can be guessed.
- The usage guide's first program answers Linux's own `ping`, through a TUN device
  (`ip_ping`; its test `ip_ping_runs` is skipped where Linux gives no such device).
- Whole packets by the same names for IPv4 and IPv6 (decision 0240): `packet.hpp`
  (`write_packet`, `carried_by`, `carriage`), `echo.hpp` (`parse_echo`, `write_echo`,
  `reply_to`, `quoted_echo`, `icmp6::nd::write_reply`) and `error.hpp`: one `error` for
  `ip`, `udp`, `tcp` and `ethernet`, with `describe`, and `verify` and `offload` in place
  of a `bool`. `parse(bytes, verify)` returns a `std::expected` with it.
- Changed, breaking: `v6::parse(bytes)` with one argument returns
  `std::expected<parsed, error>`, not `std::optional<parsed>`. The call with a
  `parse_error*` is unchanged.
- `reassembler<Packets, Bytes>` and `reassembler_in<Store, Packets>`, for IPv6 in `v6`, over
  `fragment_table`, which works in places and memory of the caller. Fuzz target
  `ip_pieces_fuzz`.
- `interface_config::can_answer` and `v6::can_answer`; `icmp::seal`; `checksum_copy`, a copy
  and its sum.
- `ip` depends on `time`, which is header-only.
- A usage guide, `USAGE.md`, with four tested examples (`ip_ping`, `ip_way`, `ip_pieces`,
  `ip_six`) in place of `ip_example`, written to these calls. The README has the common
  shape.
- Known hazards (README), all of them older than their entry:
  - The payload's checksum is the caller's.
  - An ICMP error may quote a later fragment.
  - The writers of single headers check no length.
  - A flood of fragments can push out a real datagram.
- Fixed: `nd::parse_ns`, `parse_na`, `parse_ra` and `parse_redirect` read a message of any
  type as theirs. Each now refuses every type but its own.
- Fixed: `interface_config::subnet_broadcast` gave one of the hosts of a /31 or /32. It is
  255.255.255.255 there (RFC 3021 2.2: such a link has no directed broadcast).
- IGMPv3 codecs (RFC 3376) in `igmp.hpp` (bodies in `detail/igmp_impl.hpp`), replacing
  ipv4.hpp's IGMPv2 namespace: `igmp::parse_query` tells the three query versions apart
  (7.1) and returns a `query` with its Max Resp Time, QRV, QQI and sources;
  `decode_time_code`, `write`, `write_report_header`, `write_record`, `finish_report`.
  `has_router_alert` in ipv4.hpp. Fuzz target `igmp_query_fuzz`; tests `ip_igmp_test`.
- `icmp6.hpp` keeps the declarations and their contracts; the parsers' and builders'
  bodies moved, unchanged, into `detail/icmp6_impl.hpp`, which it includes. No change in
  behaviour or API.
- Phase 9 review (`plan/reviews/2026-12-11-p9-ipv6.md`): the Nonce option (RFC 7527:
  `nd::option::nonce`, `options::nonce`, `write_ns`'s optional nonce);
  `nd::for_each_prefix` (every Prefix Information option, not only `max_prefixes`) and
  `nd::read_prefix`; `v6::chain_error::truncated` (a header cut short, which a first
  fragment reports as code 3).

- IPv6 codecs (decision 0043): `ipv6.hpp` (header, extension chain walk, pseudo-header
  sum, fragment and Router Alert headers) and `icmp6.hpp` (ICMPv6 errors and echo,
  neighbor discovery, MLDv2); test `ipv6_test`, fuzz target `ipv6_packet_fuzz`.
- `v6::param::incomplete_chain` (RFC 7112's parameter problem code 3).
- `v6::chain::next_header_field` (where an unrecognized Next Header is); MLDv2 queries give
  QRV, QQI (`mld::qqi_seconds`) and their sources; `mld::write_record` with sources.
- `route`: a static route (destination, prefix, router; `matches`), for the stack's
  route table.
- `detail::checksum_add_neon` on AArch64, compared with the reference by the tests and
  `ip_checksum_fuzz`; `checksum_add` still uses the wide loop.

## 0.4.0 (2026-12-09, milestone M2)

- Preview: meets the [M2 definition](../../../plan/milestones.md#m2-definition); the M1c definition still holds. Moved to `libraries/net/` (decision 0024).
- Known hazards (README): reassembly costs a buffer per datagram for 30 s.

## 0.3.0 (2026-12-08, milestone M1c)

- Preview: meets the [M1c definition](../../../plan/milestones.md#m1c-definition) (M1, hardened).

- `checksum_add` sums eight bytes at a time: about five times faster from a full segment up (1460 B: 378 to 74 ns). `detail/checksum.hpp` keeps the bytewise reference and an SSE2 version (measured no faster, not used) for the differential test, the fuzz target `ip_checksum_fuzz` and `ip_bench`. The chaining precondition (every piece but the last even) is documented.

- `icmp::error_info` carries `next_hop_mtu` (fragmentation needed) and `quoted_length`; `icmp::plateau_below(length)` gives the RFC 1191 section 7 plateau.

## 0.2.0 (2026-12-07, milestone M1b)

- Preview: meets the M1b release criteria ([milestones](../../../plan/milestones.md#m1b-definition)): standalone build, tests on GCC, Clang and ASan, example, benchmark, README, footprint gate.
- Reassembly, ICMP errors, IGMP timers and leave, IPv4 options; checksum offload helpers.

## 0.1.0 (2026-12-06, milestone M1)

- First version, on the M1 path.
