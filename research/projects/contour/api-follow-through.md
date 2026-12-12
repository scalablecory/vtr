# Contour API-reviewed follow-through

2026-12-12. Owner-authorized behavior and organization changes after the
[self-review](../../../plan/adhoc/smartvektor-patents-self-review.md). Baseline
`61e30f20`. Work stays in the git-cow worktree on `research/smartvektor-patents`.
This document records the new implementation separately from the previous
[bass dynamics evidence](bass-dynamics-implementation.md), whose measurements
and counts describe the earlier revision.

## Review before implementation

The [component contract](../../../plan/adhoc/smartvektor-patents-api-review.md)
defines object roles, borrows, reset/update semantics, a concrete two-stage
caller and failure transport. The independent
[API review](../../../plan/reviews/2026-12-12-contour-api.md) was committed in
`debdc18e` before runtime edits. Its API-R1 through API-R4 exposed finite-ramp/
bypass ordering, borrowed-node lifecycle, typed bind errors/detail validity and
access-aware cross-stage aliasing. Written resolutions preceded implementation.

The [two-stage example](../../../libraries/media/contour/examples/chain.cpp)
compiled and ran early using `tools/probe.py`, before migrating the WAV caller.
It queries storage, supplies two disjoint named workspaces, binds both bands and
the cascade, updates a live target, advances windows using frame counts, and
coordinates reset/unbind. All setup/process results are checked.

The [source review](../../../plan/reviews/2026-12-12-contour-api-code.md) found
CR-R1: process-time stage-owned alias rejection lost detail. The report was
committed in `07568de6` before the fix. A retained test built against the unfixed
branch failed exactly on missing `stage_detail` (one case, one failure; local
`build/contour-api-cr-r1-before.log`). The implementation now captures cause/index
before the sticky failure. Final evidence is still pending below.

## Code boundaries and costs

- Core supplies a shared non-dereferencing byte-overlap helper. Media packages
  declare the core dependency; no new all-purpose runtime service is introduced.
- Gain-curve prepares immutable transfer constants once. Existing convenience
  calls still validate/prepare per call; prepared evaluation checks new levels.
- Audio-dynamics separates power-controller preparation/evaluation, band
  preparation, named workspace/layout, and stateful execution. The umbrella
  remains `band.hpp`. The controller is usable without an audio filter.
- Channel membership/normalization geometry is separate from five-double group
  histories. All geometry/state/scratch sizes and alignments are queried. Nodes
  are noncopyable/nonmovable and borrow all variable storage.
- Audio-process adds named workspace binding and fixed-length homogeneous
  serial wet stages. Typed bind/progress details exist only for selected detailed
  stages; default/untyped error APIs remain base-only. Each serial failure carries
  the original cause and stage index by value.
- WAV parsing, preparation, bounded I/O and rendering have separate headers.
  Application failures preserve base category, origin and optional typed detail
  before local processors die; CLI causes are named rather than numeric codes.

The selected controller pays for five group-state doubles plus a separate
membership-count/weight geometry record, and one processor-owned live control
ramp shared by all groups. The old state had three doubles plus a cold count.
These costs are deliberate and queried; default static Contour selects none of
the dynamic state. No performance gain is claimed from moving constant work into
preparation until a guarded measurement is possible.

## Behavior and limits

Sustain reduction has engage/recovery smoothing. Onset relief has independent
rise/fall smoothing (defaults 5/30 ms), is limited to the current sustained cut,
and never produces positive dynamic dB gain. This separates two response duties
that previously shared one gain smoother. It changes enabled dynamic sound;
the disabled/default static path stays unchanged.

Live amount/punch targets ramp over exactly N admitted frames, with N the ceiling
of sample-rate times positive `control_seconds` (default 10 ms, UINT32_MAX bound).
Retargeting starts from current values; the final frame assigns exact endpoints.
Same-target updates do not restart. Invalid updates preserve the old ramp.
Punch-only ramps finish at zero amount while unused wet histories freeze.
Rejected input/backpressure/zero budgets do not advance a ramp; admitted arithmetic
failure may advance it and is sticky. Reset restores both current and target to
prepared initial controls, clears histories and preserves cold geometry.

Structural frequency/Q/curve/timing/map changes still require prepare/rebind.
Rebind/reset is not click-free; no full coefficient-transition or lookahead system
is silently added. Only target updates/read-only inspection are allowed directly
on a node while a cascade exclusively owns its processing. No synchronization,
positive attack boost, limiter or instrument-separation guarantee is added.

## Verification ledger

In progress. The compiled two-stage caller and failing-first CR-R1 reproduction
are recorded above. Initial integration configuration found a duplicate CTest
footprint name on the second example; the second example now has a distinct run
test and uses the existing minimal-consumer footprint gate. No product behavior
was exercised by that configuration failure.

Planned/current checks: core overlap boundaries; prepared-curve independent
references; controller long-double oracle, repeated attacks and finite ramps;
two-stage shared-readonly/conflicting-write layouts, binding/runtime cause
transport, sticky detail, moving windows and reset; full WAV oracle, CLI, parser
campaign and allocation watch; GCC/Clang/ASan/FMA; component gates, standalone
packaging, freestanding links/runtime and default no-dynamics footprint; scoped
compliance and retained source mutations. Results, measured modulation products
and guarded timing attempts will be filled from completed logs, not inferred from
source review. Calibration, desired analog character and comparative listening
remain separate open questions.
