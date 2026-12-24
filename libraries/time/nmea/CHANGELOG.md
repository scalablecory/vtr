# Changelog: nmea

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- `describe` for `errc`, `reject` and `write_error`: what is wrong with a sentence, for
  the person who runs the program. `errc` is in `error.hpp`, which `fields.hpp` includes.
- `writer::field` of an integer of more than 64 bits, a `double`, a `float`, a `bool` or an
  enumeration does not compile. Each was written as the character of its value; with the
  compiler's extensions on (`-std=gnu++23`, CMake's default) `__int128` was taken as an
  integer and its low 64 bits were written. Write a fraction as a `decimal`.
  Usage guide unchanged: it writes none of these.
- A usage guide, `USAGE.md`, and its examples: positions, a clock, a picture of the sky, a
  decoder of one's own, and why nothing arrives. They replace `nmea_example`.
- `parse_uint` and `parse_uint64` read with `charconv::to_integer` (their digit bounds and
  errors unchanged), and the writer's integers with `charconv::format_integer`: `nmea`
  depends on `charconv`.
- Experimental: NMEA 0183 sentence framer (split-anywhere feeding, checksum, length limit,
  recovery and rejection counters), field splitting and exact value parsers, decoders for
  RMC, GGA, ZDA, GSA, GSV, GNS and GBS, generic proprietary sentences, ST's $PSTMPPSDATA,
  $PSTMUTC, $PSTMPOSHOLD and $PSTMPPS replies as the Quectel LC99T documents them, and a
  sentence writer with the $PSTMPPS, $PSTMSETPAR, $PSTMSAVEPAR and $PSTMRESTOREPAR commands.
