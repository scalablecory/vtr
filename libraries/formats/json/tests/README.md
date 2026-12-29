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
  extensions on and off, `__int128`, `__float128` and a 64-bit enumeration are refused.
- `json_fields_test`: described types read and written, every member kind, round trips,
  escapes and surrogate pairs, each refusal's code and pointer, a text cut off (after a
  member's value: the object's pointer), a full store, the names and members a description
  accepts, an empty type, and a read beside namespace-scope functions named like the
  walk's locals (GCC 14.2 crashed).
- `json_containers_test` (12 cases): strings, lists and maps read and written, also with
  an allocator of their own; `or_default` for an absent member and not for a `null`;
  `at_most` at its last length and one past it; a refusal inside a container; `members`
  with 0 to 32 members of every kind; a list that makes its elements as it is gone
  through, each made once; `null_when_empty`, alone and with the other words; which types
  are read, written and own what they hold.
- `json_one_call_test` (22 cases): `place_of`, `explain` (control characters, characters
  that turn the reading direction, long lines, empty ones), `read_at` with every form of
  pointer and a text that is broken before and behind the value, `each`, `to_text`,
  `find`, `more`, `read_next`, and a list in the store, also a store that is full.
- `json_memory_test` (9 cases): every byte that the containers and the store are asked
  for, against `most_memory`, for the texts that take most and for ones that are refused;
  one piece for a list; the heap full at each point in turn, and an element that throws,
  with nothing lost. The first case checks the counting itself: what Microsoft's
  `std::allocator` adds to a piece of 4096 bytes or more is not in it, nor a refusal's
  pointer.
- `json_names_test` (9 cases): an enumeration read and written by its names, in a struct,
  a list, a map and an optional, in a class, without a heap; an unknown name refused with
  the names there are, by `read`, `read_at`, `each` and `explain`; names with escapes; a
  value without a name; the memory and the failure's type of types with and without one.
- `json_room_test` (9 cases): the dearest texts of a room's length, 20,000 random ones,
  whole, cut off and broken, lists of several alignments; the place of a refusal's
  pointer, and of a refused name of 32 bytes and of 33; a longer text; `clear`; pieces
  that do not fit.
- `json_fields_refused_*` (20): a description with a name that is not plain ASCII, a name
  twice, or a member under two names, a struct that `members` cannot take apart, a type
  that `read(text)` refuses, a `null_when_empty` around a member that is never empty, an
  enumeration without names, and names that are given twice
  or for two enumerations: each fails with the message that says what to do. One with no
  members compiles.
- `json_read_fuzz`: strings decoded, numbers against strtod and strtoll, `skip()` against
  a full read, the text rewritten and read back the same.
- `json_bind_fuzz`: a text read into a struct that owns and into one that borrows, by
  `read`, `read_at` and `each`, agree on the value or on the mistake; what was read is
  written and read back the same; memory stays within `most_memory`.
- `json_fuzz_check_test` (6 cases): both targets' oracles (`fuzz/read_fuzz_skip.hpp`,
  `fuzz/bind_fuzz_check.hpp`) on input whose answer is known.
- `json_first_runs`, `json_backup_runs`, `json_forecast_runs`, `json_board_runs`,
  `json_write_runs`: the guide's programs print what the guide shows.
- `web_json_fuzz` (in `web-json`): `read` on any text, an accepted value rewritten and
  reread to the same text.
- `mutations.json`: a change to the code for each behaviour, and the test that notices it.
