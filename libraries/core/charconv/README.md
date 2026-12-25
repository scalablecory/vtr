# charconv

Status: experimental (0.1.0). Decision 0109 (item 6, the number conversions).

Names: target `vtr::charconv`, include `<vtr/charconv/...>`, namespace `vtr::charconv`.

Numbers to and from text, exactly, for every component that reads or writes one: integers
of every width and doubles in decimal, unsigned integers in hexadecimal. Portable and
freestanding (it needs only `core`), with no tables and no heap. The hosted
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
- `include/vtr/charconv/detail/decimal.hpp`, `src/decimal.cpp`: the exact decimal (800
  digits) the double conversions use; not part of the API.
- `src/to_double.cpp`: reading a double: the grammar, the short path, the first attempt
  at 60 digits, and the exact one when the first is too close to a half to call.
- `src/format_double.cpp`: writing a double: whole numbers, shortest digits, layout.
- `src/format_fixed.cpp`: writing a double to a number of fraction digits.
- `fuzz/charconv_fuzz_grammar.hpp`: the fuzz target's oracle (the double and integer
  grammars, a refusal's error), unit-tested by `charconv_fuzz_check_test`.
- `tests/exact_oracle.py`, `tests/charconv_exact_probe.cpp`: the doubles against exact
  rationals (`tools/reference/exact_double.py`), the `charconv_exact_oracle` test.
- `tests/short_midpoints.py`, `tests/upper_delta_search.py`, `tests/worst_texts.py`:
  searches behind test cases and a surviving mutant (each says which).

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
- Stack, on the caller's: `format_double` up to 3.0 KiB (three 820-byte decimals),
  `to_double` up to 1.4 KiB and `format_fixed` up to 1.2 KiB (one each). Measured with
  `-fstack-usage` on 2026-12-15 at linux-gcc's `-Og`, linux-clang's `-O2` and the
  `-Os` of qemu-riscv32 and qemu-cortex-m; each figure is the sum of every frame in the
  function's source file and in `src/decimal.cpp` (an upper bound on the deepest call
  chain), the largest over the four: `format_double` 3,016 bytes (linux-gcc), 2,912
  (qemu-riscv32), 2,832 (qemu-cortex-m), 2,728 (linux-clang); `to_double` 1,360, 1,328,
  1,228, 1,008; `format_fixed` 1,128, 1,152, 1,072, 944. libgcc's soft-float and 64-bit
  division calls on the 32-bit targets add their own small frames, not measured.
  `format_integer` holds a 20-byte digit buffer (its frame not measured).
- No coroutines, no frames.

## Known hazards

- **The slowest numbers are a hundred times slower than the usual ones.** A double
  near the ends of the range takes the decimal path: up to about 4.4 µs to read
  ("8e294", the slowest of every `dEn` from 1e280 to 9e308 and 1e-324 to 9e-290, under
  the lock at load 1.9) and up to 30 µs to write, against 26 to 500 ns for ordinary ones
  (see "Benchmarks"). A text that agrees with a midpoint between doubles to about 54
  digits reads twice: 28.7 to 33.8 µs for 805 bytes at the ends of the range (a tie at
  the least subnormal, the least normal or the largest double, in 799 digits), 32.7 to
  38.7 µs for 3,067 bytes (a probe at `-O2`, clang 20, not under the measurement lock,
  load 4.06; under the lock on a quiet machine `charconv_bench`'s "read twice" cases
  take 28.0 and 28.4 µs for the 805-byte ties and 13.0 µs for the 804-byte one). So a
  peer's text costs at most about 0.9 µs per byte at the short end and far less per
  byte past it: a caller that reads doubles from a peer bounds the text it accepts.
- `format_fixed` of a large value with many digits expands the whole exact value (up to
  767 significant digits): microseconds, like `format_double` near the ends of the range.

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
- `charconv_test` (18 cases) and `charconv_format_test` (10): integer limits and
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

2026-12-16, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads), linux-clang (clang 20,
optimized), not pinned, under the measurement lock on a quiet machine (1-minute load 0.97
to 1.00, no other work), `tools/bench/collect.py --runs 5 charconv_bench`, fastest median
of five.

| Input | charconv ns/op | hosted libstdc++ ns/op |
|---|---|---|
| `to_integer<int64_t>` "1234567" / `from_chars` | 14.3 | 9.8 |
| `to_double` "12.25" (short path) / `from_chars` | 25.9 | 18.1 |
| `to_double` "0.12345678901234567890" (exact path) / `from_chars` | 336.7 | 54.7 |
| `to_double` "2.2250738585072011e-308" (exact path, smallest normal) | 3,860 | 32.6 |
| `to_double` "8e307" (exact path, near the top) | 2,071 | 22.7 |
| `to_double` "1e-323" (exact path, subnormal) | 3,671 | |
| `to_double` tie at the least subnormal, 805 bytes (read twice) | 28,020 | |
| `to_double` tie at the least normal, 805 bytes (read twice) / `from_chars` | 28,350 | 3,921 |
| `to_double` tie below the largest, 804 bytes (read twice) | 13,034 | |
| `format_double` 1234.0 (whole number) | 25.9 | |
| `format_double` 12.25 | 101.2 | |
| `format_double` 0.1 / `to_chars` | 487.5 | 80.9 |
| `format_double` 1.7976931348623157e308 (largest) / `to_chars` | 20,687 | 49.3 |
| `format_double` 4.9406564584124654e-324 (smallest) | 30,050 | |
| `format_integer<int64_t>` -1234567 / `to_chars` | 21.3 | 9.8 |
| `format_fixed` 1234.5678, 3 digits / `to_chars` fixed | 156.1 | 75.8 |

glibc's `strtod` reads "0.12345678901234567890" in 169.7 ns in the same run.
`format_integer` takes 200 instructions to `to_chars`'s 105 (`tools/perf/insn.py
charconv_bench --filter "int64_t> -1234567"`), which bears out its 21.3 ns.

The decimal paths shift a decimal by powers of two: correct for every input, and two to
six times slower than glibc and libstdc++ on ordinary numbers (libstdc++ uses
Eisel-Lemire and Ryu, tables this library does not carry). Reading tries 60 digits
first and needs all 800 only for a text that agrees with a midpoint between two doubles
to about 54 significant digits.
