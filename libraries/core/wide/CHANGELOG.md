# Changelog: wide

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- A usage guide (`USAGE.md`) and three examples in place of `exact_sums.cpp`; the README in
  the common shape.
- Experimental: `UInt<Bits>` and `Int<Bits>` with constexpr arithmetic, overflow-reporting
  forms, full products, Knuth D division without compiler-rt, `isqrt`, correctly rounded
  `to_double`, decimal conversion; 64- or 32-bit limbs by target (decision 0031, proposed).
