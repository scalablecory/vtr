# Changelog: linklocal

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- IPv4 link-local address configuration (RFC 3927, decision 0112): the sans-I/O `engine`
  (the address sequence, probing, claiming, conflicts, the rate limit, the loss of a bound
  address) and the `agent` driver over a timer service and a `host`.
- `engine::interrupted` and a host's optional `probe_taken()`: a probe series another
  prober (a DHCP client) took starts again for the same candidate, not counted as a
  conflict (`engine_stats::interrupted`).
