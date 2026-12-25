# json

Status: experimental (0.1.0). Decision 0109.

Names: target `vtr::json`, include `<vtr/json/...>`, namespace `vtr::json`.

JSON (RFC 8259) read and written in document order, with no document tree and no
allocation: a pull reader over a text in caller memory and a writer into a caller's
sink, with exact numbers. Portable and freestanding (it needs only `core`, and
`charconv` for the numbers' values), and useful without HTTP; `web`'s JSON binding is
built on it. It is not a DOM, a schema validator or a JSON Pointer evaluator.
[USAGE.md](USAGE.md) shows it in use.

- One token per `next()`: begin and end of objects and arrays, member names, strings,
  numbers, literals, the end of the text, or an error with its code and byte offset.
- Every text validated as it is read: grammar, UTF-8, escapes, surrogate pairs, nesting
  depth (`max_depth`, a template argument).
- Strings handed out raw, then borrowed (no escape) or decoded into the caller's buffer;
  member names matched against known ones with no buffer (`raw_equals`).
- `skip()` passes over a member's value or a whole container.
- Optionally (`track_path`), the path of the current value, written as an RFC 6901 JSON
  Pointer (`format_pointer`) to name a bad member.
- A writer that places commas, colons and brackets, escapes strings, refuses ill-formed
  UTF-8 and non-finite numbers, and reports a full sink, all as values.
- Integers exact to 64 bits in any integer type; doubles read correctly rounded and
  written as the shortest text that reads back (`charconv` converts, after RFC 8259's
  number grammar is checked here).
- Described types (decision 0110): a `static constexpr auto json = json::fields("name",
  &T::member, ...)` beside the members, checked when it compiles (a name empty, repeated
  or not plain ASCII, or one member under two names, is an error; `fields()` is an empty
  object), read with `json::read<T>` (every refusal a value with the bad member's JSON
  Pointer) and written with `json::write`; `json::bounded` for arrays and text of a
  peer-chosen length.

API: `vtr/json/reader.hpp` (`basic_reader`, `reader`, `reader_options`, `token`,
`path_element`), `vtr/json/writer.hpp` (`basic_writer`, `writer`, `writer_options`,
`sink`, `buffer_sink`), `vtr/json/number.hpp` (`to_integer`, `to_double`),
`vtr/json/string.hpp` (`unescape`, `raw_equals`),
`vtr/json/pointer.hpp` (`format_pointer`), `vtr/json/error.hpp` (`error`, `describe`),
`vtr/json/fields.hpp` (`fields`, `described`, `refuse_unknown`, `type_t`),
`vtr/json/bind.hpp` (`read`, `read_result`, `read_failure`, `write`, `readable`,
`writable`, `depth`), `vtr/json/bounded.hpp` (`bounded`).

```cpp
namespace json = vtr::json;
json::reader r(body);                                    // body outlives r
json::token t = r.next();
for (; t != json::token::end && t != json::token::error; t = r.next())
  if (t == json::token::number)
    total += json::to_integer<std::int64_t>(r.text()).value_or(0);
if (t == json::token::error) refuse(*r.failure());       // after an error `end` never comes
char out[256];
json::writer w{json::buffer_sink{out}};
w.begin_object(); w.key("total"); w.value(total); w.end_object();
if (w.complete()) send(w.out().view());                  // else w.failure() says why
```

Examples: `examples/json_first.cpp` (a server's settings, and what is wrong with them),
`examples/json_where.cpp` (nested lists, and the line and column of a mistake),
`examples/json_forecast.cpp` (one value, and a list of any length, out of a large text),
`examples/json_write.cpp` (into an array, a `std::string` and a file).

Standards: RFC 8259 (JSON); RFC 6901 (JSON Pointer, writing only); Unicode 15.0 section
3.9 (UTF-8 well-formedness, Table 3-7).

Untrusted input: JSON text from any peer; fuzzed by `json_read_fuzz` (number text alone by `charconv_fuzz`, `json::read` by `web_json_fuzz`).
Footprint gate: `json_footprint`.
Compliance matrices (`research/protocols/compliance/`): `rfc8259.md`, `rfc6901.md`.

### A typed binding over it

`json::read<T>(text, store)` (`bind.hpp`) walks a reader with `track_path` along T's
description: a loop per object (`next()` for each member name, `raw_equals` against the
described names, the member's value recursively, `skip()` for an unknown member, a flag
per member to refuse a duplicate or a missing one); `to_integer<M>` and `to_double` per
member type; a `std::string_view` borrowed from the text or decoded into `store` (any
type with `allocate(bytes, align)`, such as an arena), a `bounded<char, N>` decoded into
itself. A refusal is a `read_failure`: its `error` (the reader's, or `wrong_type`,
`missing_member`, `duplicate_member`, `unknown_member`, `too_long`), its offset, and
`format_pointer(r.path())` in the store (with a missing member's name appended; a text
that breaks where an object's or array's `,` or close is due names that container).
`json::write(writer, value)` writes the same description back. `vtr::web-json` maps these
to HTTP (decision 0108 items 1 to 7).

## Files

- `include/vtr/json/reader.hpp`: `basic_reader`, its options, `token` and `path_element`.
- `include/vtr/json/detail/reader_impl.hpp`: the reader's template bodies.
- `include/vtr/json/writer.hpp`: `basic_writer`, its options, the `sink` concept and
  `buffer_sink`.
- `include/vtr/json/detail/writer_impl.hpp`: the writer's template bodies and string
  escapes.
- `include/vtr/json/number.hpp`: the number grammar's scanner, and `to_integer` and
  `to_double`, which check it and call `charconv`.
- `include/vtr/json/string.hpp`: escape parsing, `unescape` and `raw_equals`.
- `include/vtr/json/pointer.hpp`: `format_pointer`.
- `include/vtr/json/error.hpp`: `error`, `describe`, its error domain.
- `include/vtr/json/detail/utf8.hpp`: UTF-8 well-formedness and encoding.
- `include/vtr/json/fields.hpp`: `fields`, `field_list`, `described`, `refuse_unknown`,
  `type_t`.
- `include/vtr/json/bounded.hpp`: `bounded`.
- `include/vtr/json/bind.hpp`: `read`, `write`, `read_failure`, the `readable` and
  `writable` concepts, `depth`.
- `include/vtr/json/detail/bind_read.hpp`: `read`'s walk (`binder`).
- `include/vtr/json/detail/bind_write.hpp`: `write`'s walk.
- `src/pointer.cpp`: `format_pointer`.

## Ownership, cancellation, allocation

The caller owns everything: the reader borrows the text (it must outlive the reader and
every view `text()`, `string_value()` and `path()` return: member names in the path point
into it), `string_value`, `unescape` and `format_pointer` write only into the caller's
buffer, and the writer owns its sink by value (`buffer_sink` borrows the caller's span,
which must outlive it). Nothing allocates, nothing suspends, there is nothing to cancel:
every call runs to completion on the caller's stack. A reader or writer is for one thread
at a time.

### Errors

Nothing in this library throws. Every refusal is a value, because the input is a peer's
at line rate (decision 0096 item 4) or the outcome is the caller's to map:
- the reader: `token::error`, with `failure()` (one `error` code) and `offset()`; it stays
  there (every later `next()` returns `token::error`). Before the first `next()`,
  `current()` is `token::none`, `failure()` is empty and `offset()` is 0;
- `to_integer`, `to_double`, `unescape`, `format_pointer`, `string_value`:
  `std::expected<..., error>`;
- the writer: the first `overflow`, `invalid_utf8` or `not_finite` is kept in `failure()`,
  nothing more is written, and the calls go on being checked;
- `read`: `std::expected<T, read_failure>`; `write` records in its writer.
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
- Described member types other than `fields.hpp`'s list (`float`, `char`, `std::string`,
  containers that allocate, optional elements of an array): a compile error.
- Pretty-printing, a document tree, JSON Pointer evaluation, the URI fragment form of a
  pointer, `float` formatted as a float (it is written as the double it converts to).

## Verification

Test by test: [tests/README.md](tests/README.md).

- The reader: `json_reader_test`, `json_number_test`, and `json_conformance_test`
  (JSONTestSuite's categories written from its file names).
- The writer: `json_writer_test`, and `json_gnu_test` with the compiler's extensions on.
- Described types: `json_fields_test`, and `json_fields_refused_*` for descriptions that
  do not compile.
- Random text: `json_read_fuzz` (its `skip()` oracle: `json_fuzz_check_test`), and
  `web_json_fuzz` in `web-json` for `read`.
- The guide's programs: `json_first_runs`, `json_where_runs`, `json_forecast_runs` (a text
  cut off inside a number) and `json_write_runs`.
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
