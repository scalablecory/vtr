# ethernet

Status: preview (0.4.0).

Ethernet II framing and ARP for IPv4 (`vtr/ethernet/ethernet.hpp`): header and ARP codecs
that reject runts, 802.3 length frames and non-IPv4 ARP, and a bounded LRU neighbor cache
with expiry and a retry schedule. Header-only, portable, sans-I/O (time is passed in), no
allocation. Example: `examples/ethernet_example.cpp`; the stack (`netstack`) is the user.

Untrusted input: frames from the network, fuzzed by `netstack_input_fuzz` (every received frame goes through `ethernet::parse`, ARP through `parse_arp`)
Footprint gate: `ethernet_footprint`
Compliance matrices (`research/protocols/compliance/`): `ieee802.3.md`, `rfc826.md`, `rfc1122.md`.

## Ownership, cancellation, allocation

Codecs take and return spans into caller buffers. `neighbor_cache<N>` holds N entries by
value; when full it evicts the least recently used. It never allocates or blocks; time
is a parameter of each call, so it needs no clock and nothing to cancel.

## Limits and frames
`neighbor_cache<N>` holds N entries and evicts the least recently used. Frames are
standard Ethernet II (14-byte header, no VLAN tags). No coroutines, no frames (in the
coroutine sense), no allocation.

## Known hazards
- **ARP is unauthenticated.** A reply from any host on the link updates the cache, as
  RFC 826 requires; a forged reply redirects traffic. Defence is the network's (port
  security, static entries), not this library's.

## Not supported

- VLAN tags (802.1Q), jumbo frames beyond the device MTU, 802.3 length-field frames.
- ARP for anything but IPv4 over Ethernet; RARP; proxy ARP.
- Gratuitous ARP handling and address defense live in `netstack` (RFC 5227), not here.

## Verification

- `tests/ethernet_test.cpp`: codec round trips and rejection of bad input; the cache
  resolving, expiring, retrying and evicting.
- `netstack_input_fuzz` (Ethernet and ARP through the stack), the netstack tests (ARP
  answers, hostile frames).

## Benchmarks

2026-12-07, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), clang 20
optimized (linux-clang), fastest of 5 runs at a 1-minute load average of 4.2 to 6.6 (the
machine is shared). Reproduce with `tools/bench/collect.py ethernet_bench`.

| Benchmark | ns/op |
|---|---|
| parse header and ARP | 17.1 |
| neighbor lookup, 16 entries | 9.2 |
