# Changelog: charconv

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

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
