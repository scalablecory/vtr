# json's tests, one by one

The summary is in the component's [README](../README.md#verification).

- `json_number_test`: RFC 8259's number grammar checked before `charconv` converts, and
  the error codes (the conversions are `charconv_test`'s).
- `json_conformance_test`: JSONTestSuite's categories written from its file names (72 y_,
  128 n_, 23 i_), each read from an exact-size heap copy.
- `json_reader_test`: tokens, offsets, the state before `next()`, Table 3-7's UTF-8, texts
  cut off inside longer buffers (every prefix of each form of number, in arrays and
  objects), strings, `skip`, depth and paths (after an error where a `,` or close is due:
  the container's).
- `json_writer_test`: structure, escapes, numbers, characters refused, a full sink at
  every length, `buffer_sink` at its exact size, misuse panicking, a round trip.
- `json_gnu_test`, whose one case `json_writer_test` runs too: with the compiler's
  extensions on and off, `__int128` and a 64-bit enumeration are refused.
- `json_fields_test`: described types read and written, every member kind, round trips,
  escapes and surrogate pairs, each refusal's code and pointer, a text cut off (after a
  member's value: the object's pointer), a full store, the names and members a description
  accepts, an empty type, and a read beside namespace-scope functions named like the
  walk's locals (GCC 14.2 crashed).
- `json_fields_refused_*`: a description with a name that is not plain ASCII, a name
  twice, or a member under two names does not compile; one with no members does.
- `json_read_fuzz`: strings decoded, numbers against strtod and strtoll, `skip()` against
  a full read, the text rewritten and read back the same.
- `json_fuzz_check_test`: the fuzz target's `skip()` oracle (`fuzz/read_fuzz_skip.hpp`) on
  hand-built token lists.
- `web_json_fuzz` (in `web-json`): `read` on any text, an accepted value rewritten and
  reread to the same text.
- `mutations.json`: a change to the code for each behaviour, and the test that notices it.
