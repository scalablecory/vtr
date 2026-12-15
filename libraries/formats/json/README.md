# json

Status: experimental (0.1.0). Decision 0109.

Names: target `vtr::json`, include `<vtr/json/...>`, namespace `vtr::json`.

JSON (RFC 8259) read and written in document order, with no document tree and no
allocation: a pull reader over a text in caller memory and a writer into a caller's
sink, with exact numbers. Portable and freestanding (it needs only `core`, and
`charconv` for the numbers' values), and useful without HTTP; `web`'s JSON binding is built on it. It is not a DOM, a schema validator
or a JSON Pointer evaluator.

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

API: `vtr/json/reader.hpp` (`basic_reader`, `reader`, `reader_options`, `token`,
`path_element`), `vtr/json/writer.hpp` (`basic_writer`, `writer`, `writer_options`,
`sink`, `buffer_sink`), `vtr/json/number.hpp` (`to_integer`, `to_double`),
`vtr/json/string.hpp` (`unescape`, `raw_equals`),
`vtr/json/pointer.hpp` (`format_pointer`), `vtr/json/error.hpp` (`error`, `describe`).

```cpp
namespace json = vtr::json;
json::reader r(body);                                    // body outlives r
for (json::token t = r.next(); t != json::token::end; t = r.next())
  if (t == json::token::number)
    total += json::to_integer<std::int64_t>(r.text()).value_or(0);
char out[256];
json::writer w{json::buffer_sink{out}};
w.begin_object(); w.key("total"); w.value(total); w.end_object();
if (w.complete()) send(w.out().view());                  // else w.failure() says why
```

Example: `examples/json_example.cpp` (an item read from a body with its members in any
order, an unknown member skipped and a bad one named by its pointer; a response written).

Standards: RFC 8259 (JSON); RFC 6901 (JSON Pointer, writing only); Unicode 15.0 section
3.9 (UTF-8 well-formedness, Table 3-7).

Untrusted input: JSON text from any peer; fuzzed by `json_read_fuzz` (number text
alone by `charconv_fuzz`).
Footprint gate: `json_footprint`.
Compliance matrices (`research/protocols/compliance/`): `rfc8259.md`, `rfc6901.md`.

### A typed binding over it

Decision 0108's `vtr::web-json` maps a described type to JSON with these parts and no
other: to read a `T` from a request body, a reader with `track_path` walks the type's
description (a loop per object: `next()` for each member name, `raw_equals` against the
described names, the member's reader recursively, `skip()` for an unknown member, a bit
per member to refuse a duplicate or a missing one); `to_integer<M>` and `to_double` give
`out_of_range` and `not_integer` per member type; `string_value` borrows a string from
the body or decodes it into the request's arena. On any refusal, `format_pointer(r.path())`
names the member for the RFC 9457 problem body, which the same writer writes. To answer,
the writer takes the response lease's payload as a `buffer_sink`; `failure()` is
`overflow` when the body does not fit (a 500) or `not_finite` for a NaN (a 500).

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
  nothing more is written, and the calls go on being checked.
Misuse that is the caller's bug panics (`VTR_ASSERT`): a writer call out of structure
(a value with no member name, a member name in an array, a wrong or extra close, a
second top-level value, nesting past `max_depth`). `error`'s `domain_of` and `to_errc` let a caller raise a code as a vtr failure
(a configuration file it cannot start without); no conversion boundary.

## Limits and frames

- Nesting: `max_depth` levels (default 64) for each of the reader and the writer, 1 to
  65,536; one bit a level, plus a `path_element` a level with `track_path` (24 bytes on
  64-bit targets, 12 on 32-bit ones). `sizeof(reader)` is at
  most 96 bytes on x86-64 (checked by `json_reader_test`).
- Texts and strings: no limit but the caller's buffers; offsets are `std::size_t`.
- Numbers: `charconv`'s limits (its README's "Limits and frames").
- Stack: the reader and writer under 100 bytes besides themselves; a number read or
  written takes `charconv`'s stack (up to 2.5 KiB to write a double).
- No coroutines, no frames.

## Known hazards

- **The slowest numbers are a hundred times slower than the usual ones** (`charconv`'s
  README, "Known hazards"): a peer's body of doubles near the ends of the range costs
  up to about 0.9 µs per byte against about 3 ns for ordinary JSON, a 64 KiB body of
  "8e294" about 50 ms of one core (of "8e307", measured: 24 ms). A route that reads
  doubles from a peer bounds it by the body size it accepts (16 KiB is about 12 ms), or
  reads such members as integers.
- A writer's output after a failure is a prefix of the text, not JSON: check
  `complete()` before sending it.

## Not supported

- Text spread over several buffers (resumable tokens): the reader takes one contiguous
  text (decision 0109 item 2).
- Extensions (comments, trailing commas, single quotes, NaN, a byte order mark): refused
  with their `error` (rfc8259.md rows 17 and 21).
- Unpaired surrogates in `\u` escapes: refused (`unpaired_surrogate`), so every decoded
  string is well-formed UTF-8.
- Duplicate member names are not detected; the caller detects them (decision 0109 item
  8).
- Pretty-printing, a document tree, JSON Pointer evaluation, the URI fragment form of a
  pointer, `float` formatted as a float (it is written as the double it converts to).

## Verification

- `json_number_test` (5 cases): RFC 8259's number grammar checked before `charconv`
  converts, and the error codes (the conversions are `charconv_test`'s).
- `json_conformance_test` (5 cases): JSONTestSuite's categories written from its file
  names (72 y_, 128 n_, 23 i_), each read from an exact-size heap copy.
- `json_reader_test` (17 cases): tokens, offsets, the state before `next()`, Table 3-7's
  UTF-8, texts cut off inside longer buffers, strings, `skip`, depth and paths.
- `json_writer_test` (15 cases): structure, escapes, numbers, characters refused, a full
  sink at every length, `buffer_sink` at its exact size, misuse panicking, a round trip.
- `json_read_fuzz`: strings decoded, numbers against strtod and strtoll, `skip()`
  against a full read, the text rewritten and read back the same.
- `json_fuzz_check_test` (3 cases): the fuzz target's `skip()` oracle
  (`fuzz/read_fuzz_skip.hpp`) on hand-built token lists.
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
| read a 64 KiB body of "8e307", converting every number * | 24,142,323 |

\* Taken later the same day, under the lock at a 1-minute load of 1.92 to 4.58 (the
machine did not get under 1 in an hour; another worker was building).

One number each way, against libstdc++ and glibc: `charconv`'s README, "Benchmarks".
