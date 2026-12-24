# Changelog: charconv

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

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
