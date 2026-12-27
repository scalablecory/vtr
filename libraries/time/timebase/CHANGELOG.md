# Changelog: timebase

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- `text.hpp`: `format(offset)`, how wrong a clock is in words, "1.250 s behind".
  Usage guide unchanged: `ntp-keeper`'s first program shows it, where an offset comes from.
- `units.hpp`: `fine_duration`, `offset`, `parts` and `rate`, whose direction is a word;
  `required`, a value that a configuration has to be given;
  and `text.hpp`: `civil`, `format` and `format_tai`, a moment as a date, a time of day and
  a text (decision 0249). `timebase` depends on `time` for them.
- `describe(time_error)`: why a time cannot be converted, for the person who runs the
  program.
- A usage guide, `USAGE.md`, and its examples: a GPS time over a leap second, a clock from
  a wrapping timer, an offset removed without a step, a truncated week, and tests at
  compile time. They replace `gnss_to_utc.cpp`. A hazard is recorded: `counter_extender`
  goes back when it is not fed.
- Divisions by a power of two are shifts with the same rounding: `counter_map::apply` is
  98.6 instructions, from 520.6, and `rate_map::apply`, `to_binary_fixed`,
  `split_decimal`, `to_scaled`, `ns_floor` and `ns_nearest` have no division left.
- Experimental: Q64.64 TAI device time, UTC with leap seconds, GNSS week times, NTP and
  PTP formats, counter extension, counter and rate maps, slewing (decision 0032,
  proposed).
