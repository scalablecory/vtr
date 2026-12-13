# Software-ZO digitization audit

Index: ids `ZD-`. Subject: Software-ZO digitization audit.

2026-12-11. Research/design audit after baseline `3755a81`, not a report of bugs
in released code. Read the ideal-circuit reference and new digital probe in full;
sampled the hardware/component study and relevant F2/F5 plan requirements. Parts
remain hypothetical. This report precedes design-response changes.

## ZD-01: Expanded float32 coefficients can destabilize the stable ideal model

Confirmed numerical counterexample in a research-only representation, not a
production-ZO measurement or an existing library bug.

Repro: `python3 research/projects/smartvektor/digital_probe.py` constructs the
sixth-order bilinear numerator/denominator using exact rational arithmetic, then
converts normalized coefficients through binary64 to binary32. A strict Schur
recursion applied to the exact stored coefficient values gives:

| Sample rate | Exact coefficients stable | Binary32 coefficients stable | Binary64 coefficients stable |
| --- | --- | --- | --- |
| 10,000 | Yes | Yes | Yes |
| 11,111 | Yes | Yes | Yes |
| 44,100 | Yes | No | Yes |
| 48,000 | Yes | No | Yes |
| 96,000 | Yes | No | Yes |
| 192,000 | Yes | No | Yes |

At 192 kHz, the stored binary32 denominator, in ascending `z^-1` order, is:

```text
1, -3.66255259513855, 4.104339599609375, 0.21069000661373138,
-3.632579803466797, 2.528493881225586, -0.5483911633491516
```

Interpret the same vector as descending powers of `P(z)`. Its `P(1)` is exactly
`-5/67108864`, whereas the exact unrounded denominator has positive `P(1)` of
about `1.73008340536e-14`. Since the rounded leading coefficient is positive,
there is a real root above one. Exact rational polynomial GCD has degree zero,
so the rounded numerator does not cancel this unstable pole. This argument does
not depend on root estimates, impulse-duration choices or floating evaluation
of a near-zero denominator.

A fresh reviewer independently used inverse bilinear mapping and an exact Routh
table, rather than the probe's Schur recurrence. It counted respectively
`0,0,1,2,2,1` outside-unit poles for the binary32 rows above, zero for all exact
and binary64 rows, and independently confirmed coprimeness at 192 kHz. The review
harness is retained as `research/projects/smartvektor/digital_audit.py`.
Its five tests pass. A separate rational sign-bracketing calculation confines the
192 kHz real pole near `1.0168317459947971` to an interval of width `2^-80`.
All 84 numerator/denominator coefficient checks confirm that the binary64-seeded
conversion equals direct nearest-even binary32 rounding for these cases, ruling
out a double-rounding explanation. The reviewer read the latest six-test probe
and found no substantive correction. The harness explicitly rejects degenerate
Routh pivots/rows; it is not a generally applicable production root solver.

The rounded formal transfer also has `B(1)/A(1) = -0.4`, replacing the exact
triple DC zero. This is transfer algebra, **not a settled DC response of an
unstable recurrence**. Using binary64 accumulation with these binary32
coefficients cannot restore the original denominator. Conversely, the tested
binary64 rows do not establish that every allowed configuration is safe.

Required design response: keep sample representation separate from coefficient,
state and accumulator policies; compare sectioned/state-space realizations and
validate the actually stored coefficients, internal magnitudes and transients.
Preserve this counterexample in numeric acceptance. A stable analog model or
exact transform is insufficient. Do not automatically accept a rounded unstable
control update or try to hide it with an output limiter.

## ZD-02: Correct bilinear algebra does not prove same-Hz analog fidelity

Confirmed research limitation. The probe compares digital coefficients with an
independently assembled node response at the bilinear warped analog frequency
`f_a = Fs/pi * tan(pi*f_d/Fs)`. Thirty comparisons across six rates agree within
`1.2e-13` relative discrepancy. This verifies the transformation at those points,
not analog equivalence at the same physical frequency or all-rate execution.

For the hypothetical circuit at 10 kHz, digital 4 kHz maps to analog
9,796.570964 Hz. Relative to the analog response at **4 kHz**, the gain differs by
`+1.873830 dB` and phase by `+6.819874 degrees`. The example is already below
Nyquist: rejecting out-of-band controls alone does not solve this error.

Required design response: distinguish transform-algebra tests from physical-Hz
fidelity/error budgets, including magnitude, phase and transients. A single
prewarp cannot pin every feature of the coupled contour. Compare suitable
prewarping/fitting/discretization choices; if optional oversampling is selected,
include its filters, latency, state and caller-storage costs. Do not declare it
mandatory without an error/cost comparison or silently change requested controls.

## Scope and remaining evidence

The digital probe has six deterministic research tests; the analog reference
remains a separate four-test study. These are neither deployed DSP nor an
allocation-free C++ execution kernel. No time-domain digital realization,
quantized SOS/state-space comparison, modulated-control proof, actual production
BOM/capture, or owner listening validation has been supplied by this audit.
F2/F4/F5/F6/F7 therefore remain open.

Research references, read for the criteria rather than copied code:

- [Bistritz, reflections on Schur-Cohn/Jury-Marden criteria](https://www.eng.tau.ac.il/~bistritz/1996%20SCMJ%20(preprint)%20.pdf): polynomial coefficient conventions and recursive unit-circle tests.
- [Smith, recursive filter implementation structures](https://www.dsprelated.com/freebooks/filters/Implementation_Structures_Recursive_Digital.html): coefficient sensitivity and sectioned realizations.
- [Smith, digitization of lumped models](https://www.dsprelated.com/freebooks/pasp/Digitization_Lumped_Models.html): bilinear mapping and frequency warping.
