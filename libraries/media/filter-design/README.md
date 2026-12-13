# filter-design

Status: experimental (0.1.0).

Target `vtr::filter-design`, include `<vtr/filter_design/design.hpp>`.

Untrusted input: none
Footprint gate: `filter-design_footprint`

Portable cold-path section preparation, independent of sample frames and I/O.
Depends on fmath and signal-filter. `bilinear` transforms ascending analog
numerator/denominator coefficients (order one or two) at a caller-selected rate;
no implicit prewarping. `factor_cubic` factors positive strictly Hurwitz
1+u*s+v*s²+w*s³ into a real first-order and real quadratic factor using bounded
bisection and product-based deflation, rejecting unrepresentable results.
`peaking` implements the RBJ/W3C Q-based peaking EQ formula with frequency
strictly between zero and Nyquist and gain within ±120 dB.

`<vtr/filter_design/bands.hpp>` adds `normalized_bandpass(rate,frequency,Q)`:
a prewarped unity-center, fixed-pole bandpass for parallel gain weighting.
`1+(g-1)*B` has magnitude between g and one for frozen g in [0,1] in the exact
reference. Rounded coefficients and dynamic modulation require their own error
and transient checks; this is not a sample-peak limiter. Frequency is positive
and strictly below Nyquist; Q is positive. Unrepresentable/stability failures
remain explicit errors.

All returned stored sections pass signal-filter validation. Invalid/nonfinite
parameters, overflow, inadequate factor reconstruction and rounded instability
return errors; arbitrary ill-conditioned input is not promised to factor. The
bounded search is 128 iterations; stack storage is constant. This is cold
preparation, not a real-time parameter-modulation strategy.

## Ownership

Synchronous; coefficients are returned by value with no retained views.
All library storage belongs to the caller. No heap allocation, exceptions,
coroutines, OS API, global mutable state or background work. Cancellation is
returning from the synchronous call; there is no in-flight operation to reclaim.

## Limits and frames

No internal allocation or coroutine frames. Fixed-size coefficient arrays and
bounded scalar iteration only; no sample buffers or sample processing.

## Known hazards

Frozen numeric validity does not promise audible transparency or arbitrary-waveform headroom.
Callers must preserve valid spans, exclusive writable storage and any immutable
coefficient borrows; floating-point arithmetic assumes IEEE nearest rounding and
gradual underflow.

## Not supported

Resampling, device/file I/O, automatic loudness, noise shaping and universal moving-control guarantees.

## Verification

Four `filter_design_test` cases cover normalized bands and the earlier transforms, using
independent long-double transfer/center-gain and polynomial reconstruction checks.
The current component gate and independent review are tracked; the standalone example is
`filter_design_example`. FMA, mutation and composition evidence is recorded in the
[validation report](../../../research/projects/smartvektor/wav-example.md).
`filter_design_bench` provides the first benchmark target; quiet-machine baseline
numbers remain pending and no throughput claim is made from smoke runs.
