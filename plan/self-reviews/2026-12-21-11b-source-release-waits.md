# Self-review: selected source release waits

## 1. Header

- Date: 2026-12-21
- Task/plan: phase11b optional source-bound release waiting and successful completed-read
  discard proof; cycle1 selected fixed/paged providers and B-to-stream adapter.
- Branch: codex/m5-source-wait
- Source revision: 6a091805831d3843dd0e9d48d2095a4dc7f8cf14
- Reviewed merge: 8e8a573cde8a0ca11d9c0ee59dc041b0650a50de
- Lead notes: merged without conflicts or runtime fixes. Lead checked PLAN regeneration,
  ran postmerge deps (actual exit0,109s), read its full log, and pushed main. Its reported
  tool tests were1243 in86.719s,120libraries with0errors,109decisions. Other-preset stale
  metadata skips were expected; worker profiles had been validated. I fast-forwarded
  this branch to that checked merge before writing this review.

Cycle1 landed; exchange-native/ring propagation, actual application/HTTP source bindings
and independent receive parts remain open. Evidence is plan/adhoc/m5-source-wait-cost.md
and decision0120. This review proposes follow-ups, not additional runtime changes.

## 2. Process

The first scratch commit and concrete state/source/caller proposal were useful. They
made the source policy reviewable before an API rewrite. My initial preference for a
basic-pool template plus default alias was too broad: equal sizeof would not preserve
default type names, source-location metadata or linked behavior. The lead required the
existing concrete identities to stay. Inspecting the protected grow/release dispatch
and paged slab-owner path first would have produced that smaller design sooner.

The resulting providers select notification at construction, including acquisitions
through buffer_pool&, without forwarding records. Capturing the paged owner before
delegating release matters because delegation may free the slab holding the context.
The portable acquire header takes a queue policy; executor depends on async-io, so a
direct executor include there would have created the wrong dependency direction.

I should have made the real shared matrix fixed AND paged from its first build. The
first version combined real fixed-source backend proofs with paged unit coverage. The
final matrix correctly runs the same cases over both providers on kernel TCP, native
TCP and sim::stream. Paged integration uses one16KiB buffer per slab, a seeded refusing
allocator reference with fail_after1 and a warm acquisition; zero-live explicit allocator
recovery remains a separate unit case. This is stronger than inferring integration from
the generic template or a callback count.

## 3. Inefficiency

The combined pools/async gate passed, but its log-write span was590.15s. That is not an
under-five-minute inner run. The async component-all builds expanded to275/277/275steps
on GCC/Clang/ASan, taking49.7/85.4/119.3s; standalone async took119.3s to build. Adding
executor/simulation dependencies to the selected test target pulled a much wider build
graph into component-all/standalone validation. I inspected named test plans, but did
not inspect that expanded gate graph before launching the full gate. A future bounded
test target/layout should be designed with both the named test and gate graph visible.

The gate launch also omitted Python -u. Its redirected log stayed buffered, forcing the
lead to distinguish a live build from missing progress using exact process ownership.
We correctly did not restart it. Future launches should be unbuffered from the start.

The footprint tool deleted temporary baseline ELFs. I then needed a lead-assigned capture
tree to retain both compiler baselines, configurations and commands. The extra builds
were warm and small, but the repeated artifact work was avoidable. --workdir chooses a
temporary parent; it does not preserve the raw evidence.

## 4. Rework

The lead found two selected-operation lifetime issues during source review. I detached
the stream pointer at await_resume so the operation destructor need not dereference a
destroyed stream. I also replaced the selected use of linked_cancel_source with a small
selected parent registration that detaches at observation, allowing the parent source
to reset or die while the observed awaiter remains alive. No default cancel.hpp change
was needed. A heap-owned stream and ASan make the former lifetime oracle concrete.

The close/native-read case initially returned canceled because linked cancellation won
before B observed close. The selected driver now maps cancellation to closed only for
local close, preserving successful/native noncancel terminal precedence. A scripted
test also needed its actual poll; assuming ready data implied immediate completion was
an incorrect fixture assumption.

The first cancel-unlink mutant survived: the testcase released storage only after the
canceled waiter had been destroyed, whose destructor independently unlinked it. Moving
release before queued cancellation observation exposed duplicate publication and killed
the mutant. Guard tests now exit without fixture unwinding if an incorrectly accepted
operation drop returns, so a later source assertion cannot counterfeit a guard kill.

