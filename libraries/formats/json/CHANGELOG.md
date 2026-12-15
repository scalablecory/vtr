# Changelog: json

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Experimental (decision 0109): `basic_reader`, a pull reader validating RFC 8259's
  grammar, UTF-8, escapes and surrogate pairs, with a depth limit and an optional path;
  `basic_writer` over any all-or-nothing sink (`buffer_sink`), escaping strings and
  refusing ill-formed UTF-8 and non-finite numbers as values; `to_integer` exact for every
  integer type; `to_double` correctly rounded and `format_double` shortest, by exact
  decimal arithmetic; `unescape` and `raw_equals`; `format_pointer` (RFC 6901).
- `basic_writer::value` refuses the character types at compile time (a deleted
  overload): `value('a')` wrote 97 through `value(double)`. `signed char` and `unsigned
  char` stay integers.
- `token::none`: the reader's `current()` before the first `next()`, with `failure()`
  empty and `offset()` 0 (it said `token::error` and `unexpected_end`, and `offset()`
  subtracted from a null pointer).
- `to_double`'s exact path scales by up to 60 bits a pass instead of 27, so numbers near
  the ends of the range read about twice as fast.
