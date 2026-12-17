# 0084: Section kernels and explicit coefficient transitions

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-17)
- Date: 2026-12-11
- Phase: none; ad-hoc `research/smartvektor-patents`
- Governs: `libraries/media/signal-filter/`

## Context

The owner requested implementation of the five code changes in the
[self-review](../../plan/adhoc/smartvektor-patents-self-review.md). The existing
verification model mixed section arithmetic, frame validation, output conversion
and stream lifecycle; raw coefficient replacement retained incompatible DF2T state.
Section preparation also relied only on root proximity and one gain placement.

## Alternatives

- Keep a monolithic model and anonymous arrays, or extract named mathematical
  value types and a separate kernel/frame/stream boundary.
- Validate and mutate sample state unconditionally, or expose pure evaluation plus
  a checked convenience path with specific errors and no state change on failure.
- Retain old state on coefficient replacement, reset it explicitly, map known
  input/output history to new coordinates, or crossfade two independent banks.
- Allocate transition state lazily, reserve it for every filter, or select a
  separate policy with explicitly queried caller-owned banks.
- Keep the original order/gain heuristic, or search bounded alternatives against
  stored-coefficient arithmetic and measured frequency/transient state peaks.

## Decision

Extract `signal-filter` as a portable independently packaged component. It owns
named binary64 coefficients/state/history, normalized-section validation, pure
DF2T evaluation, checked advance and optional history projection. It owns no audio
format, stream state, allocation, clock or control queue. Frame conversion and the
verification driver's explicit lifecycle/errors are separate adapters using it.

Expose replacement semantics explicitly. `replace_reset` is a cold reset/rebind
of the same topology. History projection is a primitive satisfying the new
recurrence with two known past inputs/outputs; it does not promise a click-free
change. An optional cold-target crossfade uses two caller-provisioned state and
scratch banks; ordinary frames pay for neither bank nor crossfade fields/work.
The first/last fade frames use the old/new outputs exactly. Duration is at least
two frames; an overlapping request returns `transition_busy` without mutation.
The caller can query remaining frames and schedule another accepted request.

An equal-valued update adopts the new coefficient table while preserving state.
Coefficient tables are immutable borrows. A completed fade releases the old table
borrow. Draining before completion cancels the pending target borrow; reset also
cancels it and starts the active/source configuration from zero state. The active
table remains borrowed until replacement/unbind. No implicit queue or event shift.

Offline preparation now considers all six three-section permutations and bounded
power-of-two gain redistributions whose product is one. Constrain numerator size,
reject candidate underflow, and require no measured calibration case to worsen.
The metric includes section output and both state values, sampled tones and five
transient stimuli. Denominators remain unchanged and stored stability is tested
separately. This is finite-set conditioning evidence, not a universal peak bound
or a replacement for waveform/domain-specific numeric acceptance.

## Consequences and evidence

Named structs retain the two-double state/five-double coefficient layout.
Checked failures identify coefficient/input/state/overflow causes; the frame/stream
adapters additionally report channel/section, storage/view/lifecycle errors and
actual committed progress. No silent clamp, noise or state flushing is introduced.

Excited-signal comparison demonstrates tradeoffs: history projection preserves
steady DC in a tested same-DC-gain change, whereas a cold crossfade avoids the
initial jump but can dip before its target settles. No mechanism is declared a
universal sound-quality winner. Full arbitrary control automation remains a
separate component task; the implemented policy rejects requests it cannot admit.

RF-01/RF-02 table-borrow/EOF behavior was independently reviewed before correction.
The plan records regression, mutation, release-gate and conditioning results as
they complete. No original-ZO circuit values or preferred texture is inferred.

## Production streaming transitions (2026-12-12)

The owner authorized the artifact/limitations plan after an API review.
`audio-transition` promotes caller-backed two-bank transitions into a shippable
component. Unlike the older test model it preserves pre-bound bank histories,
supports warmup and bounded cancel-to-source, and commits the active borrow only
after a successful endpoint publication. Linear weights sum to one: equal-power
mixing would boost identical correlated streams. Phase cancellation is an explicit
tradeoff; cold candidate histories remain the caller's preparation choice.

Selected double-output cascades defer float range/rounding to the final publisher;
default float output/layout remains unchanged. Recursive readiness, effective
configuration equivalence and rights-aware storage conflict queries make nested
stage ownership inspectable without resetting the excited source. ART-API-R1..R5
and ART-RUN-R1 drive the tests; unsupported custom stage introspection fails closed.

Independent `audio-meter` reports sample peak/DC/RMS with float32 inputs, double
compensated moments and uint64 counts. Full valid float32 moment sums fit double,
so scaled RMS storage is unnecessary. Explicit preflight rejects bad input/state/
counts atomically. No processing gain, denoising or limiting follows from a meter.
Offline interpolation remains separate and carries convergence/error caveats.
