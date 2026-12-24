# Changelog: wide

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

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
