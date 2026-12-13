# contour

Status: experimental (0.1.0).

Target `vtr::contour`, include `<vtr/contour/model.hpp>`.

Untrusted input: none
Footprint gate: `contour_footprint`

Contour is the project's evolving audio enhancement engine. Its initial default
is inspired by DigiZoid's SmartVektor patents and the ZO product line (Paul Berg).
The current implementation prepares the ideal Figure-3 topology for the WAV example;
An optional fixed-band dynamics composition is documented below; texture and
further dynamics extensions remain separately planned.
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

`<vtr/contour/dynamics.hpp>` is a separate opt-in composition with
`dynamic_cascade` and a `dynamics_stage` borrowing a caller-owned
`audio_dynamics::processor`. Bind that processor first, then pass `{&processor}`
as the final cascade bind argument. The selected stage runs before global
strength/output gain, with binary64 intermediates. Keep the processor, its plan
and all storage alive until unbind; inspect its `last_fault()` for group/detail
when the outer filter reports `stage_failure`. Default `model.hpp` carries no
dynamics state or execution; `contour_static_no_dynamics` checks the minimal
example for absent envelope/gain/dynamics symbols.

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

All three `contour_test` cases pass GCC, optimized Clang and ASan, covering
the 96 rate/control grid, deterministic preparation/silence, and excited stereo
against independent mono execution. The full component gate and independent
review pass; the standalone example is `contour_example`. The WAV composition
also compares with six committed 80-digit time fixtures; FMA/mutation/allocation
evidence is recorded in the
[validation report](../../../research/projects/smartvektor/wav-example.md).
The optional dynamic path adds a long-double full-chain oracle, exact moving-window
state/output checks and cross-stage alias/allocation tests. Its profile, artifact,
fuzz and mutation evidence is in the
[bass dynamics report](../../../research/projects/contour/bass-dynamics-implementation.md).
The subsequent [API-reviewed follow-through](../../../research/projects/contour/api-follow-through.md)
records independent relief timing, live target ramps, reusable serial composition,
typed diagnostics, compatibility checks and final validation. Runnable two-band
caller: `contour_chain_example` (`examples/chain.cpp`).
`contour_bench` provides the first benchmark target; quiet-machine baseline
numbers remain pending and no throughput claim is made from smoke runs.
The [artifact investigation](../../../research/projects/contour/artifact-validation.md)
records calibrated whole-chain measurements, the tracking-bypass change,
caller-backed structural transitions/metering and explicit alias/onset/headroom
limits. These measurements do not establish the owner's preferred texture.
