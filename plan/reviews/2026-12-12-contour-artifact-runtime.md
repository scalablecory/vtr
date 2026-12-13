# Contour artifact runtime: independent draft review

Index: ids none. Subject: The Contour artifact runtime (draft).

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

## ART-RUN-R3 — Medium: serial stages do not satisfy their own recursive child fault protocol

**Locations:** `libraries/media/audio-process/include/vtr/audio_process/serial.hpp:25`
through `:31`; `examples/contour-wav/failure.hpp:30` through `:43`.

Follow-up source review at `a685ffd5`: an outer
`serial_stage<serial_stage<contour::dynamics_stage, 2>, 2>` cannot instantiate
`validate()`, because it calls each child's `conflict_fault()` and `serial_stage`
does not provide that method. The new test named “nested dynamics” exercises a
single serial layer containing dynamics leaves; it does not establish recursive
serial composition. The readiness, configuration and region predicates otherwise
recurse, making the missing child-fault protocol easy to overlook.

A related composition boundary is WAV `attach()`: for any nested detail with
`cause` and `stage`, it assigns `detail.cause` directly to
`optional<audio_dynamics::fault>`. At depth two the cause is another serial detail,
so the application's generic render error path also fails to compile. One scalar
stage index cannot retain the complete nested path without a declared flattening
policy.

**Proposed repro:** compile a two-level serial composition with four independent
dynamics nodes through cascade binding and transition admission; exercise a
later-child alias and a later-child runtime fault. Compile the same chosen stage
shape through the generic WAV render path if recursive stages are supported
there. No probe was run by this reviewer; this remains plausible pending compile
repro under the skill's classification.

**Fix direction:** make a serial stage conform to its own documented child fault
protocol, preserving accurate nested cause/index data, and recursively adapt the
application fault detail (or explicitly constrain the application to its offered
stage shapes). If recursive serial composition is intentionally not offered,
constrain it clearly and remove any recursive-composition claim rather than
allowing a missing-member diagnostic deep in `validate()`.

**Author response reviewed before fixes:** add
`conflict_with(other) -> optional<fault_detail>` on composite stages, walk child
pairs recursively and wrap the accurate this-child index at every level.
`validate()` uses that detailed protocol when available, with the existing
`conflicts()`/`conflict_fault()` fallback for leaves; composite `conflicts()`
delegates to the detailed walk. This is a suitable resolution and avoids inventing
an index-zero composite fault. Include a true two-level accepted composition,
later-child collision and full nested runtime-cause regression. The application
must recursively extract leaf causes and declare its human diagnostic indexing
policy separately from the cascade/transition's complete typed nested cause.

## Follow-up disposition at `a685ffd5`

Read the author's retained `build/artifact-review-failing-first.log`: both R1 and
R2 tests compile and fail on the original behavior. Read
`build/artifact-integration-tests.log`: the repaired meter/transition cases pass,
along with the selected runtime suites, CLI and new examples. These are existing
author-produced logs, not reviewer reruns. Source now checks root coefficient
regions against nested exclusive regions symmetrically while permitting immutable
sharing; meter validation rejects the reported elementary contradictions and
retains all-channel preflight. **R1 and R2 are repaired for their named repros**;
the overall gate/independent measurement obligations remain open.

Also read `build/artifact-reenable-failing-first.log`: the warm-reference
re-enable case compiles and fails at all four tested rates before default
tracking. The new processing path tracks at zero amount, retains exact dry
output through the gain-one branch, and leaves explicit freeze/structural identity
behavior intact. Ready/configuration queries inspect selected node health and
settled live controls without changing histories; configuration comparison
includes prepared settings, sample rate and effective group mapping. No new
runtime fault was found in those paths in this source pass.

Reviewed the WAV observer's synchronous lifetime/error flow. It borrows the meter
and external fault slot for the render call, meters pre-encoding processed
samples, returns errors before encoding/writing the affected block, and the CLI
removes incomplete output after render/close failure. The CLI comparison tests
meter values against decoded float output and require unchanged audio bytes.
The observer error path itself is not directly exercised by that successful CLI
test; functional failure testing remains part of completion validation.

This follow-up read also covered the complete new transition/meter unit files,
both complete dynamics unit files, the complete audio-process unit file, full
WAV `app.hpp`, `main.cpp`, `meter.hpp`, `failure.hpp` and CLI test, and the changed
equality additions in controller/curve configuration. WAV simulator test names
were searched to establish the observer failure coverage gap; its unchanged
existing bodies were not re-audited. No new jobs or source changes were made.

## R3 verification disposition at `2bf5e3e7`

Read the complete updated serial header and changed WAV failure/render paths,
the new three-case observer test file, and the two-level serial acceptance,
later-child collision and runtime-cause tests. `conflict_pair()` now uses a
child's detailed `conflict_with()` when available, otherwise the legacy leaf
protocol. Composite queries wrap each actual child index. The typed WAV error
stores the selected nested tree by value; recursive `attach()` separately extracts
the leaf and preserves the documented outer diagnostic index. The unselected
render still returns the original application failure type. There is no imposed
fixed nesting depth.

Inspected author-produced logs `build/artifact-nested-failing-first.log` and
`build/artifact-wav-nested-failing-first.log`, which demonstrate the two reported
compile failures before repairs; `build/artifact-nested-fixed.log` and
`build/artifact-observer-tests.log` show the repaired two-level and application
cases pass. **R3 is repaired for its named repros.** No independent rerun was made.

Observer tests now directly reject before encoding/writing the affected audio
block and retain named origin, preserve full typed nested render failure, and
cover malformed input, count exhaustion and corrupted meter state. The complete
tree test uses a rejecting nested-detail adapter; the separate real two-level
cascade test supplies actual nested processing/collision behavior. Source review
found no additional defect in these repairs. Final gate/mutation/portable and
artifact measurement obligations remain separate; see also the new
[analyzer review](2026-12-12-contour-artifact-analyzers.md).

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
