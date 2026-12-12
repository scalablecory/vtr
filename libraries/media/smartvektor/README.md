# smartvektor

Status: experimental (0.1.0).

Target `vtr::smartvektor`, include `<vtr/smartvektor/model.hpp>`.

Untrusted input: none
Footprint gate: `smartvektor_footprint`

Experimental ideal Figure-3 patent-topology preparation for the WAV example.
`prepare(rate, controls)` returns four independently stable binary64 sections;
`controls` exposes continuous bass and treble. Rate accepts 10,000–192,000
frames/second, including fractional rates; default controls match the hypothetical
research fixture's P1/P2=10 kOhm. Knobs map linearly to rheostat values 100..100000
ohms plus the hypothetical 100-ohm series resistors.

This is the derived loaded input/feedback/output-coupling transfer, implemented
as order 2+2+1+1 sections, not a generic bass boost. Its global inverting-stage
polarity is compensated before audio-process dry/wet strength mixing. The
component values are explicitly the research's hypothetical BOM, not recovered
ZO values or a measured fit. Extra parametric sections are independently
prepared by filter-design and appended by the consumer; there is no fixed limit
on their count in the processing library. No original-unit texture, nonlinearity
or hardware fidelity is asserted. Depends on audio-process and filter-design.

## Ownership

Synchronous; coefficients are returned by value with no retained views.
All library storage belongs to the caller. No heap allocation, exceptions,
coroutines, OS API, global mutable state or background work. Cancellation is
returning from the synchronous call; there is no in-flight operation to reclaim.

## Limits and frames

No internal allocation or coroutine frames. Preparation returns a fixed four-section
array; sample processing/storage is supplied separately through audio-process.

## Known hazards

Hypothetical component values and bilinear warping do not establish production ZO behavior.
Callers must preserve valid spans, exclusive writable storage and any immutable
coefficient borrows; floating-point arithmetic assumes IEEE nearest rounding and
gradual underflow.

## Not supported

Resampling, device/file I/O, automatic loudness, noise shaping and universal moving-control guarantees.

## Verification

All three `smartvektor_test` cases pass GCC, optimized Clang and ASan, covering
the 96 rate/control grid, deterministic preparation/silence, and excited stereo
against independent mono execution. The full component gate and independent
review pass; the standalone example is `smartvektor_example`. The WAV composition
also compares with six committed 80-digit time fixtures; FMA/mutation/allocation
evidence is recorded in the
[validation report](../../../research/projects/smartvektor/wav-example.md).
`smartvektor_bench` provides the first benchmark target; quiet-machine baseline
numbers remain pending and no throughput claim is made from smoke runs.
