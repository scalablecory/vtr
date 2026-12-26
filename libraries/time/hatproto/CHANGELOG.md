# Changelog: hatproto

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- The example `hatproto_say` says on stderr what is wrong with a command, not to the HAT,
  and both it and `hatproto_watch` fail when their output is not taken.
- `text.hpp` writes its numbers with `charconv::digits`; the lines are the same.
  Usage guide unchanged: nothing that a caller sees has changed.
- `text_reader` (`text_reader.hpp`, decision 0249): the serial line read back, with a fuzz
  target, and two programs for the Pi, `hatproto_watch` and `hatproto_say`.
- `frame_view::as<T>()`, with the new `error::another_kind`; `epoch` and `pvtrt` say their
  times and errors in units, `good_to()` 19 times in 20 (decision 0249).
- Renamed: `epoch::time_uncertainty` is `time_sigma`, `member`'s are `phase_sigma` and
  `frequency_sigma`, `cross`'s is `pi_frequency_sigma`, and `pvtrt::uncertainty` is `sigma`.
  They are one standard deviation, as before, and the wire is the same.
- `hatproto` depends on `nmea` and `timebase`. The payload codecs' bodies are in
  `detail/payloads_impl.hpp`.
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
