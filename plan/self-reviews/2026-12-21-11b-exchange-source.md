# Author self-review: selected exchange-native sources

- Date: 2026-12-21
- Author: Codex, the implementation worker
- Task: selected provided-buffer TCP and simulated exchange source preservation,
  release/recovery waiting and actual fixed/paged endpoint proof
- Plan: [phase11b root-binding item](../done/phase-11b-io-model.md),
  [implementation report](../adhoc/m5-exchange-source-cost.md)
- Branch: codex/m5-exchange-source
- Reviewed source: fbca1efc; final worker handoff 05c3855d43d9b9dff8b13c7f3f499a47c548ca72
- Source adoption: merge e478992b7837252bb819ebfb969a840776dd2eb5
- Lead notes: no conflicts or lead runtime fixes. Lead reports main deps actual0,
  direct 108.24s, and push origin/main actual0. Checked main was fast-forwarded into
  this tree before writing this review. This is an author retrospective, not an
  independent adversarial review or another runtime validation pass.

## Process

The scratch commit, actual API inventory and lifecycle table were useful. They exposed
that source release and native ring recycling are different ownership events before
the API rewrite. The concrete provider getter prevented a typed capability view from
being paired accidentally with a different native pool. First Linux selection/cost
work before the simulator rewrite also established that the ordinary implementation
could remain unchanged rather than being renamed into a template alias.

I would make the transition table more precise before copying asynchronous helpers.
For each queued terminal I should record separately: scheduler admission, operation
pending/terminal state, list membership, one-read admission, the retained continuation,
and what may resume or destroy the current driver. The original table covered close
and terminal observation but did not expose all those intermediate states. The lead's
two transition reviews found real holes in the selected implementation before merge.

The same fixed/paged shared suite over actual Linux and simulated exchange endpoints
was the right acceptance boundary. Provider-only tests would have missed source
erasure and model timer retries. Production HTTP/application roots and automatic
native-capacity publication stayed explicit open work rather than being inferred from
the new fixture bindings. The prior native-TCP copy adapter remains separate evidence.

## Inefficiency

Several avoidable oracle mistakes caused rebuilds: a nonexistent test-main macro,
confusing immediate completion with inline coroutine resumption, expecting all source
storage back before a native registration released its kernel-ready lease, declaring
a destructor counter after its owning backend, and measuring observer frees across a
paged-refusal record allocation/free interval. Reading an existing test's ending and
listing every allocation/release boundary first would have prevented these.

I also combined too many mandatory document reads in one output and hit truncation.
Bounded ranges with a simple read inventory would have preserved the required context
without large repeated output. A read-only plan query used a filename-style argument
instead of the accepted phase name; it failed without writes and bought nothing.

The attempted inline-publication mutation over a permanent observer was the largest
unnecessary retry. It re-registered the observer inside the publisher's drain and
timed out. The existing bounded acquisition oracle already tested exactly that source
primitive. Its current rerun was sufficient alongside actual endpoint observations.

The combined component gate took 737.79s, not an inner-tier success. Its one deps pass
took 108.0s; ASan async component-all expanded 285 steps/105.0s; standalone builds took
118.6/124.9/119.7s for async/uring/simulation. These are actual observed tool costs,
not cold compile counts. They belong in the existing gate timing/dependency-expansion
backlog, not a new capture project or a reason to repeat completed gates.

## Rework

The initial shared cancellation check required the read to remain non-ready after
cancel. The contract permits immediate terminal completion while forbidding inline
resumption of another coroutine. Its early co_return then destroyed a still-pending
write, so an abandonment guard obscured the original bad assertion. I moved release
observations before cancel, recorded checks without abandoning active operations, and
drained terminals. Lost native data-drop storage is diagnosed before registration
cleanup; queued unpost failure is diagnosed before dereferencing freed nodes.

The native close test initially counted a kernel-ready buffer as a source leak.
Correct accounting distinguishes source-free storage, reader-owned leases and backing
retained by the registration. Full source return is asserted after binding teardown.
A separate real spare=1 transfer proves reader recycling does not publish original
source release, while unregistering the retained original lease does.

The lead found that ending/popping an operation before allocating its completion event
could strand its continuation if scheduling threw. I replaced that with scheduling
before unlink/terminal transition, allocation-free failure drains in queued context,
and an explicit documented panic for noexcept terminal-event admission failure. The
isolated panic oracle distinguishes terminate and exits without cleanup on incorrect
acceptance; initial write admission has a successful retry control.

Deferring the terminal then exposed a second hole: clearing the read pointer allowed
another read while the canceled operation was still pending. The selected reservation
now retains admission, suppresses delivery and prevents duplicate cancel/close terminal
events until completion. Its child oracle exits before unrelated destructors can mask
incorrect second-read admission. Cancel-before-close precedence is checked separately.

For close from a resumed reader, the executing observer frame must remain owned through
final suspend. A suspended observer is freed at close; a completed active-close frame
remains until backend/end destruction. An independent free counter before later cleanup
proves that distinction even where ASan cannot poison custom pool storage. The guard
removal mutant is killed by that lifetime observation, not inferred from data delivery.

