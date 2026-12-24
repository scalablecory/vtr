# udp

Status: preview (0.4.0).

Names: target `vtr::udp`, include `<vtr/udp/...>`, namespace `vtr::udp`.

The UDP header over IPv4 (RFC 768), read and written in the caller's memory, with the
checksum over the pseudo-header. Portable, header-only, on `ip`. It has no sockets and no
state: those are `netstack`'s, which uses it. [USAGE.md](USAGE.md) shows it in use.

- Parsing refuses a short datagram, a length that does not fit and, when asked, a wrong
  checksum; a zero one ("not computed") passes.
- Writing in place, before data that is there already.
- Writing the header alone, for data kept elsewhere (a datagram sent in fragments, or
  from two pieces).
- Checksum offload, for a datagram in one piece: only the pseudo-header's sum, for a
  device that completes it.

API: `vtr/udp/udp.hpp` (`parse`, `finish`, `write_header`, `header`, `parsed`).

Untrusted input: datagrams from the network, fuzzed by `netstack_input_fuzz` (every UDP datagram over IPv4 that the stack receives goes through `udp::parse`).
Footprint gate: `udp_footprint`.
Compliance matrices (`research/protocols/compliance/`): `rfc768.md`, `rfc1122.md`.

## Ownership, cancellation, allocation
Spans in and out: `parsed::payload` is a view into the caller's segment, and `finish` and
`write_header` write in place. Nothing is owned or allocated, nothing waits, so there is
nothing to cancel.

### Errors
`parse` returns nothing for a datagram it refuses, without a reason: a peer chooses how
often that happens, so it is a value. `finish` and `write_header` cannot fail (their
preconditions are under "Known hazards"). Every function is `noexcept`.

## Limits and frames
A datagram has at most 65,535 bytes, its header included (the length field). No
coroutines, no frames.

## Known hazards
- **Lengths are not checked on output.** `finish` needs a segment, and `write_header` a
  header, of 8 bytes or more: a shorter one is written past its end. With more than 65,535
  bytes in all, the length field and the checksum hold the length modulo 65,536.
- **A zero checksum passes unnoticed.** Over IPv4 it means that the sender made none, so
  `parse` accepts the datagram and does not report that nothing was checked.

## Not supported
- IPv6. The IPv6 pseudo-header, the rule that a zero checksum is refused there and the
  header over it are in `netstack` (`stack_udp6.cpp`).
- Sending without a checksum, which RFC 768 allows over IPv4: one is always made.
- Offload for a header kept apart from its data (`write_header`).
- UDP-Lite (RFC 3828), and fragmenting a datagram.

## Verification
- `tests/udp_test.cpp`: the round trip, the checksum over the addresses and each byte, by
  hand for an odd length, the zero checksum both ways, each refusal, link padding, and
  offload completed as a device does.
- `netstack_input_fuzz`, and the `netstack` tests (its UDP datagram contract, corrupted
  frames dropped).

## Benchmarks

2026-12-07, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), clang 20
optimized (linux-clang), fastest of 5 runs at a 1-minute load average of 4.2 to 6.6 (the
machine is shared). Reproduce with `tools/bench/collect.py udp_bench`.

| Benchmark | ns/op |
|---|---|
| finish 512 B datagram | 124 |
| parse and verify 512 B datagram | 204 |
