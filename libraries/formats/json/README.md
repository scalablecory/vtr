# json

Status: experimental (0.1.0). Decisions 0109, 0110 and 0255.

Names: target `vtr::json`, include `<vtr/json/...>`, namespace `vtr::json`.

JSON (RFC 8259) read into a program's own structs and written from them, in one call each,
with a mistake shown at its place in the text. Below that are a pull reader and a writer
that allocate nothing, for a program without a heap; it needs only `core`, and `charconv`
for the numbers' values. It is useful without HTTP, and `web`'s JSON binding is built on
it. It is not a document tree or a schema validator. [USAGE.md](USAGE.md) shows it in use.

With a heap (`vtr/json/json.hpp`):

- `json::read<T>(text)` into a struct with `std::string`s, lists, maps and optionals;
  `read_at<T>` for one value deep in a text, by its JSON Pointer; `each<T>` for a list of
  any length, one element at a time.
- `json::explain(text, mistake)`: the line, the column, what is wrong and the line itself.
- `json::to_text(value)`, on one line or indented.
- `json::members()` describes a struct by its members' own names; `or_default`, `at_most`
  and `null_when_empty` say what is special about one.
- `json::names("debug", level::debug, ...)` in a function beside an enumeration: it is
  read and written by its names, and a mistake says which there are.
- `json::most_memory<T>(bytes)`: the most memory that a stranger's text can take, known
  while compiling.

Without one (`vtr/json/bind.hpp`, `vtr/json/reader.hpp`, `vtr/json/writer.hpp`):

- One token per `next()`: begin and end of objects and arrays, member names, strings,
  numbers, literals, the end of the text, or an error with its code and byte offset.
- Every text validated as it is read: grammar, UTF-8, escapes, surrogate pairs, nesting
  depth (`max_depth`, a template argument).
- Strings handed out raw, then borrowed (no escape) or decoded into the caller's buffer;
  member names matched against known ones with no buffer (`raw_equals`).
- `skip()` passes over a member's value or a whole container; `find(name)` goes to a
  member, `more()` runs a loop over a list, and `read_next<T>` reads a struct out of the
  middle.
- Optionally (`track_path`), the path of the current value, written as an RFC 6901 JSON
  Pointer (`format_pointer`) to name a bad member.
- A writer that places commas, colons and brackets, escapes strings, refuses ill-formed
  UTF-8 and non-finite numbers, and reports a full sink, all as values.
- Integers exact to 64 bits in any integer type; doubles read correctly rounded and
  written as the shortest text that reads back (`charconv` converts, after RFC 8259's
  number grammar is checked here).
