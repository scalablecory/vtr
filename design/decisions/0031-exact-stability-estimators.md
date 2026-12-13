# 0031: Exact integer stability estimators, wide integers and the `time` area

- Status: accepted (by the owner, 2026-12-09)
- Date: 2026-12-08
- Phase: none; ad-hoc branch `ntp-math` (`plan/adhoc/ntp-math.md`). Overlaps phase 13's
  statistics item.
- Governs: `libraries/core/wide/`, `libraries/time/stability/`, `tools/check.py`

## Context
NTP, PTP, GNSS and oscillator disciplining (phase 13) need time-stability statistics:
ADEV, MDEV, HDEV, TDEV, PDEV, MTIE, TIE rms, GCODEV and DAVAR computed as samples arrive,
and TOTDEV, MTOTDEV, HTOTDEV, TTOTDEV, Theo1, TheoBR and TheoH over records, plus a
holdover simulation ("lost the reference at T: what is the error at T + h?"). The owner
asked for exact-precision integer arithmetic where possible, with `Int<bits>` and
`UInt<bits>` types using the best multi-precision arithmetic for the platform.

Phase measurements are integers by nature (TIC counts, NTP 32.32 timestamps, PPS
timestamps in ns or ps). Floating-point accumulation of squared second differences loses
the small differences of large phases (a 1 ms offset in ps leaves 2^-13 ps of double
resolution per sample, and sums of 10^6 squared terms lose more), and a sliding sum
(DAVAR) drifts. Targets include cores without a double-precision FPU (Cortex-M33 has
single precision only, Xtensa LX7 likewise), and the UEFI image builds an ISR file
general-regs-only.

## Alternatives
- **double throughout** (as allantools, Stable32). Simple and fast on hosts. Not exact;
  sliding sums drift; needs an FPU or soft-float on the microcontroller targets.
- **Arbitrary-precision integers** (heap-backed). Exact without width planning, but
  allocates, which the freestanding profiles forbid.
- **Fixed-width multi-precision integers, exact sums, rational results (chosen).** Each
  estimator keeps exact integer sums of squared integer differences; results are
  unreduced fractions `ratio<W>`, converted to double or to fixed-point deviations by an
  exact integer square root only when read. Widths are template parameters with
  defaults that cover int64 phase data; a sum that would outgrow its width reports
  `error::overflow` instead of wrapping.

## Decision
- **1.** `libraries/core/wide` (`vtr::wide`): `UInt<Bits>` and `Int<Bits>` (two's complement),
  Bits a multiple of 64, constexpr and freestanding. Limbs are 64-bit where the compiler
  has `unsigned __int128` (used only for products) and 32-bit elsewhere; division is
  Knuth D with Moller-Granlund 2-by-1 reciprocal steps, so no `__udivti3`.
- **2.** A new library area `libraries/time/` (decision 0024 named `time/` for NTP as an
  example; phase 7 says its area is set when it lands). `stability` is its first
  library; `ntp` would join it.
- **3.** `libraries/time/stability` (`vtr::stability`), header-only:
  - Streaming estimators share one caller-owned ring (`history<Moments, PW>`) of samples
    and wrapping running sums of `i^k x_i`, so window sums and moments cost O(1) for any
    window and stay exact while the true window value fits PW bits. Each estimator adds
    one term per factor per sample; `update()` catches up on samples pushed since the
    last call.
  - Batch estimators take a span and need no scratch memory.
  - Holdover simulation fits phase (Order 1: phase and frequency; Order 2: and drift) by
    least squares over a training window using discrete orthogonal polynomials, whose
    denominators depend on the window alone, so every prediction error is an exact
    ratio.

Definitional choices (each checked against an independent exact reference,
`tests/reference.py`, written from the published definitions):
- **4.** PDEV uses all N - 2m + 1 windows (allantools uses N - 2m); m = 1 is ADEV.
- **5.** Theo1 includes the 0.75 in its normalization (Howe and Peppler; allantools). SP 1065
  eq. 30 prints it without; with it, Theo1(m) matches AVAR(0.75 m) on white FM as SP 1065
  table 2 states (tested).
- **6.** Theo1's 1/(m/2 - d) weights are exact while lcm(1 .. m/2) fits 128 bits (m <= 176);
  beyond, each weighted sum is rounded down at 2^-64 and `estimate::exact` is false.
- **7.** TheoBR uses SP 1065 eq. 33, n = floor(N/6) - 3, reduced by one when N is a multiple of 6
  (there the last AVAR(9 + 3n) = AVAR(N/2) has no terms). Its bias-factor mean is rounded
  at 2^-64 relative.
- **8.** TheoH uses SP 1065 eq. 34 with k = floor((N - 1) / 5) samples (the largest tau within
  20% of the record), both boundaries inclusive; its argument is 4 tau / tau0 so both
  grids are addressable.
- **9.** MTOTVAR and HTOTVAR follow SP 1065 figures 10 and 11 (half-average detrend, reflection
  that repeats the end sample, 6m averaged second differences per segment), with no bias
  correction. Measured MTOT/MVAR on white FM is 0.77 to 0.80, steady over m (exactly 0.5
  at m = 1, inherent in the construction). This matches the size of the Mod Total bias
  factor recalled from Howe and Vernotte (1999), about 1.27 for white FM, but that paper
  has not been checked here. HTOT m = 1 is HVAR (as allantools).
- **10.** DAVAR reports the trailing window ending at the newest sample; its centre, the usual
  time coordinate, is n - (Nw - 1) / 2.
- **11.** GCODEV's deviation of a negative codeviance is -sqrt(|GCOVAR|) (allantools).

## Consequences
- Results are bit-identical on every target and compiler, sliding sums never drift, and
  tests compare against the reference exactly (cross-multiplied), not within a tolerance.
- The cost is wide arithmetic: the streaming estimators do a few 128- and 256-bit
  operations per factor per sample (measured in the README). Batch MTOT/HTOT are
  O(N m) and TheoBR O(N^3) with exact arithmetic, slower than the double-precision tools.
  If that limits phase 13, a fast TheoBR (decimated, as SP 1065 cites) is the next step.
- Callers choose widths: the defaults cover int64 phase data with windows up to 2^20
  samples (holdover order 2) or 2^31 (PDEV); wider data overflows loudly.
- Revisit if phase 13's disciplining loop needs floating-point state anyway (a Kalman
  filter), or if a hardware target lacks the 32x32->64 multiply.

## Evidence
- `libraries/time/stability/tests/stability_test.cpp`: every estimator equals the exact
  reference on a 256-sample series with drift, random walk and white noise; invariances
  (a frequency offset leaves second-difference estimators unchanged, exactly; a linear
  drift leaves Hadamard and order-2 holdover unchanged, exactly); white-FM expectations.
- `libraries/core/wide/tests`: random agreement with `__int128` and with bit-serial
  division up to 1024 bits, both limb sizes.
- NIST SP 1065 (Riley, 2008), sections 5.2.2 to 5.2.17, read 2026-12-08 (tf.nist.gov
  2220.pdf). allantools source (master, read 2026-12-08) for PDEV, GCODEV, MTIE and TIE.
