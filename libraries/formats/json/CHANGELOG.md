# Changelog: json

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Any class with `size()`, `begin()` and `end()` is written as a list, one element at a
  time: a `std::deque`, a `std::set`, a list that makes its elements as it is gone
  through. None of them is read. `json::null_when_empty(&page::next)` writes `null` for an
  empty optional member, which is left out otherwise. The usage guide has both.
- What finds the names of a struct's members is a library of its own, `members`, which
  this one needs. `json::members` is as it was.

Usage guide unchanged: a program that uses `json` sees no difference.

- The example `json_first` refuses fewer than no workers.
- The guide's first program reads its settings from a file, and names the file in what it
  says about a mistake.
- Enumerations by their names: `json::names("debug", level::debug, ...)` in a function
  `json_names(level)` beside the type (`vtr/json/names.hpp`). The errors `unknown_name`
  and `unnamed_value`; the refusal of a type with an enumeration is a
  `named_read_failure`, whose `names` say which there are, as `mistake::names` and
  `explain` do. Other types are read, refused and written as before, by the same code.
- `json::room<T, N>` (`vtr/json/memory.hpp`): memory for one T out of any text of N bytes,
  in place of a size worked out by hand.
- For a program with a heap (decision 0255), in `vtr/json/json.hpp`: `read<T>(text)`,
  `read_at`, `each`, `explain`, `place_of`, `to_text`, `string_sink` and `most_memory`.
  Described members may be `std::string`, `std::vector`, `std::map` and `float`;
  `members()` takes the names from the struct, `or_default` and `at_most` stand around a
  member. The usage guide is written around them. Known hazards (README): "A short text
  can fill much memory", "With `members`, renaming a member of the struct renames it in
  the JSON", "A `std::string_view` or `std::span` member points into the text or the
  store".
- Without a heap: `basic_reader::find`, `more`, `refuse` and `rest`; `read_next`;
  `std::span<const T>` as a member that is read, its elements in the store; `to_float`;
  `basic_writer::single`; `writer_options::indent`. What the calls that were there read,
  refuse and write is as it was. `read(text, store)` is `noexcept` for every struct that
  has no container with memory of its own and no default value that may throw, and only
  for those: before, such a default value ended the program. `json_fields` may return
  `members()`, too.
- `basic_writer::value` of a floating type of more than 64 bits but `long double`
  (`__float128`, `std::float128_t`) does not compile: it was rounded to a `double`.
- Numbers near the ends of a double's range are read and written as fast as others (see
  `charconv`'s changelog). Known hazards (README): "A long number can be built to be slow
  to read" replaces "The slowest numbers are a hundred times slower than the usual ones".
- The guide's programs read with an arena over the heap (`alloc::arena_from`), which has
  no size to guess; the guide says when to give it a room.
- A usage guide (`USAGE.md`) and four examples in place of the one that there was. The
  README's list of tests moved to `tests/README.md`, and its stack figures are measured.
- `basic_reader` no longer hands out a number that ends with the text inside an array or
  object: `next()` is `error` (`unexpected_end`) there, one call earlier than it was. Of
  `{"t":-3.5}` cut after `-3` it handed out `-3`. `read`'s results are as they were. Known
  hazards (README): "A number that is the whole text cannot show that its end is missing".
- An integer of more than 64 bits, as `basic_writer::value`'s argument or as a described
  member, does not compile. With the compiler's extensions on (`-std=gnu++23`, CMake's
  default) `__int128` was taken as an integer and its low 64 bits were written; without
  them, and on Windows, it was rounded to a `double`.
- `basic_writer::value` of an unscoped enumeration of 64 bits does not compile: it was
  rounded to a `double`. Pass its number (`std::to_underlying`).
- Experimental (decision 0109): `basic_reader`, a pull reader validating RFC 8259's
  grammar, UTF-8, escapes and surrogate pairs, with a depth limit and an optional path;
  `basic_writer` over any all-or-nothing sink (`buffer_sink`), escaping strings and
  refusing ill-formed UTF-8 and non-finite numbers as values; `to_integer` exact for every
  integer type; `to_double` correctly rounded and `format_double` shortest, by exact
  decimal arithmetic; `unescape` and `raw_equals`; `format_pointer` (RFC 6901).
- `basic_writer::value` refuses the character types at compile time (a deleted
  overload): `value('a')` wrote 97 through `value(double)`. `signed char` and `unsigned
  char` stay integers.
- `basic_writer::value` for an integer is `[[gnu::noinline]]`: one copy per integer type.
  Clang inlined its digit loop into every caller once the sink's write grew a call
  (`web-json`'s response sink, decision 0124 item 1: hello_web's metrics lambdas 472 to
  3248 bytes each).
- `token::none`: the reader's `current()` before the first `next()`, with `failure()`
  empty and `offset()` 0 (it said `token::error` and `unexpected_end`, and `offset()`
  subtracted from a null pointer).
- `to_double` tries a 60-digit decimal before the 800-digit one (which runs only when
  the first is too close to a half to call) and scales by up to 60 bits a pass instead
  of 27: numbers near the ends of the range read 4 to 11 times faster (8e307: 25 µs to
  2.2 µs).
- The conversions moved to `charconv` (`vtr::charconv`): `to_integer` and `to_double`
  check RFC 8259's grammar and call it; `format_double`, `max_double_chars` and
  `json_number_fuzz` are `charconv`'s now. `to_integer` no longer takes the character
  types.
- `json_read_fuzz`'s `skip()` oracle is a header of its own (`fuzz/read_fuzz_skip.hpp`)
  with a unit test, `json_fuzz_check_test`.
- Described types (decision 0110): `fields`, `described`, `refuse_unknown`, `bounded`,
  `read<T>` (refusals as `read_failure` with a JSON Pointer) and `write`; the `error`
  codes `wrong_type`, `missing_member`, `duplicate_member`, `unknown_member` and
  `too_long`.
- `fields` refuses one member pointer under two names at compile time (a body naming both
  set the member twice without `duplicate_member`), and `fields()` with no members
  compiles, describing an empty object (it failed inside `<tuple>`).
- `read<T>` compiles under GCC 14.2 in a program with a function named `count` (or
  `desc`) at namespace scope: the walk sizes its member array with a qualified constant
  rather than a local one, which crashed the compiler.
- After an error where a container's `,` or close is due (the text cut off right after a
  value included), `path()` and `read`'s pointer name the container: `{"name":"a"` is
  refused with "", not "/name".
- `json_bench`'s smoke run (`--quick`) makes 10 passes over its documents, not 1000.
