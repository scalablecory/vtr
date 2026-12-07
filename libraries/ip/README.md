# ip

Status: experimental (0.1.0).

IPv4 for the native stack, header-only, portable, no allocation:

- `vtr/ip/ipv4.hpp`: header codec with validation; the Internet checksum (incremental, with
  pseudo-header sums for TCP and UDP); option validation (`check_options`: syntax checked,
  unknown options ignored, source routes flagged for the stack to drop, decision 0022);
  ICMP constants, error classification and `icmp::parse_error` (the quoted header and 8
  bytes); IGMPv2 codec; one-interface addressing and routing.
- `vtr/ip/reassembly.hpp`: `fragment_tracker`, reassembly state for one datagram over a
  caller-owned buffer: any arrival order, exact duplicates ignored, overlaps, contradictory
  ends and more than 8 disjoint pieces discard the datagram.

## Not supported
Forwarding (and so option processing beyond validation), IPv6, writing options.

## Verification
`tests/ip_test.cpp`: checksum (RFC 1071 example), header round trip and validation,
options, reassembly in every order and every rejection path, ICMP error parsing. The
stack-level behavior is in `netstack_ipv4_test`.
