# Changelog: charconv

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- `text<N>()` is an empty text, so that a plain struct may have one as a member.
  Usage guide unchanged: its texts are made from numbers.
- `format_integer` writes its digits where they belong, from the last to the first, with
  no call of `memset` (of no bytes, for most numbers) and `memcpy`. Of the 125 calls of
  memory functions that hello_web's image made to answer `/`, 59 are gone. A number of
  seven digits takes 171 instructions, not 201 (Clang), and 210, not 236 (GCC); the
  writer is 33 bytes smaller on x86-64 and 64 on AArch64. The texts are the same.
  Usage guide unchanged: nothing that a caller sees is different.
- The usage guide's first program, `charconv_first`, adds up what somebody types behind
  its name, in place of texts that are written in it, and fails when it left one out.
- A number becomes a text in one call (decision 0253): `digits`, `hex`, `fixed` and
  `shortest` return an object that holds the characters and a zero (`text.hpp`), with room
  for every value of the type. `fixed` rounds to 15 digits with an exponent from 1e17 on.
- `to_float` and `format_float`: a `float` read without a second rounding, and written in
  its own shortest digits (0.1f is `0.1`).
- `format_integer`, `format_double`, `format_fixed` and `format_float` are
  `[[nodiscard]]`: 0 means that the number did not fit. `format_hex` is not, because its
  callers write into arrays that always have room.
- An example with a line of a server's log, and the others without arrays.
- The time of `to_double` and `format_double` hardly depends on the number any more
  (decision 0253): the shortest digits by Schubfach, texts of up to 19 digits by Lemire's
  method, both on one table of 840 bytes. The texts and the bits are what they were. On
  one machine with other work on it, `1e-323` went from 2.1 µs to 15 ns to read, the
  largest double from 13 µs to 51 ns to write, and 0.1 from 281 to 38 ns. `format_double`
  no longer needs the 800-digit decimal, nor its 3 KB of stack. With Clang on x86-64 a
  program that only writes doubles shrinks by about 2.5 KB, and one that only reads them
  grows by about 1.2 KB. Known hazards (README): "A long text can be built to be slow to
  read" replaces "The slowest numbers are a hundred times slower than the usual ones".
- `hex.hpp`: unsigned integers to and from hexadecimal text (`hex_to_integer`,
  `format_hex`, `hex_digit`), for the color libraries first.
  Usage guide unchanged: its reader has decimal numbers, and `color`'s guide shows
  hexadecimal at work.
- A usage guide (`USAGE.md`) and three examples in place of `integer_only.cpp`.
- Doubles are checked against exact rational arithmetic (`charconv_exact_oracle`), on
  the no-OS presets' own arithmetic (`charconv_values_qemu`), and at the interval ends
  of doubles whose midpoints are short decimals; the fuzz target's grammar oracle moved
  to `fuzz/charconv_fuzz_grammar.hpp` with a unit test. The README's stack figures are
  measured (up to 3.0 KiB for `format_double`) and its read-twice timing remeasured.

- `format_integer` writes through one never-inlined writer, `detail::format_decimal`,
  shared by every type and call site: inlined, it grew hello_web by about 5 KB once
  the callers moved onto it.
- Experimental: number to and from text for every component, freestanding. Moved from
  `json` (decision 0109's numbers): `to_integer` exact for every integer type up to 64
  bits, `to_double` correctly rounded and `format_double` shortest, by exact decimal
  arithmetic, with their tests, fuzz target and benchmark cases. The grammar is no
  longer JSON's: leading zeros are allowed, a point may have digits on one side only
  ("1.", ".5"), and an unsigned type takes no sign; `json` checks RFC 8259's grammar
  before it calls these.
- `format_integer` (every width, zero-padded to a minimum on request) and
  `max_integer_chars`; `format_fixed` (a given number of fraction digits, correctly
  rounded, as glibc's `printf("%.*f")`) with `max_fixed_chars` and
  `max_fraction_digits`. An integer-only program links no double code
  (`charconv_integer_only_footprint`).
- `charconv_test` reads texts a hair over a tie at every binary exponent: it fails when
  `to_double`'s first attempt counts fewer nines as too close to call (`half_window` of
  43 or more).
