# fmath tests

The evidence behind the Verification summary in `../README.md`. The mutations are in
`mutations.json` (`tools/mutate.py --spec libraries/core/fmath/tests/mutations.json`).

## fmath_test

`tests/fmath_test.cpp` (`fmath_test`, also in `linux-fma`): the README's accuracy table,
each against a long double reference or a closed form evaluated in long double (P(1, x) =
1 - e^-x, P(1/2, x) = erf(sqrt(x)), Q(3, x), chi-squared with 1 and 2 degrees of
freedom, the normal distribution through `erfc`), over random arguments spanning each
function's range, plus edge cases (zeros, infinities, NaN, subnormals, overflow and
underflow boundaries) and constant evaluation.

- `log` and the incomplete gamma against mpmath tables (`log_reference.py`,
  `gamma_reference.py`, run with `tools/reference/python`; the large-a rows by
  quadrature, itself checked against the series and mpmath's `gammainc`).
- P(a, a) against its asymptotic series up to a = 1e300; probabilities and P + Q = 1 at
  and around the boundaries of Temme's region.
- The same results bit for bit with `-march=x86-64-v3` (hardware FMA in `two_prod`) and
  with Clang, on 20,000 random (a, x) and log arguments (a `tools/probe.py` run).

## fmath_sqrt_test

`tests/fmath_sqrt_test.cpp`: `sqrt` at run time, in constant evaluation and by
`detail::sqrt_integer` gives the same bits. It ran on x86-64 with GCC (`_mm_sqrt_sd`) and
Clang (`__builtin_elementwise_sqrt`), under ASan, with `-march=x86-64-v3` (`linux-fma`)
and on AArch64 (`linux-aarch64`, qemu-user). `freestanding_link_probe_qemu` takes the
root of 2 on all four freestanding targets: the instruction on x86-64 and AArch64, the
integer root on Cortex-M33 and RV32IMAC.
