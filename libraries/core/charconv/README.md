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
- Text to double, correctly rounded (ties to even) for any number of digits and any
  exponent.
- Double to its shortest text that reads back, in `std::to_chars`'s layout.
- Double to a given number of fraction digits, correctly rounded, as `printf("%.*f")`.
- An integer-only program links no floating-point code: the integer conversions are
  header templates, each double conversion an object file of its own.

API: `vtr/charconv/integer.hpp` (`to_integer`, `format_integer`, `max_integer_chars`,
the `integer` concept), `vtr/charconv/hex.hpp` (`hex_to_integer`, `format_hex`,
`max_hex_chars`, `hex_digit`), `vtr/charconv/floating.hpp` (`to_double`, `format_double`,
`max_double_chars`, `format_fixed`, `max_fixed_chars`, `max_fraction_digits`),
`vtr/charconv/error.hpp` (`error`, `describe`).

```cpp
namespace cc = vtr::charconv;
const auto port = cc::to_integer<std::uint16_t>("8080");  // std::expected: invalid, out_of_range
char hh[2];
cc::format_integer(7, hh, 2);                              // "07"
const auto x = cc::to_double("0.1");                       // the double nearest 0.1
char out[cc::max_double_chars];
const std::size_t n = cc::format_double(*x, out);          // "0.1"
char fixed[cc::max_fixed_chars(3)];
cc::format_fixed(2.0 / 3, 3, fixed);                       // "0.667"
```

Examples: `examples/charconv_first.cpp` (a sum of what people typed),
`examples/charconv_settings.cpp` (a port read with its range checked, a time written with
its zeros; no double code is linked), `examples/charconv_same_number.cpp` (the shortest
text that reads back).

Untrusted input: number text from any peer (a header field, a JSON body, a sentence);
fuzzed by `charconv_fuzz`.
Footprint gate: `charconv_footprint`.
Compliance matrices (`research/protocols/compliance/`): `rfc8259.md` (its number rows).

## Files

- `include/vtr/charconv/integer.hpp`: `to_integer` and `format_integer` (constexpr, in
  the header); every `format_integer` calls one writer the compiler never inlines
  (`detail::format_decimal`), so a program holds one copy however many places format
  an integer (`charconv_integer_only_footprint` requires it).
- `include/vtr/charconv/hex.hpp`: hexadecimal, constexpr and apart from the decimal
  conversions, so neither costs a program that uses only the other.