- Described types (decision 0110): a
  `static constexpr auto json = json::fields("name", &T::member, ...)` beside the members,
  checked when it compiles (a name empty, repeated or not plain ASCII, or one member under
  two names, is an error; `fields()` is an empty object), read with
  `json::read<T>(text, store)` (every refusal a value with the bad member's JSON Pointer)
  and written with `json::write`; `json::bounded` for arrays and text of a peer-chosen
  length, `std::span<const T>` for a list whose elements go to the store.
- `json::room<T, N>`: a store of the size that no text of N bytes fills.

API: `vtr/json/json.hpp` (everything), which is `vtr/json/read.hpp` (`read(text)`,
`read_at`, `each`, `mistake`, `explain`), `vtr/json/text.hpp` (`to_text`, `indented`,
`string_sink`), `vtr/json/place.hpp` (`place_of`), `vtr/json/memory.hpp` (`most_memory`,
`room`), `vtr/json/members.hpp` (`members`), `vtr/json/names.hpp` (`names`, `named`), and
what lies below them: `vtr/json/fields.hpp` (`fields`, `or_default`, `at_most`,
`refuse_unknown`, `described`, `type_t`), `vtr/json/bind.hpp` (`read(text, store)`,
`read_next`, `read_result`, `read_failure`, `named_read_failure`, `write`, `readable`,
`writable`, `owning`, `depth`), `vtr/json/bounded.hpp` (`bounded`), `vtr/json/reader.hpp`
(`basic_reader`, `reader`, `reader_options`, `token`, `path_element`),
`vtr/json/writer.hpp` (`basic_writer`, `writer`, `writer_options`, `sink`, `buffer_sink`),
`vtr/json/number.hpp` (`to_integer`, `to_double`, `to_float`), `vtr/json/string.hpp`
(`unescape`, `raw_equals`), `vtr/json/pointer.hpp` (`format_pointer`),
`vtr/json/error.hpp` (`error`, `describe`, `describe_without_names`).

```cpp
struct settings {
  std::string target;
  std::uint16_t keep_days = 30;
  static constexpr auto json =
      vtr::json::members(vtr::json::or_default(&settings::keep_days));
};
const auto wanted = vtr::json::read<settings>(text);
if (!wanted) // the line, the column, and the line itself
  std::println("{}", vtr::json::explain(text, wanted.error()));
```

Examples: `examples/json_first.cpp` (a program's settings, from a file),
`examples/json_names.cpp` (an enumeration by its names),
`examples/json_backup.cpp` (nested lists, and a mistake shown at its place),
`examples/json_forecast.cpp` (one value, and a list of any length, out of a large text),
`examples/json_board.cpp` (without a heap), `examples/json_write.cpp` (into an array, a
`std::string` and a file).

Standards: RFC 8259 (JSON); RFC 6901 (JSON Pointer); Unicode 15.0 section 3.9 (UTF-8
well-formedness, Table 3-7).

Untrusted input: JSON text from any peer; fuzzed by `json_read_fuzz` and `json_bind_fuzz` (number text alone by `charconv_fuzz`, a request's body by `web_json_fuzz`).
Footprint gate: `json_footprint`.
Compliance matrices (`research/protocols/compliance/`): `rfc8259.md`, `rfc6901.md`.

### A typed binding over it

`json::read<T>(text, store)` (`bind.hpp`) walks a reader with `track_path` along T's
description: a loop per object (`next()` for each member name, `raw_equals` against the
described names, the member's value recursively, `skip()` for an unknown member, a flag
per member to refuse a duplicate or a missing one); `to_integer<M>` and `to_double` per
member type; a `std::string_view` borrowed from the text or decoded into `store` (any type
with `allocate(bytes, align)`, such as an arena), a `bounded<char, N>` decoded into
itself, a container that owns its memory filled in place, a `std::span<const E>` given its
elements in `store`. Such a list is counted in the text first, by its commas, so that it
takes its memory once. Containers are recognized by their shape (`assign`, `emplace_back`,
`try_emplace`), so the header includes none of the standard library's. A refusal is a
`read_failure`: its `error` (the reader's, or `wrong_type`, `missing_member`,
`duplicate_member`, `unknown_member`, `too_long`, `unknown_name`), its offset, and
`format_pointer(r.path())` in the store (with a missing member's name appended; a text
that breaks where an object's or array's `,` or close is due names that container). A type
with an enumeration in it has a `named_read_failure`, with the names there are; for every
other type the failure and the code are what they are without enumerations.
`json::write(writer, value)` writes the same description back. `vtr::web-json` maps these
to HTTP (decision 0108 items 1 to 7).

## Files

- `include/vtr/json/json.hpp`: all of the library, for a program with a heap.
- `include/vtr/json/read.hpp`: `read(text)`, `read_at`, `each`, `mistake` and `explain`.
- `include/vtr/json/detail/read_impl.hpp`: their bodies.
- `include/vtr/json/text.hpp`: `to_text`, `indented` and `string_sink`.
- `include/vtr/json/place.hpp`: `place_of`, an offset's line and column.
- `include/vtr/json/memory.hpp`: `most_memory`, and `room`, a store of that size.
- `include/vtr/json/members.hpp`: `members`, a struct described by its members' own names.
- `include/vtr/json/names.hpp`: `names`, an enumeration's, and the concept `named`.
- `include/vtr/json/detail/shapes.hpp`: what counts as a text, a list and a map.
- `include/vtr/json/reader.hpp`: `basic_reader`, its options, `token` and `path_element`.
- `include/vtr/json/detail/reader_impl.hpp`: the reader's template bodies.
- `include/vtr/json/writer.hpp`: `basic_writer`, its options, the `sink` concept and
  `buffer_sink`.
- `include/vtr/json/detail/writer_impl.hpp`: the writer's template bodies and string
  escapes.
- `include/vtr/json/number.hpp`: the number grammar's scanner, and `to_integer`,
  `to_double` and `to_float`, which check it and call `charconv`.
- `include/vtr/json/string.hpp`: escape parsing, `unescape` and `raw_equals`.
- `include/vtr/json/pointer.hpp`: `format_pointer`.
- `include/vtr/json/error.hpp`: `error`, `describe`, its error domain.
- `include/vtr/json/detail/utf8.hpp`: UTF-8 well-formedness and encoding.
- `include/vtr/json/fields.hpp`: `fields`, `field_list`, `described`, `or_default`,
  `at_most`, `null_when_empty`, `refuse_unknown`, `type_t`.
- `include/vtr/json/bounded.hpp`: `bounded`.
- `include/vtr/json/bind.hpp`: `read(text, store)`, `read_next`, `write`, `read_failure`,
  `named_read_failure`, the `readable`, `writable` and `owning` concepts, `depth`.
- `include/vtr/json/detail/bind_read.hpp`: `read`'s walk (`binder`).
- `include/vtr/json/detail/bind_write.hpp`: `write`'s walk.
- `src/pointer.cpp`: `format_pointer`.

## Ownership, cancellation, allocation

What `read(text)`, `read_at` and `each` return owns all that it holds: a struct with a
`std::string_view` or a span in it does not compile there, and a `mistake` owns its
pointer. The text has to outlive an `each`. They, `to_text` and `explain` allocate from
the heap; a list takes its memory in one piece, and so does a string of the text, unless
it fits into the `std::string` itself. A container with an allocator of its own
(`std::pmr`) takes it from there.

Below them the caller owns everything: the reader borrows the text (it must outlive the
reader and every view `text()`, `string_value()` and `path()` return: member names in the
path point into it), `string_value`, `unescape` and `format_pointer` write only into the
caller's buffer, and the writer owns its sink by value (`buffer_sink` borrows the caller's
span, which must outlive it). `read(text, store)` borrows from the text and the store, and
allocates only what the struct's own containers do. Nothing suspends, there is nothing to
cancel: every call runs to completion on the caller's stack. A reader or writer is for one
thread at a time.

### Errors

A text is never thrown at the caller. Every refusal of one is a value, because the input
is a peer's at line rate (decision 0096 item 4) or the outcome is the caller's to map.
What throws:
- a call that fills a container that owns its memory (`read(text)`, `read_at`, `each`,
  `read(text, store)` and `read_next` of such a struct), and `explain`: `std::bad_alloc`
  when the heap is full, and what the container's own allocator or element throws. What
  the call had built is freed; the text and the store are as they were. What a struct's
  own default values throw comes out of the same calls. For a struct with neither,
  `read(text, store)` and `read_next` are `noexcept`;
- `to_text`: `invalid_argument` (`not_finite`) for a NaN or an infinity, `malformed_data`
  (`invalid_utf8`) for a string that is not UTF-8, `out_of_space` (`overflow`) when there
  is no memory for the text. `write` with a `string_sink` keeps the same three as values.

The values:
- the reader: `token::error`, with `failure()` (one `error` code) and `offset()`; it stays
  there (every later `next()` returns `token::error`). Before the first `next()`,
  `current()` is `token::none`, `failure()` is empty and `offset()` is 0;
- `to_integer`, `to_double`, `unescape`, `format_pointer`, `string_value`:
  `std::expected<..., error>`;
- the writer: the first `overflow`, `invalid_utf8` or `not_finite` is kept in `failure()`,
  nothing more is written, and the calls go on being checked;
- `read(text)`, `read_at` and each round of `each`: `std::expected<T, mistake>`; after a
  mistake `each` ends;
- `read(text, store)` and `read_next`: `std::expected<T, read_failure>`; a store that is
  full is `overflow`; `write` records in its writer.
Misuse that is the caller's bug panics (`VTR_ASSERT`): a writer call out of structure
(a value with no member name, a member name in an array, a wrong or extra close, a
second top-level value, nesting past `max_depth`). `error`'s `domain_of` and `to_errc` let
a caller raise a code as a vtr failure (a configuration file it cannot start without); no
conversion boundary.

## Limits and frames

- Nesting: `max_depth` levels (default 64) for each of the reader and the writer, 1 to
  65,536; one bit a level, plus a `path_element` a level with `track_path` (24 bytes on
  64-bit targets, 12 on 32-bit ones). `sizeof(reader)` is at
  most 96 bytes on x86-64 (checked by `json_reader_test`).
- Texts and strings: no limit but the caller's buffers; offsets are `std::size_t`.
- `read<T>`: a reader of `depth<T> + extra_depth` levels with a path (on the stack), T
  itself twice (the value and its `std::expected`), and in the store each escaped
  string's raw size and, on a refusal, the pointer (at most twice the path's raw names
  plus 21 bytes an index). An `alloc::arena` over a caller's array keeps part of it for
  itself: 100 bytes more than the text is long hold every string of it.
- `read_at` and `each`: at most 64 levels above the value, or above the list.
- `members`: at most 32 members.
- `explain` shows at most 72 characters of the line, and of the pointer.
- Memory for a struct with lists: at most `json::most_memory<T>(bytes)`, for any text. How
  much that is depends on the struct ("Known hazards"). A `json::room<T, N>` is that much,
  the longest pointer that T's own names can make (32 bytes of a refused one), and where
  T's lists have elements of more than one alignment, what these can lose between them.
- Numbers: `charconv`'s limits (its README's "Limits and frames").
- Stack: the reader and writer under 100 bytes besides themselves; a double read or
  written takes `charconv`'s stack (under 0.5 KiB, and up to 1.3 KiB to read some texts of
  more than 19 digits). `read` of a described type of 32 bytes with a double took 1.9 KB
  in all with g++-14 and 3.3 KB with clang++-20 (x86-64, `-O2`, the stack painted and
  counted, 2026-12-24, when every double read took the larger amount).
