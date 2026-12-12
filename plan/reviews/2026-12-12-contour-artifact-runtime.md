# Contour artifact runtime: independent draft review

- Date: 2026-12-12
- Baseline: API resolutions in `17e3ec96`; uncommitted runtime draft read afterward
- Owning plan: [smartvektor-patents](../adhoc/smartvektor-patents.md)
- Related API review: [ART-API-R1..R7](2026-12-12-contour-artifact-api.md)
- Method: fresh-session adversarial review, read-only while author builds run

Findings below are confirmed by source trace where stated, but **plausible pending
executable repro** under the review skill's classification. No build, probe,
mutation, measurement or runtime edit was authorized for this reviewer. The
author must retain a failing-first repro/test before fixing each runtime defect.

## ART-RUN-R1 — High: cross-bank root coefficients can overlap nested writable stage storage

**Locations:** `libraries/media/audio-process/include/vtr/audio_process/cascade.hpp:210`
through `:221`; `audio-transition/.../processor.hpp:132`.

The cascade conflict predicate compares each bank's exclusive root object,
section states and scratch against the other bank's full `aliases()` predicate,
then delegates stage-versus-stage conflicts. Neither direction compares a root
coefficient span with the other bank's **nested writable stage** regions.

Concrete failing arrangement: bank A borrows valid coefficients from storage that
bank B's selected stage declares writable; A/B root state, root scratch, objects
and the two selected stages' own resources are otherwise disjoint. The six root
exclusive checks return false and stage-versus-stage conflicts returns false.
Admission can accept B. B subsequently writes A's coefficients during processing,
violating the immutable-plan borrow and invalidating A's processing law. This is
not shared immutable coefficient storage, which must remain allowed.

**Proposed repro:** use a test stage with an external aligned region and explicit
read-only/exclusive region metadata. Place A's coefficient objects in B's declared
exclusive region, then ask both `A.conflicts(B)` and `B.conflicts(A)` and attempt
transition admission. Both conflict queries and admission must reject before
either history changes. Repeat with the overlap in a later serial child; include
a control case sharing only immutable coefficient/plan storage.

**Fix direction:** expose a rights-aware region query, compare all root regions
including read-only coefficients recursively against nested stages, and preserve
symmetric read-only sharing. Missing rights introspection must fail closed or use
conservative `aliases()`; it must not imply disjoint storage.

## ART-RUN-R2 — Medium: meter accepts elementary inconsistent peak/moment/count states

**Locations:** `libraries/media/audio-meter/include/vtr/audio_meter/meter.hpp:47`
through `:63`; `:98` through `:108`; README lines 29–30.

The validator checks finite values and upper bounds, but permits states whose
published metrics contradict one another. For example, `count=1, peak=1` with all
moments zero passes `valid()` and reads peak 1 / RMS 0. No one-sample history can
produce it. Likewise `count=1, peak=1, over_unity=1` passes even though strict
over-unity counting requires a peak greater than 1. This is stronger than the
documented inability to establish arbitrary state provenance: these are simple
finite consistency checks omitted from a claimed validation boundary.

**Proposed repro:** after binding, replace the last channel state with each of
these finite forged states. Verify `read()` returns `invalid_state` and a new
frame fails atomically without updating earlier channels. Also cover positive
peak with zero total squares, total squares below `peak^2`, positive over-unity
count with `peak<=1`, and zero over-unity count with `peak>1`. Preserve tolerance
for actual compensated sums and maximum-count rounding; test true long histories
against any tightened inequalities.

**Fix direction:** add robust necessary consistency conditions (with a documented
numerical tolerance), or explicitly narrow the validation promise to the actual
checks offered and review that contract change. This is not a demand to prove
the provenance of every possible externally forged state.

## Read scope and known draft limits

Read in full for this pass: new `audio-meter` and `audio-transition` headers,
their complete initial unit tests, READMEs, examples, benchmarks and CMake files;
current `audio-process/cascade.hpp`;
and its changed tests. Relevant dynamics/serial/Contour headers were read in full
in the preceding API review. Recursive dynamics readiness/equivalence/tracking
and additional integration tests are known author work still pending, not new
findings merely because they are absent in this draft. No complete library gate
or artifact-quality approval is implied.

The reviewed cancellation implementation starts a return from the last committed
weight, retains the target through successful zero-weight publication, and does
not release either bank on a sticky failure. No new cancellation-state defect
was found in this source pass. Meter all-channel input/state/count preflight
precedes accumulation; finite float32 values with uint64 counts keep sums and
squared sums safely within binary64 range. Its initial tests check the proposed
numerical tolerances on four scale families, but the broader accuracy/domain
obligation remains part of the author's ongoing validation work.

The original API review remains unchanged. Carry unresolved runtime findings into
the owning plan; commit this report before source fixes.
