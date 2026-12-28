# charconv

Status: experimental (0.1.0). Decision 0109 (item 6, the number conversions).

Names: target `vtr::charconv`, include `<vtr/charconv/...>`, namespace `vtr::charconv`.

Numbers to and from text, exactly, for every component that reads or writes one: integers
of every width and doubles in decimal, unsigned integers in hexadecimal. Portable and
freestanding (it needs only `core`), with no heap and one table of 840 bytes. The hosted
`std::from_chars` and `std::to_chars` for doubles are not in an image, which is why this
exists. It is not a locale-aware or `printf`-style formatter. [USAGE.md](USAGE.md) shows
it in use.

- Integers of every standard width to and from decimal text, exact, a value outside the
  type an `out_of_range` value; written zero-padded to a minimum width on request.
- Unsigned integers to and from hexadecimal, either case in, lower case out.
- Text to double or float, correctly rounded (ties to even) for any number of digits and
  any exponent.
- Double or float to its shortest text that reads back, in `std::to_chars`'s layout.
- Double to a given number of fraction digits, correctly rounded, as `printf("%.*f")`.
- Each number written in one call, into an object that holds its characters and a zero at
  the end (`text<N>`), or into a buffer of the caller's.
- An integer-only program links no floating-point code: the integer conversions are
  header templates, each other conversion an object file of its own.

API, each header with both directions: `vtr/charconv/integer.hpp` (`to_integer`,
`digits`, `format_integer`), `vtr/charconv/hex.hpp` (`hex_to_integer`, `hex`,
`format_hex`, `hex_digit`), `vtr/charconv/floating.hpp` (`to_double`, `to_float`, `fixed`,
`shortest`, `format_fixed`, `format_double`, `format_float`), `vtr/charconv/text.hpp`
(`text<N>`), `vtr/charconv/error.hpp` (`error`, `describe`). The `format_` functions fill
a buffer, which `max_integer_chars`, `max_hex_chars`, `max_double_chars`,
`max_float_chars` and `max_fixed_chars` size.

```cpp
namespace cc = vtr::charconv;
const auto port = cc::to_integer<std::uint16_t>("8080");  // std::expected: invalid, out_of_range
std::puts(cc::digits(7, 2).c_str());                       // 07
std::puts(cc::fixed(2.0 / 3, 3).c_str());                  // 0.667
const auto x = cc::to_double("0.1");                       // the double nearest 0.1
char out[cc::max_double_chars];
const std::size_t n = cc::format_double(*x, out);          // "0.1"
```

