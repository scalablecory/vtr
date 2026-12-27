# Changelog: linklocal

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Added: a usage guide, `USAGE.md`, and its examples: an address on a cable without a
  server, neighbors that take the address, the costs. For the agent beside a DHCP client it
  sends the reader to `net-config`'s `any_address` (decision 0248).
- The guide's first program meets Linux, which has the address that it asks for first,
  through a TAP device (`linklocal_first`). The simulated one is `linklocal_workshop`.
- `linklocal_first` has its card, clock and Ctrl-C from `desk-board`, and shows the network
  stack that it makes.
- Fixed: the conflicts that lead to the rate limit are counted anew after an address that
  was held for RATE_LIMIT_INTERVAL. They were counted over the engine's life, so that ten
  in years made each later loss cost a minute.
- Hazards that were there before, and that the README now names:
  "The address-lost hook outlives the agent",
  "Without the ARP rewrite, a duplicate can stay unseen",
  "A DHCP client beside the agent needs a host of its own",
  "One probe series for two" and
  "The rewrite skips segmented frames".
- IPv4 link-local address configuration (RFC 3927, decision 0112): the sans-I/O `engine`
  (the address sequence, probing, claiming, conflicts, the rate limit, the loss of a bound
  address) and the `agent` driver over a timer service and a `host`.
- `engine::interrupted` and a host's optional `probe_taken()`: a probe series another
  prober (a DHCP client) took starts again for the same candidate, not counted as a
  conflict (`engine_stats::interrupted`).
