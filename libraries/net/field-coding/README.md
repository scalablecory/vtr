# field-coding

Status: experimental (0.1.0). Decisions 0125 and 0255.

Names: target `vtr::field-coding`, include `<vtr/field_coding/...>`, namespace
`vtr::field_coding`.

The primitives HPACK (`http2`) and QPACK (`qpack`) write field sections with: prefix
integers, string literals, and the Huffman code RFC 7541 defines and RFC 9204 reuses. It
depends only on `core`, allocates nothing and knows no table or field section: those are
its callers'. [USAGE.md](USAGE.md) shows it in use.

- `writer`: integers and texts one after another into a span that nothing leaves, all or
  nothing, with the size that a second try needs. `read_integer` and `read_text`: the same
  read one after another, a text into the caller's room, whole or refused.
- Prefix integers with a 1- to 8-bit prefix, at HPACK's width (32 bits, at most five
  continuation octets) and QPACK's (62 bits, at most nine), refusing longer ones.
- The Huffman code both ways: encoding constexpr (for field sections prepared at compile
  time), decoding by canonical-code lookup with every padding and EOS error found.
- String literals with the H bit above a prefix fixed at compile time (7 in HPACK; 7, 5
  or 3 in QPACK), coded when Huffman is no longer, optionally lowercased on the way out;
  the bits above H are the caller's, ORed in after.
- `name_index`: a static table's entries by the length of their names, made at compile
  time, so that a lookup compares the few names that can match.

API: `vtr/field_coding/writer.hpp` (`writer`, `string_options`, `read_integer`,
`read_text`, `text_error`, `describe`), and what it is over:
`vtr/field_coding/integer.hpp` (`encode_integer`, `decode_integer`, `integer_size`),
`vtr/field_coding/huffman.hpp` (`huffman_encode`, `huffman_decode`, `encode_string`,
`read_string`, `decode_string`); and for a table, `vtr/field_coding/name_index.hpp`
(`name_index`, `index_names`, `longest_name`).

```cpp
std::byte room[64];
field_coding::writer out(room);
out.string("www.example.com"); // Huffman where that is no longer
if (!out.fits())               // then written() is empty and needed() says how much
  return;
std::size_t at = 0;
char text[64];
const auto host = field_coding::read_text(out.written(), at, text); // a view into text
```

Examples: `examples/field_coding_first.cpp` (a request's headers read from its octets),
`examples/field_coding_write.cpp` (headers written for HTTP/2 and HTTP/3, one of them at
compile time).

Standards: RFC 7541 5.1, 5.2 and Appendix B (May 2015); RFC 9204 4.1.1 and 4.1.2 (June
2022).

Untrusted input: integers, literals and Huffman strings in field sections from peers;
fuzzed by `field_coding_huffman_fuzz`.
Footprint gate: `field-coding_footprint`.
Compliance matrices (`research/protocols/compliance/`): `rfc7541.md`, `rfc9204.md`.

## Files
- `include/vtr/field_coding/integer.hpp`: `error`, `integer_width`, the integer
  encoder, decoder and size.
- `include/vtr/field_coding/huffman.hpp`: the Huffman table, `lower`, `equal_lower`, the
  Huffman encoder, string literals (`string_size`, `encode_string`, `string_ref`,
  `read_string`, `decode_string`).
- `include/vtr/field_coding/writer.hpp`: `writer`, `string_options`, `read_integer`,
  `read_text`, `text_error`, `describe`.
- `include/vtr/field_coding/name_index.hpp`: `name_index`, `index_names`, `longest_name`.
- `src/huffman.cpp`: the Huffman decoder: a 512-byte table for the codes of up to 8 bits,
  a search by length for the rest.

## Ownership, cancellation, allocation

Every function works on the spans it is given: a `writer` and an encoder write into the
caller's `out` (an encoder's is sized by `integer_size` or `string_size`), a reader
borrows from `in`, and `read_text` returns a view into the caller's `room`. Nothing
allocates or suspends.

### Errors

Nothing throws, and every function is `noexcept`. A malformed input is a value,
`field_coding::error` (`truncated`, `integer_overflow`, `huffman`): it is input a peer
sends as often as it likes (decision 0096 item 4.3), and its callers map it to their own
protocol's error. `read_text`'s is `text_error`: `broken`, or `too_long` for a whole text
that is longer than the room. A `writer` that was given more than fits keeps that until
the end (`fits()`). A prefix, bits or a value that a `writer` cannot write, and a prefix
that `read_integer` or `read_text` cannot read, are the program's mistake and panic; the
calls below them do not look. There is no conversion
boundary.