Examples: `examples/charconv_first.cpp` (a sum of what somebody types behind its name),
`examples/charconv_settings.cpp` (a port read with its range checked, a time written with
its zeros; no double code is linked), `examples/charconv_same_number.cpp` (the shortest
text that reads back), `examples/charconv_requests.cpp` (a line of a server's log).

Untrusted input: number text from any peer (a header field, a JSON body, a sentence);
fuzzed by `charconv_fuzz`.
Footprint gate: `charconv_footprint`.
Compliance matrices (`research/protocols/compliance/`): `rfc8259.md` (its number rows).

## Files

- `include/vtr/charconv/text.hpp`: `text<N>`, the characters of one number in an object.
- `include/vtr/charconv/integer.hpp`: `to_integer`, `format_integer` and `digits`
  (constexpr, in the header); each number written calls one writer never inlined
  (`detail::format_decimal`), so a program holds one copy however many places format
  an integer (`charconv_integer_only_footprint` requires it).
- `include/vtr/charconv/hex.hpp`: hexadecimal, constexpr and apart from the decimal
  conversions, so neither costs a program that uses only the other.
- `include/vtr/charconv/floating.hpp`: doubles and floats, both directions.
- `include/vtr/charconv/error.hpp`: `error`, `describe`, its error domain.
- `include/vtr/charconv/detail/powers.hpp`: what reading and writing share; not part of
  the API. `src/powers.cpp`: powers of ten to 128 bits, from a table that the compiler
  calculates. `src/shortest_digits.cpp`: the shortest digits of a binary number
  (Schubfach). `src/nearest_bits.cpp`: the binary number nearest to up to 19 digits
  (Lemire's method).
- `include/vtr/charconv/detail/decimal.hpp`, `src/decimal.cpp`: the exact decimal (800
  digits) of `format_fixed`, and of a few long texts that are read; not part of the API.
- `include/vtr/charconv/detail/number_text.hpp`: what a double and a float share, not part
  of the API. Reading: `src/number_text.cpp` (the grammar), the short path,
  `nearest_bits`, and `src/exact_bits.cpp` when the first 19 digits do not decide: the
  decimal, first with 60 digits, then with all when that is too close to a half to call.
  Writing: `src/shortest_text.cpp` (whole numbers, `shortest_digits`, the layout).
- `src/to_double.cpp`, `src/to_float.cpp`, `src/format_double.cpp`,
  `src/format_float.cpp`: these four for their type.
- `src/format_fixed.cpp`: writing a double to a number of fraction digits.
- `src/fixed.cpp`, `src/shortest.cpp`, `src/shortest_float.cpp`: what the texts add: the
  words for what is no number (`include/vtr/charconv/detail/not_finite.hpp`), and
  `fixed`'s form from 1e17 on.
- `fuzz/charconv_fuzz_grammar.hpp`: the fuzz target's oracle (the double and integer
  grammars, a refusal's error), unit-tested by `charconv_fuzz_check_test`.
- `tests/exact_oracle.py`, `tests/charconv_exact_probe.cpp`: the doubles against exact
  rationals (`tools/reference/exact_double.py`), the `charconv_exact_oracle` test.
- `tests/short_midpoints.py`, `tests/worst_texts.py`: searches behind test cases and the
  slowest texts (each says which).

## Ownership, cancellation, allocation

Every function reads the caller's text, and writes the caller's buffer or returns an
object with the characters in it. A pointer or a view of such an object ends with it:
Clang warns of one that is kept (`-Wdangling`), GCC does not. Nothing allocates, nothing
suspends, there is nothing to cancel; every function may be called from any context, an
interrupt handler included (they touch no shared state).

### Errors

Nothing throws. What reads a text returns `std::expected<T, error>`: `invalid`
for a text outside the grammar, `out_of_range` for a value the type cannot hold. Both
are values because number text comes from peers at line rate (decision 0096 item 4).
`format_integer`, `format_hex` and `format_fixed` return 0 and write nothing when the
buffer is too small (an outcome the caller sizes away with `max_integer_chars`,
`max_hex_chars` or `max_fixed_chars`). The compiler warns when a `format_` function's
length is dropped, but for `format_hex`, whose callers fill arrays of a known width. The
texts have room for every value.
Misuse panics, the caller's bug: `format_double` or `format_float` given a NaN or an
infinity (`format_fixed`, `fixed` and `shortest` write a word), and a count of digits
outside its range: 0 to `max_fraction_digits` for `format_fixed`, 0 to 17 for `fixed`, 1
to 20 for `digits`, 1 to 16 for `hex`.
`domain_of` and `to_errc` let a caller raise a code as a vtr failure; no conversion
boundary.

## Limits and frames

- Integers: up to 64 bits; any number of digits (leading zeros do not count).
- Doubles read: the counts of leading zeros and digits saturate at 10^8, and the exponent
  stops growing once it reaches 10^8 (so it saturates somewhere from 10^8 to just under
  10^9); a number whose counts reach that is over 100 MB of text, and any such exponent
  is already out of range or zero.
- Fixed doubles: up to `max_fraction_digits` (1074, every digit a double's exact value
  has); up to `max_fixed_chars(digits)` characters.
- A text is its characters, a zero and a byte for the length: 38 bytes for `fixed`, 26 for
  `shortest` (17 of a `float`), 22 or 23 for `digits`, 18 for `hex`.
- Stack, on the caller's: `format_double` under 0.5 KiB, `to_double` the same, and up to
  1.3 KiB for a long text that needs the 820-byte decimal, `format_fixed` up to 1.2 KiB.
  Measured with `-fstack-usage` on 2026-12-25 at linux-gcc's `-Og`, linux-clang's `-O2`
  and the `-Os` of qemu-riscv32 and qemu-cortex-m, as the sum of the frames on the deepest
  chain of calls; the largest is qemu-riscv32's each time. libgcc's soft-float and 64-bit
  division calls on the 32-bit targets add their own small frames, not measured.
  `format_integer` holds a 20-byte digit buffer (its frame not measured).
- No coroutines, no frames.

## Known hazards

- **A long text can be built to be slow to read.** Up to 19 significant digits take 7 to
  30 ns, whatever the number. With 20 or more, a text that lies close to the middle
  between two doubles takes the exact decimal: about 2 µs for one of 25 characters near
  the least normal double, 6 to 15 µs for a tie in 799 digits (804 or 805 bytes), which is
  read twice. Of random long texts about one in a thousand comes that close. So a peer's
  text costs at most about 90 ns per byte (see "Benchmarks" for the machine): a caller
  that reads doubles from a peer still bounds the text it accepts.
- `format_fixed` of a large value with many digits, and `fixed` of one, expand the whole
  exact value (up to 767 significant digits), which takes microseconds.

## Not supported

- Read, all `invalid`: `0x`, hexadecimal floating point, `inf` and `nan`, a leading `+` or
  space, digit separators, a comma.
- A number at the front of a longer text (`12.5 kg`): the caller finds its end first.
- Bases other than 10 and 16, upper-case output, locales.
- Integers wider than 64 bits, `bool` and the character types, and signed integers in
  hexadecimal: refused at compile time (the `integer` concept).
- A formatter for `std::format`, whose header costs each file that includes it about two
  seconds: `std::format("{}", fixed(x, 2).view())`.
- `long double` and the 16-bit floating-point types.
- Scientific notation to a given precision (`%e`, `%g`): only the shortest form
  (`shortest`) and fixed fraction digits.
- A line of several numbers and words in one object: `printf`, or a buffer and the
  `format_` functions.

## Verification

- `charconv_exact_oracle` (9 s quiet, 23 s at load 10): the reference for doubles is exact
  rational arithmetic (`tools/reference/exact_double.py`), not glibc: 194,550 texts read
  (midpoints at every binary exponent, cut and one unit off, to 900 digits), 36,284
  doubles written (read back, as short and as near as dtoa's), 20,942 fixed writes, and
  63,377 texts read as a float.
- `charconv_float_test` (7 cases): a million floats of every exponent written as
  `std::to_chars` writes them and read back, a text that by way of a double would be
  rounded twice, ties, the ends of the range. Run once by hand on all 2,139,095,040 floats
  from 0 to the largest (2026-12-25): no difference.
- `charconv_text_test` (15 cases): the texts: every way to the characters, room for every
  value, counts out of range, `fixed`'s change at 1e17 on both sides and 50,000 numbers
  above it against `printf("%.15g")`, what is no number.
- `charconv_values_qemu` (every no-OS preset; `tests/freestanding/charconv_values.cpp`
  at the root): 145 reads, 176 writes and 146 fixed
  writes on the image's soft float and libgcc division, answers from exact rationals.
- `charconv_test` (20 cases) and `charconv_format_test` (11): integer limits and
  grammar, ties, interval ends on short decimals, 200,000 random doubles; cross-checked
  against `std::to_chars` (the layout's reference), `strtod` and `snprintf("%.*f")`. On
  Windows, whose long double is a double, three tie cases of `charconv_test` are left out;
  `charconv_exact_oracle` reads the same ties there.
- `charconv_hex_test` (7 cases): every character as a digit, each width's limits,
  refusals, padding, and `std::to_chars` in base 16 at every bit length.
- `charconv_fuzz`: hexadecimal against `std::from_chars`, texts against
  `fuzz/charconv_fuzz_grammar.hpp` (unit-tested by `charconv_fuzz_check_test`), strtod,
  strtof and strtoll; doubles and floats written and read back.
- `charconv_integer_only_footprint`: the example links no double conversion.
- Mutations: `tests/mutations.json` (three entries run on QEMU presets).

## Benchmarks

2026-12-25, AMD Ryzen 9 5950X (32 threads) under WSL2, linux-clang (clang 20, optimized),
not pinned, under the measurement lock on a quiet machine (1-minute load about 1),
`tools/bench/collect.py --runs 5 --ab` on `charconv_bench`. "Before" is the big decimal
for every double, before the method of decision 0253, item 8. The one-call texts and the
floats, under the table, are of a later run the same day (load 0.94 to 1.14).

| Input | charconv ns/op | before | hosted libstdc++ ns/op |
|---|---|---|---|
| `to_integer<int64_t>` "1234567" / `from_chars` | 5.4 | 5.4 | 3.3 |
| `to_double` "12.25" (short path) / `from_chars` | 7.0 | 11.6 | 8.6 |
| `to_double` "0.12345678901234567890" (20 digits) / `from_chars` | 29.9 | 193.1 | 27.3 |
| `to_double` "2.2250738585072011e-308" (largest subnormal) / `from_chars` | 28.8 | 2,132.8 | 15.2 |
| `to_double` "8e307" (near the top) / `from_chars` | 16.4 | 970.0 | 11.2 |
| `to_double` "1e-323" (subnormal) | 14.3 | 2,040.3 | |
| `to_double` 20 digits of the middle above the least normal (decimal) | 2,003.8 | | |
| `to_double` tie at the least subnormal, 805 bytes (read twice) | 14,735 | 15,636 | |
| `to_double` tie at the least normal, 805 bytes (read twice) / `from_chars` | 14,843 | 15,714 | 1,902 |
| `to_double` tie below the largest, 804 bytes (read twice) | 5,936 | 6,804 | |
| `format_double` 1234.0 (whole number) | 9.4 | 11.6 | |
| `format_double` 12.25 | 37.1 | 58.1 | |
| `format_double` 0.1 / `to_chars` | 35.5 | 270.1 | 38.0 |
| `format_double` 1.7976931348623157e308 (largest) / `to_chars` | 47.1 | 11,849 | 24.9 |
| `format_double` 4.9406564584124654e-324 (smallest) | 20.1 | 14,427 | |
| `format_integer<int64_t>` -1234567 / `to_chars` | 9.4 | 9.4 | 4.3 |
| `format_fixed` 1234.5678, 3 digits / `to_chars` fixed | 83.3 | 85.3 | 31.3 |

| One call, or a `float` | charconv ns/op | hosted libstdc++ ns/op |
|---|---|---|
| `fixed` 1234.5678, 3 digits (`format_fixed`: 85.0) / `to_chars` fixed | 85.8 | 31.6 |
| `fixed` 1.7976931348623157e308, 15 digits | 3,951.7 | |
| `digits` -1234567 (`format_integer`: 9.4) / `to_chars` | 9.4 | 4.3 |
| `to_float` "0.1" (short path) / `from_chars` | 7.0 | 7.6 |
| `to_float` "3.4028235e38" (largest) | 22.8 | |
| `format_float` 0.1f / `to_chars` | 24.5 | 21.8 |

A text that is a value costs no measurable time over the call that writes into an array.

`format_integer` takes 171 instructions to `to_chars`'s 105
(`tools/perf/insn.py charconv_bench --filter "int64_t> -1234567"`). It took 201 when the
tables above were measured, and 9.4 ns; now it takes 7.7 ns (2026-12-28, the same machine,
load 1.0, the fastest of 3 runs). The digits are written in place now, without a call of
`memset` and `memcpy` for each number, which in an image are calls of the runtime's own.
`charconv_bench_counts` holds the instructions of eight cases within 5 %
(`benchmarks/counts.json`).
