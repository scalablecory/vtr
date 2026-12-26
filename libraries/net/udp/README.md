# udp

Status: preview (0.4.0). Decision 0240.

Names: target `vtr::udp`, include `<vtr/udp/...>`, namespace `vtr::udp`.

UDP datagrams over IPv4 (RFC 768) and IPv6 (RFC 8200 8.1), read and written in the caller's
memory, with the checksum over the pseudo-header. Portable, header-only, on `ip`. It has no
sockets and no state: those are `netstack`'s, which uses it. [USAGE.md](USAGE.md) shows it
in use.

- A whole packet in one call each way, by the same names for both families, between
  endpoints (an address with its port).
- Parsing refuses, with a reason, a fragment, another protocol, a length that does not fit
  and, when asked, a wrong checksum. A datagram over IPv4 without one passes and says so.
- Writing the headers alone, for data kept elsewhere (a packet sent from two pieces).
- Checksum offload: only the pseudo-header's sum, for a device that completes it.
- One datagram by itself, without its packet, for a stack: the calls of `vtr/udp/udp.hpp`
  over IPv4 and `finish` and `write_header` over both.

API: `vtr/udp/packet.hpp` (`write_packet`, `write_headers`, `parse`, `received`, `finish`,
`write_header`), `vtr/udp/udp.hpp` (`parse`, `finish`, `write_header`, `header`, `parsed`).

Untrusted input: datagrams from the network, fuzzed by `udp_datagram_fuzz` (whole packets of both families) and `netstack_input_fuzz` (every UDP datagram over IPv4 that the stack receives goes through `udp::parse`).
Footprint gate: `udp_footprint`.
Compliance matrices (`research/protocols/compliance/`): `rfc768.md`, `rfc1122.md`.

## Ownership, cancellation, allocation
Spans in and out: `received::payload` and `parsed::payload` are views into the caller's
packet, and the writers fill the caller's memory. The data of a writer may lie in that
memory, anywhere; views into it are then no longer valid. Nothing is owned or allocated,
nothing waits, so there is nothing to cancel.

### Errors
The calls of `packet.hpp` return a `std::expected` with an `ip::error` (`vtr/ip/error.hpp`,
with `describe`), because a peer chooses how often a datagram is refused, and a full buffer
is exhaustion. A writer that refuses leaves its buffer as it was. The calls of `udp.hpp` on
a lone datagram return nothing for one that they refuse, without a reason. `finish` and
`write_header` cannot fail (their preconditions are under "Known hazards"). Every function
is `noexcept`.

## Limits and frames
A datagram has at most 65,535 bytes, its header included (the length field); over IPv4 the
IP header counts too, which leaves 65,507 bytes of data. No coroutines, no frames.

## Known hazards
- **`finish` and `write_header` check no length.** `finish` needs a segment, and
  `write_header` a header, of 8 bytes or more: a shorter one is written past its end. With
  more than 65,535 bytes in all, the length field and the checksum hold the length modulo
  65,536. `write_packet` and `write_headers` refuse both.
- **A datagram without a checksum is accepted over IPv4.** Its sender made none (RFC 768).
  `received::checked` is false for it, with `ip::verify::yes` too; the `parse` of `udp.hpp`
  does not say so at all.

## Not supported
- Sending without a checksum, which RFC 768 allows over IPv4: one is always made, or left
  to the device.
- UDP-Lite (RFC 3828), and cutting a datagram into fragments.

## Verification
- `tests/udp_test.cpp` (10 cases): the round trip, the checksum over the addresses and each
  byte, by hand for an odd length, the zero checksum both ways, each refusal, link padding,
  and offload completed as a device does.
- `tests/udp_packet_test.cpp` (9 cases): whole packets of both families: the round trip,
  each refusal with its reason, a missing checksum, offload, the headers alone, and data
  that lies in the buffer already, at every overlap. Mutations of both files' code:
  `tests/mutations.json`.
- `udp_report_runs`: Linux's sockets take what the guide's first program sends through a
  TUN device, over IPv4 and IPv6.
- `fuzz/datagram_fuzz.cpp` (`udp_datagram_fuzz`): any bytes as a packet, and what was read
  written again.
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