## Limits and frames

The integer widths' limits above; no other limit (a decoded string may be longer than
`out`: the decoders return its whole length and write the prefix that fits). No
coroutines.

## Known hazards

- The encoders write to a pointer and check no room: `integer_size` and `string_size`,
  with the same prefix and flags, say how much they need. `writer` checks.
- An integer's prefix is the caller's to keep at 1 to 8 bits, with the bits of `high`
  above it: `encode_integer`, `integer_size` and `decode_integer` check neither, and a
  wrong one gives a wrong value, not an error. `writer` and `read_integer` check. (The
  prefix of `encode_string` and `read_string` is checked when it compiles.)
- `encode_integer` writes a 64-bit value past 2^62 - 1, which `decode_integer` refuses.
- `read_string` returns a view into its input, which has to stay until `decode_string`; it
  reads the length at the 32-bit width, for QPACK too.
- `decode_string` returns a length that may be more than `out` holds: compare before use.
  What it writes, and what `read_text` returns, may hold any octet, CR, LF and NUL
  included.

## Not supported

- Integers past 62 bits (RFC 9204 4.1.1 requires 62) or 32 bits at HPACK's width:
  `integer_overflow`.

## Verification

- `field_coding_test` (6 cases): RFC 7541 C.1's integers and the 32-bit limits, the
  64-bit width's 62 bits and nine continuation octets, every Huffman symbol both ways with
  C.4.1 and each padding and EOS error, every input of one and two octets and every symbol
  after 0 to 13 short codes against a bit-by-bit decoder (`fuzz/huffman_reference.hpp`),
  outputs too short by any amount, literals with the H bit above 7-, 5- and 3-bit
  prefixes.
- `field_coding_writer_test` (9 cases): the RFC's octets through `writer`, also while
  compiling; every size of span, one octet short included; no hole after a miss; panics;
  `read_text` on texts that are whole, broken and too long; and `read_integer` at both
  widths, cut, too large and past the end.
- `name_index`: `qpack_test` and `http2_hpack_test`, over their static tables, against a
  walk over the table.
- `field_coding_huffman_fuzz`: Huffman decoding agrees with the bit-by-bit decoder (inputs
  of up to 256 octets) and re-encodes to the same octets, integers at both widths
  re-encode to what they decode, the wider width reads what the narrower does, and
  `writer`, `read_integer` and `read_text` agree with the calls below them.
- `http2_hpack_test` and the hpack-test-case corpus exercise them through HPACK.
- The guide's examples, `field_coding_first_runs` and `field_coding_write_runs`: octets of
  RFC 7541's C.4.1, C.4.3 and C.6.1 read and written.
- Mutations: `tests/mutations.json`.

## Benchmarks

First numbers, from `field_coding_bench` (`tools/bench/collect.py --runs 5`, the fastest
median of 5 runs): Intel Core i7-4810MQ at 2.80 GHz, 8 hardware threads, Clang 20.1.2,
optimized, not pinned, under the machine lock with the 1-minute load average 0.01 to 0.35.
The "72-octet user agent", the benchmark's own name for it, has 70 octets.

| Benchmark | ns/op |
|---|---|
| Huffman decode a 72-octet user agent | 391.2 |
| Huffman encode a 52-octet cookie | 110.6 |
| decode a 3-octet and a 9-octet integer | 6.6 |

The table for short codes, before and after, on another machine: AMD Ryzen 9 5950X (32
hardware threads, not pinned) under WSL2, 2026-12-23, Clang 20.1.2, optimized, under the
machine lock with the 1-minute load average 0.92 to 0.98 (the benchmark's own),
`--runs 5 --ab`. Browser processes were alive on the Windows side, outside WSL's load
average: differences under about 3% are not shown.

| Benchmark | Before (ns/op) | After (ns/op) |
|---|---|---|
| Huffman decode a 72-octet user agent | 202.5 | 144.8 |
| `http2_bench`: HPACK decode a browser request block (table primed) | 1,003.8 | 815.7 |
