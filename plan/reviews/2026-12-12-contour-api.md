# Contour API review before implementation

Index: ids none. Subject: The Contour API, before implementation.

- Date: 2026-12-12
- Reviewer: Codex, separate session from the author
- Runtime baseline: `61e30f20`
- Proposal: [component contract and two-stage caller](../adhoc/smartvektor-patents-api-review.md)
- Owning plan: [smartvektor-patents](../adhoc/smartvektor-patents.md)

This is an API review of a proposed change, conducted before its runtime code
exists. Findings below are contract ambiguities or design hazards, not confirmed
production bugs. No builds, source mutations or implementation edits were run.
Resolve the remaining decisions in the contract before implementation; then
exercise them in the compiled caller and tests.

## Findings

### API-R1 — finite ramp and bypass ordering need a complete contract (medium)

Proposal lines 20–22 and 72–79 promise ramped amount/punch, exact endpoints and
advancement on admitted frames, while zero amount freezes unused wet state.
The ramp duration/units, retargeting rule and bypass ordering are unspecified.

Concrete caller sequence: start at amount zero, call `set_controls` with amount
still zero and a different punch value, then admit frames. An early identity
return that freezes all group state prevents punch from reaching its target,
contradicting the finite-ramp promise. A subsequent amount increase then begins
from an unexpectedly old punch value. An exponential smoother also cannot by
itself establish the promised finite endpoint without a stated snap rule.

Specify a positive duration or normalized slew-rate convention, rate-derived
per-frame step, endpoint bound including sample rounding, behavior on a second
target before completion, and same-target updates. Advance relevant controls
before deciding whether audio/filter/envelope work may freeze. For example,
retarget from the current value; clamp each linear step to its target; amount
zero may freeze band/envelope history while punch still advances. Tests should
include zero amount with punch-only updates, retargeting/reversal, zero budgets,
backpressure, one-frame partitions and fractional rates.

The author subsequently proposes a bounded linear slew. This resolves the
infinite-exponential concern, but its exact preparation and ordering semantics
still need to be written down.

### API-R2 — borrowed node lifecycle and reset target are ambiguous (medium)

Proposal lines 17–22 and 53–64 require stable borrowed processors/workspaces,
but do not explicitly restrict independent node operations while a cascade
borrows them. The sample deliberately retains `a` to call `set_controls`.

Concrete caller sequences: bind `a` into a cascade, then independently rebind,
reset, unbind, copy or process `a`; or bind the same processor into two different
cascades. These operations can change validated geometry, double-advance shared
histories or leave outer sticky failure state inconsistent with inner reset.
Live `set_controls` is intended; that does not imply every node operation is.

Specify which methods remain legal under a composition borrow. Require node
address/lifetime stability and exclusive processing ownership; constrain copying
or clearly state that copying a bound processor does not create independent DSP
state. Define cascade reset as the coordinated reset boundary. Also state whether
reset restores both current controls and targets to prepared initial settings;
restoring only current controls would immediately restart a previous live ramp.
Invalid updates and failed rebind must preserve the prior target/binding/history.

The author's follow-up says initial controls apply immediately on bind/reset.
That still needs an explicit statement about the target and allowed borrowed-node
operations. These are caller-contract decisions, not requests for synchronization
or a new allocation mechanism.

### API-R3 — typed fault transport must cover binding and detail validity (medium)

Proposal lines 23, 49–50 and 80–84 describe typed stage detail and preservation of
binding failures. Existing `basic_cascade::bind` returns `expected<void,error>`;
the existing stage protocol exposes only `valid(channels)`, a boolean. Neither can
identify which serial stage refused binding or distinguish invalid geometry from
a workspace conflict. Process progress alone does not close that information gap.

Specify the selected-stage validation result and the route by which its cause and
stage index reach the application. A detailed validation result or explicit
composition-level bind failure record is sufficient; the default cascade need
not carry dynamic-component fields. Define detail validity, especially for base
filter failures, successful/zero-progress results and sticky retries. A reused
stage's old fault must not be presented as the cause of a later static-section or
output-conversion failure. Store/return detail by value before the WAV-local node
dies. Tests should force a second-stage bind rejection, a second-stage runtime
failure and an unrelated base failure, verifying exact cause/index/channel/group.

### API-R4 — access-aware conflict checks are part of the stage contract (low)

Proposal lines 55–57 allow shared immutable plans/maps and reject shared writable
storage. A single `aliases(pointer,bytes)` predicate, as in the current adapter,
does not by itself distinguish those access modes. Comparing every view of one
stage with every view of another would reject legitimate shared plans; comparing
only mutable views with mutable views misses a stage's scratch overlapping another
stage's immutable plan/map or processor object.

The author's pre-implementation resolution is `Stage::conflicts(other)`, checking
exclusive/writable storage against all other borrowed storage and processor
objects while permitting read-only/read-only sharing. Record that as a required
serial-stage protocol operation, including geometry that bind initializes and
then treats as immutable. Duplicate processor references must conflict. Add
positive shared-plan/map tests and negative partial-overlap/cross-access tests.

This shape is acceptable once explicit in the contract. No heterogeneous graph,
runtime type erasure or additional heap ownership is needed for the proposed
homogeneous fixed-length serial composition.

## What was read

Read the entire proposed API document, the repository adversarial-review skill,
and the complete current headers `audio-dynamics/band.hpp`,
`audio-process/cascade.hpp`, `contour/dynamics.hpp`, `gain-curve/compression.hpp`
and `signal-envelope/envelope.hpp`, plus the complete audio-dynamics README.
The author supplied additional proposed layout/controller/serial-stage choices
during the review; their disposition is identified above. This was not a fresh
audit of unchanged WAV/sample/filter kernels or a rerun of prior validation.

## Assessment and follow-through

The component division, named workspace and separate cold geometry are coherent.
The two-stage caller is useful: it exposes access-aware conflict checks and the
loss of bind/runtime cause information at composition boundaries. Independent
controller evaluation makes the new timing law testable without audio filtering.

API-R1 through API-R3 need explicit contract decisions before runtime work;
API-R4's proposed resolution should be incorporated and tested. No behavior is
marked implemented by this review. After implementation, review actual source
and meaningful tests independently; this document does not replace that gate,
mutation evidence, numerical artifact characterization or listening evaluation.
