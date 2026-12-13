# Conditioning search boundary review

Index: ids `CB-`. Subject: The conditioning search boundary.

Independent read-only follow-up by `streaming_design_audit`, 2026-12-11.
Findings recorded before corrections; bounded Python probes require no builds.

## CB-01: Overflowing candidate aborts a finite-baseline search

Confirmed. `conditioning.choose_layout` computes `math.ldexp` before checking
candidate finiteness. Rows `((1e307,0,0,0,0),(1e-307,0,0,0,0),(1,0,0,0,0))`
have finite baseline metrics and stable FIR denominators, but an overflowing
candidate raises `OverflowError`. Reject such candidates rather than aborting.

## CB-02: NaN is suppressed by peak accumulation

Confirmed. A first row `(NaN,0,0,0,0)` makes `time_peaks` and `tone_peaks` return
zeros: `max(0,NaN)` retains zero. `choose_layout` returns a zero-score result
with a NaN numerator instead of rejecting the input. Validate input fields and
detect nonfinite intermediate metrics explicitly; add retained boundary tests.

## CB-03: Nonzero subnormal scaling can alter the transfer function

Confirmed follow-up, recorded before correction. Rows
`((8.,ldexp(3.,-1074),0,0,0),(.125,0,0,0,0),(1.,0,0,0,0))` at 48 kHz
select order `(1,0,2)` and exponents `(1,-2,1)`. The tiny delayed numerator
coefficient rounds from three minimum-subnormal units divided by four to one
unit. Exact rational convolution shows a 4/3 change in that transfer coefficient.
Reject every inexact scale, including nonzero subnormal rounding; a zero-only
underflow guard cannot support the exact power-of-two redistribution claim.

RF-01/RF-02 follow-up found the table-adoption and EOF-borrow fixes correct on
read. No build/mutation was run by the reviewer during the author's gate run.

CB-01 follow-up: handling `ldexp` alone is insufficient. A permutation can
overflow `abs(complex)` inside `tone_peaks` before its finiteness check. Finite
stable rows `((.001,0,0,0,0),(2.7181167450087147e307,0,0,-1.3,.8),(1,0,0,0,0))`
have finite baseline metrics but raise `OverflowError: absolute value too large`
on an unattenuated permutation. Record and test metric-overflow rejection too.

These are research-helper boundary defects, not demonstrated corruption of the
current finite moderate hypothetical fixtures. Neither finding identifies ZO
hardware behavior. Follow-up review of RF-01/RF-02 remains separate.

## Disposition after corrections

Independent follow-up read the fixes and all five retained boundary tests,
then ran that test class: 5/5 pass. CB-01 (including metric overflow), CB-02
and CB-03 are resolved within the reported scope; no remaining defect found.
The final excited-stereo partition test was also read: substantive varied-window,
budget, backpressure, output/tail and both-bank-state comparisons. Corrected the
report's tone claim to the aggregate sampled-tone maximum, not each frequency.
No universal headroom, hardware-fidelity or click-free-transition claim follows.
