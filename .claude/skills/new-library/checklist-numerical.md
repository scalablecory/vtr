# Checklist: numerical code

For `fmath`, `linalg`, `color`, the `time` area and any code whose output is a number
with an accuracy. Walk it before the review does.

- Test against a higher-precision reference (`long double`, or mpmath tables in
  `tests/reference.py`), not glibc's double functions.
- Search for the worst arguments, not only random samples: near multiples of pi/2, the
  overflow and underflow thresholds, subnormals, huge arguments, exact halfway cases.
- Special values of every function: NaN, the infinities, signed zeros.
- Every branch boundary of a piecewise function (transfer functions, hue wrap), from
  both sides.
- State accuracy in ulp as measured, not as hoped.
- `constexpr` and run time give the same answer (a test evaluates both).
- Run the accuracy tests with an FMA build too (the `linux-fma` preset;
  `tools/probe.py --flags="-march=x86-64-v3 -ffp-contract=fast"` shows what contraction
  would change). Every target compiles with `-ffp-contract=off`; a fused multiply-add is
  written explicitly, and only where the result is the same with or without it.