- No coroutines, no frames.

## Known hazards

- **A long number can be built to be slow to read** (`charconv`'s README, "Known
  hazards"): one with 20 digits or more, close to the middle between two doubles, costs up
  to about 90 ns per byte against about 3 ns for ordinary JSON, so a 64 KiB body of them
  about 6 ms of one core. A route that reads doubles from a peer bounds it by the body
  size it accepts, or reads such members as integers.
- **A number that is the whole text cannot show that its end is missing:** `-3.5` cut
  after `-3` is a valid text. Inside an array or object the reader answers a number that
  the end of the text cuts, or may have cut, with an error. Send a bare number with its
  length.
- **A short text can fill much memory:** a list has an element for every few bytes,
  however large the element is. Measured with texts of 65,000 bytes: `[0,0,...]` takes 2
  bytes of memory for each byte of text into a `std::vector<int>` and 4 into `double`s;
  `["","",...]` into strings of 32 bytes takes 10.7; `[{},{},...]` into structs of 1,012
  bytes in which nothing is required takes 336. Limit the length of the text, hold
  `json::most_memory<T>` of that length in a `static_assert`, and where it is too much
  require a member or put `json::at_most` around the list. `most_memory` does not count
  what a member's own default value takes, once for each struct in a list.
- **With `members`, renaming a member of the struct renames it in the JSON**, and a member
  added later is in the JSON at once, one that nobody outside should see included.
  `fields` names what goes out.
- **A `std::string_view` or `std::span` member points into the text or the store** of
  `read(text, store)`, and is gone with them. `read(text)` refuses to compile with one.
- A writer's output after a failure is a prefix of the text, not JSON: check
  `complete()` before sending it.

## Not supported

- Text spread over several buffers (resumable tokens): the reader takes one contiguous
  text (decision 0109 item 2).
- Extensions (comments, trailing commas, single quotes, NaN, a byte order mark): refused
  with their `error` (rfc8259.md rows 17 and 21).
- Unpaired surrogates in `\u` escapes: refused (`unpaired_surrogate`), so every decoded
  string is well-formed UTF-8.
- Duplicate member names are not detected by the reader; `read` refuses them for a
  described type (decision 0109 item 8).
- Described member types other than `fields.hpp`'s list: a compile error, which names the
  struct and the type. Among them are an enumeration without `json::names`, `char`,
  `std::unordered_map` (a stranger can choose names that collide; take a `std::map`),
  `std::variant`, and a list whose elements are optional (so a `null` in a list is
  refused). A `std::deque`, a `std::set` and any other list are written and not read.
- A document tree: a struct says what the text holds, `basic_reader` takes any other text.
- A pointer's URI fragment form (RFC 6901 6).
- A build without exceptions (`-fno-exceptions`).

## Verification

Test by test: [tests/README.md](tests/README.md).

- The reader: `json_reader_test`, `json_number_test`, and `json_conformance_test`
  (JSONTestSuite's categories written from its file names).
- The writer: `json_writer_test`, and `json_gnu_test` with the compiler's extensions on.
- Described types: `json_fields_test`, `json_containers_test` for those with a heap, and
  `json_fields_refused_*` for what does not compile, each with its message.
- `read`, `read_at`, `each`, `explain`, `to_text`, `find` and `more`:
  `json_one_call_test`.
- Enumerations by their names: `json_names_test`.
- Memory against `most_memory`, and a heap that is full at each point: `json_memory_test`.
  A `room` against the dearest texts and random ones: `json_room_test`.
- Random text: `json_read_fuzz`, `json_bind_fuzz` (their oracles: `json_fuzz_check_test`),
  and `web_json_fuzz` in `web-json`.
- The guide's programs: `json_first_runs`, `json_names_runs`, `json_backup_runs`,
  `json_forecast_runs` (a text cut off inside a number), `json_board_runs` and
  `json_write_runs`.
- Mutations: `tests/mutations.json`.

## Benchmarks

2026-12-15, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads), linux-clang (clang 20,
optimized), not pinned, under the measurement lock (1-minute load 0.99 to 2.26);
`tools/bench/collect.py --runs 5 json_bench`, fastest median of five:

| Benchmark | ns/op |
|---|---|
| read 1000 items (89 KB), tokens only | 219,080 (about 410 MB/s) |
| read 1000 items, decoding strings and converting numbers | 301,359 (about 300 MB/s) |
| write 1000 items (89 KB) | 335,923 (about 265 MB/s) |
| read a 64 KiB body of "8e307", converting every number * | 287,770 |

\* On another machine, 2026-12-25: an AMD Ryzen 9 5950X under WSL2, also under the lock
(1-minute load 0.92 to 0.94). Before `charconv` read such numbers without its exact
decimal it took 11,438,632 there.

One number each way, against libstdc++ and glibc: `charconv`'s README, "Benchmarks".
