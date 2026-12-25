# Changelog: hatproto

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- `describe` for `error` and `fault`: each in words, for the person who runs the program. It
  replaces `to_string(error)`, which nothing used. `fault` is declared in `error.hpp`, which
  `payloads.hpp` includes.
- A usage guide, `USAGE.md`, and its examples: a record read on the Pi, a command, and
  records over a bad wire. They replace `round_trip.cpp`.
- A text sentence's integers are written with `charconv::format_integer`: `hatproto`
  depends on `charconv`.
- Experimental: the GPSDO HAT's host protocol (item L2 of `plan/adhoc/gpsdo-hat.md`):
  CRC-32C (slice-by-8), the SPI frame encoder and an incremental, resynchronizing frame
  decoder with drop counters; payload codecs for every frame type (layouts written into
  `design/hardware/gpsdo-hat-protocol.md`, "Payload layouts"); `$PVTRT`, `$PVTRS` and
  `$PVTRX` formatters and the `$PVTRC` command formatter and parser.