No runtime rework was required after the source merge. The lead's post-merge deps run
and push succeeded; known tool warnings/skipped stale other-preset metadata were not
promoted into fresh validation claims.

## Work product

Separate selected headers and nonvirtual selected-only native helpers preserved the
ordinary identities, fields and bodies. Four actual default constructing consumers
(two witnesses, both compilers) had equal allocated-section size maps and EXACT raw
defined nm output against the assigned base artifacts. A generic uring benchmark that
never selected exchange would have been insufficient. Positive selected object and
observer-frame costs remain explicit; raw debug file identity and physical heap bytes
are different claims.

The simulator mirrors some ordinary ownership/delivery mechanics. Both files name
the pair and tests cover them jointly. I would consider extracting neutral mechanics
only with a measured ordinary consumer comparison; doing so now would add another
inactive-cost experiment without solving the remaining production-root requirement.

The NOP-saturation case proves bounded retries under real slot pressure and terminal
progress after EXPLICIT notify_recovery. It does not prove automatic CQE-to-source
publication. The next composition unit must distinguish source release, allocator
recovery and native operation-slot/SQE availability, wiring actual availability events
without idle source polling. Keeping that gap under the owning open row is necessary.

Selected make_selected protects newly allocated objects before owner-vector growth.
Ordinary io_backend::make still performs raw new followed by unguarded registration;
owner-vector allocation failure can lose that object. This is a separate simulation
allocation/ownership upkeep recommendation, not repaired or silently accepted by this
selected-path unit.

## Scripts and tools

Existing footprint.py comparisons plus retained raw ELFs/config/commands were enough;
the lead independently checked all allocated-section maps and raw symbols. Do not
replace that with another capture framework. An optional full allocated-map check in
footprint.py could take the same BASE/CURRENT ELF pair and print section counts,
size-map equality and raw-symbol equality, replacing the repeated inline comparison.
The useful repeatable input is the exact
base, target, preset and selected/default policy, not only a target's name.

frames.py listed no GCC simulated observer frames because its name handling omitted
those types. The existing DWARF tool recovered four exact names/offsets and 0xa8 sizes;
the report retains that evidence. Recommend a diagnostic in frames.py list for detected
but unclassified coroutine frame names so an empty filtered result cannot suggest
there were no frames. This is a tool recommendation, not implemented here.

Gate planning should expose the component-all and standalone dependency expansion
before execution, with per-stage direct timing. Extend the canonical gate timing work
already tracked in plan/tools.md rather than adding another runner. The saved
--only branch selections and the existing --estimate/--indices modes were sufficient
for mutation scope; no new selection tool is needed.

## Instructions

The instruction "Before implementing a hidden asynchronous operation, define its
terminal/error transitions" was correct; my table was too coarse. Add scheduler
admission and read-admission reservation to that existing guidance rather than a new
blanket asynchronous API policy.

"Every behaviour you add or fix has a named test that fails without it" remains useful,
but applying a primitive mutation to an indefinitely re-registering observer requires
a bounded oracle. Here the attempted duplicate was compiled/baseline-clean but INVALID,
not a kill. Existing async116 was then rerun current and killed. Historical old entries,
current kills and whole-binary closure are separate facts; the lead's bounded retention
decision avoided a speculative45-minute old sweep without changing those labels.

The exact-primary-PID/owning-exec handoff rule worked. Observer completion was never
treated as the job's exit; the same author collected actual exits and read full logs.
No new permission flow, broad audit or cleanup exception is recommended.

## Recommendations

- Agent/rule: refine the existing hidden-operation table guidance with scheduling
  admission, continuation retention and outstanding-read reservation.
- Tests/rule: retain independent observations before cleanup; distinguish terminal
  readiness from inline coroutine resumption and account native registration storage.
- Tool: extend the existing gate timing/dependency-expansion backlog with these actual
  285-build-step/standalone observations; do not create a parallel runner.
- Tool: make frames.py report unclassified coroutine DWARF names instead of silently
  omitting them from a filtered result.
- Code/plan: wire actual native-capacity availability publication in the next open M5
  root-binding unit without source polling; do not claim it from the explicit NOP test.
- Code/upkeep: repair ordinary backend.make owner-vector failure ownership separately,
  with its own fault oracle and ordinary consumer cost proof.

These are recommendations for the lead to file once in canonical homes. This review
does not implement them or rerun runtime validation. No jobs are running.

## Lead filing

2026-12-21: refined the existing worker transition-table instruction and test rules
for admission, terminal readiness/resumption and native storage accounting. Existing
independent lifetime observations, bounded-mutant and no-unwind panic rules already
cover the other oracle lessons; no duplicate rules added. Extended the canonical
footprint capture, standalone expansion and aggregate gate-timing requests with the
actual observations, and filed the unclassified-DWARF diagnostic in plan/tools.md.
Filed ordinary backend.make ownership failure in plan/upkeep.md with its separate
fault/cost proof requirement. Native capacity publication already has an open M5
phase11b child and is the next worker unit; production HTTP roots remain open.
Paired sim mechanics already identify each other and have joint coverage, so no
speculative neutral extraction was added. No runtime or milestone claim changed.
