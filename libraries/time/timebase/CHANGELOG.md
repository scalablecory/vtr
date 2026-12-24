# Changelog: timebase

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Divisions by a power of two are shifts with the same rounding: `counter_map::apply` is
  98.6 instructions, from 520.6, and `rate_map::apply`, `to_binary_fixed`,
  `split_decimal`, `to_scaled`, `ns_floor` and `ns_nearest` have no division left.
- Experimental: Q64.64 TAI device time, UTC with leap seconds, GNSS week times, NTP and
  PTP formats, counter extension, counter and rate maps, slewing (decision 0032,
  proposed).
