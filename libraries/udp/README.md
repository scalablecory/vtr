# udp

Status: experimental (0.1.0).

UDP header codec with pseudo-header checksums (`vtr/udp/udp.hpp`): `udp::parse` validates
the length and (unless zero, "not computed") the checksum; `udp::finish` writes the header
over a datagram whose payload is already in place, with the full checksum or, for a device
that completes it, only the pseudo-header sum. Sockets live in `netstack`. Header-only,
portable. Example: `examples/udp_example.cpp`.

Untrusted input: datagrams from the network, fuzzed by `netstack_input_fuzz` (every UDP datagram the stack receives goes through `udp::parse`)
Footprint gate: `udp_footprint`

## Ownership, cancellation, allocation

Spans in and out: `parse` returns a view of the payload inside the caller's buffer;
`finish` writes in place. Nothing is owned, allocated, blocking or cancellable.

## Not supported

- UDP-Lite (RFC 3828) and IPv6 (no IPv6 in M1).
- Zero-checksum transmission: `finish` always computes the checksum (RFC 768 makes it
  optional over IPv4; we always send it).

## Verification

- `tests/udp_test.cpp`: round trip with checksum.
- `netstack_input_fuzz` and the netstack tests (UDP datagram contract, corrupted frames
  rejected by checksum).

## Benchmarks

2026-12-07, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), clang 20
optimized (linux-clang), fastest of 5 runs at a 1-minute load average of 4.2 to 6.6 (the
machine is shared). Reproduce with `tools/bench/collect.py udp_bench`.

| Benchmark | ns/op |
|---|---|
| finish 512 B datagram | 124 |
| parse and verify 512 B datagram | 204 |