- `include/vtr/charconv/floating.hpp`: `to_double`, `format_double`, `format_fixed`.
- `include/vtr/charconv/error.hpp`: `error`, `describe`, its error domain.
- `include/vtr/charconv/detail/powers.hpp`: what reading and writing share; not part of
  the API. `src/powers.cpp`: powers of ten to 128 bits, from a table that the compiler
  calculates. `src/shortest_digits.cpp`: the shortest digits of a binary number
  (Schubfach). `src/nearest_bits.cpp`: the binary number nearest to up to 19 digits
  (Lemire's method).
- `include/vtr/charconv/detail/decimal.hpp`, `src/decimal.cpp`: the exact decimal (800
  digits) of `format_fixed`, and of `to_double` for a few long texts; not part of the API.
- `src/to_double.cpp`: reading a double: the grammar, the short path, `nearest_bits`, and
  the decimal when the first 19 digits do not decide: a first attempt at 60 digits, and
  the exact one when that is too close to a half to call.
- `src/format_double.cpp`: writing a double: whole numbers, `shortest_digits`, layout.
- `src/format_fixed.cpp`: writing a double to a number of fraction digits.
- `fuzz/charconv_fuzz_grammar.hpp`: the fuzz target's oracle (the double and integer
  grammars, a refusal's error), unit-tested by `charconv_fuzz_check_test`.
- `tests/exact_oracle.py`, `tests/charconv_exact_probe.cpp`: the doubles against exact
  rationals (`tools/reference/exact_double.py`), the `charconv_exact_oracle` test.
- `tests/short_midpoints.py`, `tests/worst_texts.py`: searches behind test cases and the
  slowest texts (each says which).

## Ownership, cancellation, allocation

Nothing is owned: every function reads the caller's text or writes the caller's buffer
and returns. Nothing allocates, nothing suspends, there is nothing to cancel; every
function may be called from any context, an interrupt handler included (they touch no
shared state).

### Errors

Nothing throws. `to_integer` and `to_double` return `std::expected<T, error>`: `invalid`
for a text outside the grammar, `out_of_range` for a value the type cannot hold. Both
are values because number text comes from peers at line rate (decision 0096 item 4).
`format_integer` and `format_fixed` return 0 and write nothing when the buffer is too
small (an outcome the caller sizes away with `max_integer_chars` or `max_fixed_chars`).
Misuse panics (`VTR_ASSERT`), the caller's bug: `format_double` given a NaN or an
infinity (`format_fixed` writes them), `format_fixed` given fraction digits outside 0
to `max_fraction_digits`.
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
- Stack, on the caller's: `format_double` under 0.5 KiB, `to_double` the same, and up to
  1.3 KiB for a long text that needs the 820-byte decimal, `format_fixed` up to 1.2 KiB.
  Measured with `-fstack-usage` on 2026-12-25 at linux-gcc's `-Og`, linux-clang's `-O2`
  and the `-Os` of qemu-riscv32 and qemu-cortex-m, as the sum of the frames on the deepest
  chain of calls; the largest is qemu-riscv32's each time. libgcc's soft-float and 64-bit
  division calls on the 32-bit targets add their own small frames, not measured.
  `format_integer` holds a 20-byte digit buffer (its frame not measured).
- No coroutines, no frames.

## Known hazards

- **A long text can be built to be slow to read.** Up to 19 significant digits take 8 to
  50 ns, whatever the number. With 20 or more, a text that lies close to the middle
  between two doubles takes the exact decimal: about 2.2 µs for one of 25 characters near
  the least normal double, 6 to 17 µs for a tie in 799 digits (804 or 805 bytes), which is
  read twice. Of random long texts about one in a thousand comes that close. So a peer's
  text costs at most about 90 ns per byte (see "Benchmarks" for the machine): a caller
  that reads doubles from a peer still bounds the text it accepts.
- `format_fixed` of a large value with many digits expands the whole exact value (up to
  767 significant digits), which takes microseconds.

## Not supported

- Bases other than 10 and 16, signed integers in hexadecimal, `0x`, upper-case output,
  hexadecimal floating point, `inf` and `nan` as text, a leading `+`, digit separators,
  locales: `invalid`.
- Integers wider than 64 bits, `bool` and the character types: refused at compile time
  (the `integer` concept).
- `float` and `long double`: a `float` converts through `double` (exact for a `float`
  read from its shortest text, not always shortest when written).
- Scientific notation to a given precision (`%e`, `%g`): only the shortest form
  (`format_double`) and fixed fraction digits.

## Verification

- `charconv_exact_oracle` (9 s quiet, 23 s at load 10): the reference for doubles is exact
  rational arithmetic (`tools/reference/exact_double.py`), not glibc: 194,550 texts read
  (midpoints at every binary exponent, cut and one unit off, to 900 digits), 36,284
  doubles written (read back, as short and as near as dtoa's), 20,942 fixed writes.
- `charconv_values_qemu` (every no-OS preset; `tests/freestanding/charconv_values.cpp`
  at the root): 145 reads, 176 writes and 146 fixed
  writes on the image's soft float and libgcc division, answers from exact rationals.
- `charconv_test` (20 cases) and `charconv_format_test` (10): integer limits and
  grammar, ties, interval ends on short decimals, 200,000 random doubles; cross-checked
  against `std::to_chars` (the layout's reference), `strtod` and `snprintf("%.*f")`. On
  Windows, whose long double is a double, three tie cases of `charconv_test` are left out;
  `charconv_exact_oracle` reads the same ties there.
- `charconv_hex_test` (7 cases): every character as a digit, each width's limits,
  refusals, padding, and `std::to_chars` in base 16 at every bit length.
- `charconv_fuzz`: hexadecimal against `std::from_chars`, texts against
  `fuzz/charconv_fuzz_grammar.hpp` (unit-tested by `charconv_fuzz_check_test`), strtod and
  strtoll; doubles written and read back.
- `charconv_integer_only_footprint`: the example links no double conversion.
- Mutations: `tests/mutations.json` (three entries run on QEMU presets).

## Benchmarks

The doubles read, and written shortest: 2026-12-25, AMD Ryzen 9 5950X, linux-clang (clang
20, optimized), not pinned and not under the measurement lock, with other work on the
machine (1-minute load about 9): the first of three runs of `charconv_bench`, whose others
were up to twice as slow. They only indicate.

| Input | charconv ns/op | hosted libstdc++ ns/op |
|---|---|---|
| `to_double` "12.25" (short path) / `from_chars` | 7.8 | 9.1 |
| `to_double` "0.12345678901234567890" (20 digits) / `from_chars` | 32 | 30 |
| `to_double` "2.2250738585072011e-308" (largest subnormal) / `from_chars` | 31 | 16 |
| `to_double` "8e307" (near the top) / `from_chars` | 18 | 12 |
| `to_double` "1e-323" (subnormal) | 15 | |
| `to_double` 20 digits of the middle above the least normal (decimal) | 2,180 | |
| `to_double` tie at the least normal, 805 bytes (read twice) / `from_chars` | 15,867 | 1,981 |
| `format_double` 1234.0 (whole number) | 10 | |
| `format_double` 12.25 | 41 | |
| `format_double` 0.1 / `to_chars` | 38 | 43 |
| `format_double` 1.7976931348623157e308 (largest) / `to_chars` | 51 | 27 |
| `format_double` 4.9406564584124654e-324 (smallest) | 21 | |

The others: 2026-12-16, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads), linux-clang,
not pinned, under the measurement lock on a quiet machine (1-minute load 0.97 to 1.00),
`tools/bench/collect.py --runs 5 charconv_bench`, fastest median of five.

| Input | charconv ns/op | hosted libstdc++ ns/op |
|---|---|---|
| `to_integer<int64_t>` "1234567" / `from_chars` | 14.3 | 9.8 |
| `format_integer<int64_t>` -1234567 / `to_chars` | 21.3 | 9.8 |
| `format_fixed` 1234.5678, 3 digits / `to_chars` fixed | 156.1 | 75.8 |

`format_integer` takes 200 instructions to `to_chars`'s 105 (`tools/perf/insn.py
charconv_bench --filter "int64_t> -1234567"`), which bears out its 21.3 ns.
