# Changelog: wide

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- `to<Number>(value)`: a built-in or wide integer, or nothing when it does not fit
  (decision 0253). `to_chars` divides once for 19 digits (9 with 32-bit limbs), not once
  for each. Numbers as texts are in the new component `wide-text`.
- A constant next to a `UInt` needs no `u`: `x * 10`, `x == 0`. The compiler checks it: a
  negative one, or a signed variable, does not compile, and it says why.
- A usage guide (`USAGE.md`) and three examples in place of `exact_sums.cpp`; the README in
  the common shape.
- Fixed: `add_overflow(total, x, total)` on `Int` never returned true, nor did
  `sub_overflow` with the result in its first operand: the sign was read after the result
  was written. The three functions, and `divmod`, may write into their operands.
- Fixed: with the compiler's extensions on (`-std=gnu++23`, CMake's default) an
  `unsigned __int128` or `__int128` became its low 64 bits. It converts whole, and does so
  with every standard option and library: with `-std=c++23`, or on Windows, it did not
  compile.
- `Int` has `& | ^ ~`, `++`, `--` and the assignments that `UInt` has; `UInt` has `^=`.
- `to_double`, `isqrt` and `Int`'s constructor have their bodies in
  `detail/wide_impl.hpp`, which `wide.hpp` includes.
- Experimental: `UInt<Bits>` and `Int<Bits>` with constexpr arithmetic, overflow-reporting
  forms, full products, Knuth D division without compiler-rt, `isqrt`, correctly rounded
  `to_double`, decimal conversion; 64- or 32-bit limbs by target (decision 0031,
  proposed).