I initially appended the freed-stream mutant after a successful linux-asan invocation
without storing that preset in its entry. The closing default run therefore reported
18kills and one GCC survivor, not19kills. Existing spec support already solved this:
entry115 now records preset linux-asan and its reason. The targeted rerun compiled,
passed baseline and killed it. The final evidence is18GCCkills plus1ASankill, separately
from2provider kills. No runtime change was made merely to force a GCC failure.

## 5. The work product

Separate selected headers preserve ordinary source and adapter types. Two actual plain
consumers matter: pools_example constructs a fixed pool; unchanged pools_paged_test
instantiates default paged pools. Both compiler raw pairs had zero measured allocated
section/symbol differences. A single fixed witness would not establish paged isolation.
Selected costs are explicit: stream addition16/8bytes on64/32-bit, source/signal/waiter/
operation layouts, and3GCC/2Clang allocations for an exhausted selected read. DWARF
distinguishes Clang's elided acquire frame. None of this is a runtime speed claim.

The selected fixed initializer/release copies the checked freelist pattern from
buffer_pool.hpp. It needs a maintained mirrored-code relationship or an extraction
home. The likely home is the pools component's internal storage initialization/release
machinery, not async-io. A future extraction must preserve default concrete identities,
allocation behavior and inactive code/data on actual fixed/paged consumers at both
pointer widths. It is not worth forcing a broad default refactor merely to remove this
small duplication. An immediate follow-up can identify the paired source ranges and
required joint tests; extraction should happen when those semantics next change, with
the same cost evidence. Selected paged release already delegates the original code.

## 6. Scripts and tools

The historical --since selection estimated88minutes because the added queue-stream
test changed a shared binary. The lead chose current narrow proofs and fresh complete
ordinary baselines instead. Exact checks showed107old entries/unique target strings
retained,4other test TUs unchanged, and the old stream TU identical after removing only
the added testcase. Those107 remain historical detection evidence, not current kills
or an unchanged consumed binary closure. A canonical tool mode distinguishing unchanged
filtered assertion bodies from changed whole binaries could make this boundary easier
to review; it must report both facts rather than silently narrow validation.

Useful tool changes would be footprint diff --artifacts DIR to save raw pairs/config/
argv before cleanup, mutation append preserving an explicitly selected nondefault preset,
and a gate plan exposing the expanded component-all/standalone graph before execution.
Gate logs should record monotonic start/end elapsed time. The590.15s value here comes
from raw-log birth-to-final-write timestamps, not an independent process stopwatch.

## 7. Instructions

The worker instruction "Cost... strict pay-for-use means zero there" was necessary,
but a type-preserving requirement should be explicit before recommending a template
alias conversion. "Every behaviour... shown with tools/mutate.py" also needs effective
oracle preset in the saved record, not just a successful one-off command. Existing
per-entry preset support was available; I failed to use it initially.

"A block copied from another component says mirrored... until it is extracted" does
not directly describe a same-component checked freelist copy, but the maintenance risk
is the same. The brief/merge rule should require a paired-source or extraction-home
note for internal ownership code too. No instruction required a universal notifier,
default allocator change or import of rejected receive-parts representation.

## 8. Recommendations

- **Tool:** preserve explicit nondefault mutation presets when appending a killed entry;
  show effective presets in selection summaries before the closing run.
- **Tool:** retain requested raw footprint artifacts before deleting temporary trees;
  make --workdir's cleanup semantics clear.
- **Tool/skill:** preview expanded component-all/standalone build work before a gate;
  record monotonic elapsed time and use unbuffered captured progress.
- **Agent/brief:** require the real backend/source cross-product early, and separate
  actual plain fixed, plain paged and selected-state cost witnesses.
- **Code/rule:** file the fixed-provider mirrored initialization/release relationship
  and future pools-internal extraction home, retaining strict default type/cost checks.
- **Plan:** keep cycle2 source preservation/HTTP bindings and independent mutable parts
  explicit; this unit's selected adapter proof does not close those requirements.

## Lead filing

Filed backend/source matrix and distinct plain-consumer requirements in the worker
brief, stored compiler/sanitizer oracle selection in the test rules, and internal
ownership-copy maintenance in the code rules. The paired fixed-provider sources,
joint tests and pools-internal extraction home are recorded in plan/upkeep.md.
The existing footprint-retention, mutation-provenance, build-planning, standalone
scope and gate-timing requests in plan/tools.md carry these repeated observations.
No duplicate runner or raw-capture tool is requested. Per-entry mutation presets
already work; the proposed extension is preserving and exposing them during append
and selection. Cycle2 and parts were already explicitly open, so no duplicate phase
item was added. No runtime refactor or broad mutation replay was added to this cycle.
