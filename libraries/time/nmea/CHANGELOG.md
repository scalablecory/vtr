# Changelog: nmea

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- The example `nmea_sky` draws each satellite once, where it was reported last, also from a
  long recording; the examples that read a receiver say when nothing of it came.
- The examples feed whole lines, and the guide says that `feed` takes pieces of any size.
- `writer.hpp` writes its numbers with `charconv::digits`; the sentences are the same.
  Usage guide unchanged: nothing that a caller sees has changed.
- `receiver`, in a header of its own: where the receiver is and what time it is, each with
  how good that is, from the bytes, the machine's clock and the pulse (decision 0249).
  `nmea` depends on `core`, `time` and `timebase` for it. Known hazard: a receiver that is
  wrong from the start.
- `decode<T>`, `degrees`, and decoders for VTG, GLL, GST and TXT. The examples use them.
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
