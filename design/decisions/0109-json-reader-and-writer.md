# 0109: JSON: a pull reader, a streaming writer, exact numbers, the formats area

- Status: accepted (the owner, 2026-12-15, with the area renamed formats)
- Date: 2026-12-15
- Phase: 12d
- Governs: `libraries/formats/`, `libraries/formats/json/`, `libraries/formats/README.md`,
  `research/protocols/compliance/rfc8259.md`, `research/protocols/compliance/rfc6901.md`,
  `libraries/core/charconv/`

## Context

Phase 12d's `json` item asks for a streaming reader and writer that do not allocate (RFC
8259), useful without HTTP and benchmarked. Hello-web's (a) (decision 0108 items 1 to 7)
is the first consumer: `vtr::web-json` writes a described type straight into a response
lease, reads a typed handler parameter from a request body, and answers a bad body with
an RFC 9457 problem naming the first bad member as an RFC 6901 JSON Pointer. Item 6 asks
for doubles formatted as the shortest text that reads back and read correctly rounded,
in-tree and freestanding (libstdc++'s floating `to_chars` is not in an image).

JSONTestSuite sorts parser behaviour into y_ (must accept), n_ (must refuse) and i_
(RFC 8259 leaves it to the parser). The i_ choices are this record's.

## Alternatives

**(a) Where it lives.** `net` (its consumer is HTTP, but nothing in it is networking: a
configuration file or a log record is JSON too); `core` (the libraries everything stands
on: JSON is not one of them); a new area for data encodings, which `compress` (GAP-9,
whose area is undecided), base64 or CBOR could join.

**(b) Reader shape.** A document tree (allocates, or needs an arena sized for the worst
document); SAX callbacks (the caller's state becomes a state machine; a typed binding is
harder to write than a loop); a pull reader that returns one token per call (the binding
is a recursive walk over the type's description, the reader's state is a bit per level).
Input over several buffers (resumable tokens) against one contiguous text: a request body
is already whole in a lease (413 past the route's limit), and resumable strings need a
copy of the part already seen.

**(c) Path for errors.** The caller rebuilds the path from its own recursion (costs every
binding the bookkeeping, and the reader's error comes from inside a value the binding does
not see); the reader keeps it per level (16 or 24 bytes a level) as an option.

**(d) Numbers.** Doubles handed to the caller as text only (pushes item 6 onto each
consumer); Eisel-Lemire reading and Ryu or Schubfach writing (fast, but 10 KB or more of
128-bit power tables in every image that formats one double); exact decimal arithmetic
(the "simple decimal conversion": an 800-digit decimal shifted by powers of two; Clinger's
exact short path for the common case; Steele and White's shortest digits from the exact
rounding interval): no tables, a few kilobytes of stack, microseconds on the slow path.

**(e) Integers.** Accept any number whose value is whole ("1.0", "1e2") as an integer,
or only the integer grammar.

## Decision

- **1. Area**: a new area, `libraries/formats/`, for data formats that are neither
  networking nor storage (JSON; later CBOR and the like). `json` is its first library.
  Encodings such as UTF-8 or base64 are not this area.
- **2. Reader**: `json::basic_reader<reader_options>` pulls one `token` per `next()` from
  one complete text in caller memory, validating as it goes (grammar, UTF-8, escapes,
  surrogate pairs, depth); strings and member names are handed out raw, with
  `string_value` borrowing the input when there is no escape and decoding into the
  caller's buffer when there is one. Text spread over several buffers is not offered.
  Errors are values (decision 0096 item 4: a peer sends them).
- **3. Options**: `max_depth` (default 64; one bit a level) and `track_path` (default
  off) are template arguments, so a reader that does not ask for a path carries none.
- **4. Path and pointer**: with `track_path`, `path()` gives the member names and indices
  of the current value, the value being read after an error; `format_pointer` writes it as
  an RFC 6901 JSON Pointer into the caller's buffer.
- **5. Writer**: `json::basic_writer<Sink, writer_options>` writes in document order into
  any sink that takes all of a write or none (`buffer_sink` over a span). A full sink,
  ill-formed UTF-8 and a non-finite double are recorded values (`failure()`), and nothing
  more is written; misuse of the structure panics (the caller's bug).
- **6. Numbers**: `to_integer<T>` takes only the integer grammar ("1.0" and "1e2" are
  `not_integer`, decision 0108 item 5's "with a fraction"), exact for every integer type,
  `out_of_range` outside it. `to_double` is correctly rounded (ties to even), any number of
  digits; past the largest double it is `out_of_range` (JSON has no infinities), below the
  smallest subnormal a signed zero. `format_double` writes the shortest text that reads
  back, in `std::to_chars`'s layout (so libstdc++ is a complete oracle in tests). Both use
  exact decimal arithmetic with no tables (alternative (d), the third), the algorithm
  described by the Go standard library's strconv and written here from that description.
  Amended by [0253](0253-numbers-and-text.md), item 8: no *large* tables. One of 840 bytes
  gives Schubfach's and Lemire's methods their powers of ten, and the exact decimal decides
  only what those cannot.
- **7. i_ choices**: an unpaired surrogate in a `\u` escape is refused
  (`unpaired_surrogate`): decoding it would make ill-formed UTF-8. Ill-formed UTF-8 is
  refused (`invalid_utf8`). A byte order mark is refused (RFC 8259 8.1 lets a parser
  ignore one; a networked text must not carry one). Nesting past `max_depth` is
  `too_deep` (500 levels with the default 64). Numbers whose value is outside a double's
  range read as valid tokens; the conversion decides (`out_of_range`, or zero on
  underflow), as do integers too large for 64 bits.
- **8. Duplicates**: the reader does not detect duplicate member names (RFC 8259 4 leaves
  it to the application); a binding marks each member it fills and refuses a second one.

## Consequences

- A binding (`vtr::web-json`) is a loop over the reader per described type: match a
  member name with `raw_equals` (no buffer), convert with `to_integer` or `to_double`,
  borrow or decode a string, `skip` an unknown member, and on a refusal format the
  reader's path. The writer takes the response lease's payload as a `buffer_sink`.
- The slow paths cost microseconds per number and about 2.5 KiB of stack while formatting
  a double (three 820-byte decimals), 0.9 KiB while reading one. A JSON API that is
  double-heavy and hot would want Eisel-Lemire and Ryu-style tables, as a measured
  speed-up later. (Since 0253, item 8, only reading a long text can still be slow.)
- A program that never converts a double links none of that code (one object file per
  conversion in the static library).
- Revisit (b) if a consumer has to read JSON larger than one buffer (a log stream).

## Evidence

- `json_number_test` compares 200,000 random doubles of each kind with libstdc++'s
  `std::to_chars` and glibc's `strtod` (both correctly rounded), plus the boundaries; the
  fuzz targets do the same on every input.
- `json_conformance_test`: the JSONTestSuite categories, one case per file name, the i_
  ones with the choices above.
- `json_bench` (README, "Benchmarks").
