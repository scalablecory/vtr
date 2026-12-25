# wide

Status: experimental (0.1.0). Decision 0031.

Names: target `vtr::wide`, include `<vtr/wide/...>`, namespace `vtr::wide`.

Fixed-width multi-precision integers: `UInt<Bits>` and `Int<Bits>` (two's complement),
Bits a multiple of 64, for exact arithmetic wider than a machine word (time-stability
sums, fixed-point time, exact rational results). [USAGE.md](USAGE.md) shows it in use.

- Value types; everything is `constexpr`, freestanding and allocation-free.
- `+ - * / % << >> & | ^ ~` and their assignments, `++`, `--`, comparisons, wrapping
  modulo 2^Bits like the built-in unsigned types; `add_overflow`, `sub_overflow` and
  `mul_overflow` report what does not fit, and may write into an operand. `Int` division
  truncates toward zero; `>>` is arithmetic.
- `mul_full(a, b)`: the full A + B bit product; `square(Int)`: the square as a twice-wide
  magnitude; `isqrt`: floor square root; `divmod`.
- Conversions: implicit from built-in integers (`__int128` too, where the compiler has it,
  whatever its options; to `UInt` from unsigned ones and constants), explicit between widths (zero- or sign-extending, or truncating),
  `to<std::uint64_t>(value)` (nothing when it does not fit), `low64()`, `to_double()`
  (correctly rounded), `to_chars` and `from_decimal` (decimal text). The texts that hold
  their characters, and a check of what somebody typed, are in `wide-text`.
- Aliases `uint128`, `uint256`, `int128`, `int256`.

API: `vtr/wide/wide.hpp`.

Platform arithmetic: limbs are 64-bit where the compiler has `unsigned __int128` (x86-64,
AArch64, RISC-V 64), used only for 64x64->128 products and carries, and 32-bit elsewhere
(Cortex-M, Xtensa), with 32x32->64 products. `VTR_WIDE_LIMB_BITS=32` forces 32-bit limbs.
Division is Knuth's algorithm D with each quotient limb from a Moller-Granlund 2-by-1
division by a precomputed reciprocal, and the reciprocal from half-limb digits, so no
compiler-rt helper (`__udivti3`) is needed on native targets.

Examples: `examples/wide_first.cpp` (a counter's ticks in nanoseconds, past 64 bits),
`examples/wide_spread.cpp` (an average and a spread from exact sums),
`examples/wide_limit.cpp` (a factorial, until it does not fit).

Untrusted input: none (`from_decimal` is for constants, not for network or file input).
Footprint gate: `wide_footprint`.

## Ownership, cancellation, allocation
Values only. No allocation, no I/O.

## Limits and frames
- Width fixed at compile time; `to_chars` uses a stack buffer of about Bits / 3 bytes.
- Division by zero panics (`vtr::panic`), including in constant evaluation (a compile
  error there).
- Multiplication and division are schoolbook: O(limbs^2). Fine to a few thousand bits;
  there is no Karatsuba.
- No coroutines, no frames.

## Known hazards
- **Wrapping by default.** Like `unsigned`, `+ - *` wrap silently; code that must not
  overflow uses the `*_overflow` forms (the `stability` accumulators do).
- **`from_decimal` wraps** a value too long for the width and skips non-digit characters.
  It is for constants and test data, not untrusted input (it is not a parser of
  network or file data, so it has no fuzz target).

## Not supported
Variable or run-time widths (no allocation), widths that are not a multiple of 64 bits,
floating-point conversion other than `to_double`, parsing other than unsigned decimal
digits (with a leading `-` for `Int`), assembly or SIMD paths.

## Verification
`tests/wide_tests.hpp`, built three times (`wide_test` with the native limb, `wide32_test`
with 32-bit limbs, `wide_gnu_test` with the compiler's extensions on, where the standard
library's traits may count `__int128` among the integers): 20,000 random 128-bit add, sub,
mul, div, mod, shifts and comparisons against `unsigned __int128` and `__int128` (overflow
flags against `__builtin_*_overflow`), operands drawn from edge patterns (zero, all ones,
top bit, runs) at random lengths; division of 192 to 1024 bits against bit-by-bit long
division; Knuth D's add-back and double-correction patterns; multiplication identities;
`isqrt` bounds; correctly rounded `to_double` including ties above 128 bits; `to` for
every built-in type and between widths, against the compiler's conversion and at both ends
of the range; decimal round trips and every power of ten; the overflow functions at 64 and
128 bits with the result in either operand or both, and `divmod` so, against the
compiler's; and `static_assert`s that the operations work in constant expressions.
`wide_refused_1` to `_3`: a signed variable, a negative constant and a `double` next to a
`UInt` do not compile. Mutations: `tests/mutations.json`.

## Benchmarks
`benchmarks/wide_bench.cpp` (`wide_bench`). Measured 2026-12-09, Intel Core i7-4810MQ
(Haswell, 2.8 GHz), Clang 20 -O2 (linux-clang), median of 5 per run, fastest of 3 runs,
not pinned, under the machine lock at a load average of 1.0 to 1.2 (the 2026-12-08 run at
load 11 was within 10%).

| Operation | ns/op |
|---|---|
| Square a 128-bit value and add it to a 256-bit sum | 5.2 |
| 256 x 256 truncated multiply | 11.0 |
| 256 / 128 divide | 86.3 |
| 256 / 64 divide | 67.2 |

Division is the slow operation (a reciprocal per call, then a limb loop); the stability
estimators divide only when a result is read, never per sample.
