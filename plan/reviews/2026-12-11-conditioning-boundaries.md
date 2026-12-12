# Conditioning search boundary review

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

These are research-helper boundary defects, not demonstrated corruption of the
current finite moderate hypothetical fixtures. Neither finding identifies ZO
hardware behavior. Follow-up review of RF-01/RF-02 remains separate.
