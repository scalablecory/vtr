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

Example: `examples/ip_example.cpp`.

Untrusted input: packets from the network, fuzzed by `netstack_input_fuzz` (headers, options, ICMP and IGMP, fragments through reassembly)
Footprint gate: `ip_footprint`

## Ownership, cancellation, allocation

Codecs take and return spans into caller buffers (`parsed::payload` and `options` view
the input). A `fragment_tracker` writes into a buffer the caller owns (the stack's
reassembly pool) and keeps at most 8 piece descriptors by value; its timeout is the
caller's (time is a parameter). Nothing allocates, blocks or is cancellable.

## Not supported

Forwarding (and so option processing beyond validation), IPv6, writing options,
multiple interfaces or a routing table (one interface with a gateway), IGMPv3.

## Verification

- `tests/ip_test.cpp`: checksum (RFC 1071 example), header round trip and validation,
  options, reassembly in every order and every rejection path, ICMP error parsing.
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
