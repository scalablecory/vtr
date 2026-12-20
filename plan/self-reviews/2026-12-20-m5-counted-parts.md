# M5 counted lease parts self-review

## Header

Date: 2026-12-20. Task: phase11b prototype, parts counting in buffer_pool and
lease splitting, compared with basic_slice and std::shared_ptr. Branch:
codex/m5-parts. Experiment report: plan/adhoc/m5-parts-results.md, completed at
f9c6598c03c5be9260365fa67ed69b71408b06ae.

This is the lead's explicit off-main review handoff, not a source merge. Main
c461b67f was already an ancestor; the lead's merge-main operation reported already
up to date, with no merge commit, conflicts or runtime fixes. The lead reviewed
the final diff, report, workloads, four new logs and artifact hashes. Functional
evidence was accepted as experiment evidence; strict cost and universal-support
failures were not waived. Source remains off main. Neither decision adoption nor
M5 completion follows. This commit contains only this retrospective.

## Process

The early caller and two-width inventory paid for itself. There were18 constructor
sites including borrow,17 outside lease.hpp, and six detached-retention paths.
Testing an extra lower-bound field on32-bit exposed lease growth24 to28 bytes.
Descriptor candidates would instead have added per-buffer metadata. The small
zero-capacity model established a better boundary: no-capacity results own no
storage, while active-empty regions with headroom/tailroom remain owned. Existing
geometry could then recover source roots without weakening ordinary release checks.
I would keep this model-first sequence and exact pointer-width layout proofs.

I would broaden that first inventory from constructor/raw representation to every
observable ownership contract. I initially treated writable partition capacity as
the capacity to record when sharing a part. The source actually remains retained,
and backing_capacity promises that full retained cost. This was discovered after
the first measurements and original mutation selection. Reading the getter's
promise and callers beside split design would have made the source-affinity query
part of the first small proof, before broad migration and expensive validation.

Given the final deliverable, the better sequence is: inventory constructors, raw
retention and backing-cost consumers; prove root/partition/query semantics on both
widths; measure selected and truly ordinary consumers; freeze one correct candidate;
then add targeted oracles and complete affected validation. A failed cost criterion
is a useful prototype result, not a reason to keep optimizing within this unit.

## Inefficiency

The late backing query required re-proving current core72 with fresh baselines,
then another frozen artifact set and quiet batch. The rerun was bounded398.837s,
not the tool's rough58-minute estimate, and retained97 unaffected proofs instead
of blindly repeating135. Earlier original135 had a rough2.3-hour estimate; actual
individual batches included uring112.795s, arena195.695s and pools222.906s.
Those are separate batch timings, not a synthetic joined execution time.

I used checked main for AArch64 and some static-selection footprints despite the
runtime71d4405d baseline being available. Main and the prototype differed by earlier
native HTTP/TLS work. Those mixed observations could not attribute the whole delta
to parts and had to be retained as historical observations, then superseded by
same-runtime comparisons. Verifying the actual source difference first would have
avoided them. The parent clarification was not a new runtime change.

Small inventory errors also cost coordination: basename-only mutation output led
me to invoke netstack272–273 instead of web272–273 (CLI exit2 before any build),
and I said73 retained entries where explicit manifests required97. A comma-separated
preset argument was rejected at configure; the three single-preset runs then passed.
Neither CLI rejection was a runtime failure. I should have carried full relative
spec paths and used the exact single-preset argv already inspected by --plan.

Repeated progress-log and process reads, including early tail snapshots, were poor
substitutes for a durable stage summary. Complete logs were eventually read and
actual terminal handles collected. Such snapshots should never become proof.

## Rework

- The first raw layout duplicated release_fn and operations pointers. The lead
  caught the unnecessary unselected field growth. Keeping operations once, with
  callback extraction for one-way consumers and full operations for reconstructors,
  preserved raw32/16 and the existing generic allocator records. The initial six-path
  inventory should have included a field-by-field retained-record table immediately.
- Universal ownership tables retained split callbacks in ordinary images, including
  +464 rodata/+128 data. Explicit source selection removed those callbacks but left
  real positive costs and a universal-support gap. Neither checkpoint was silently
  accepted. The final same-runtime physical listings also exposed relocation and
  unwind costs that a four-group headline alone would obscure.
- The backing query reused the existing retain slot with an unambiguous optional
  output. It preserved two table entries, object layouts and255 behavior. The lead
  requested usable500/stride512 coverage because all512-byte examples could miss
  returning padded stride. It also requested getters in the existing selected NoOS
  block: split/release boots alone would not execute query mode. Those additions
  closed real proof distinctions without adding another suite or changing assertions.
- BCM mutants47/50 first failed compilation through unused variables. Repairing the
  substitutions exposed an actual survivor: a one-block peripheral case made off0
  increment faults inert. A separate24-byte/three8-byte-block FIFO case checked both
  directions and payloads. Rerunning only50 and adding source counterpart52 closed
  the gap while retaining the five already-valid original kills. Production limits
  and assertions were not changed to make a mutant pass.
- A baseline ELF copy attempted after footprint.py finished lost the race to its
  automatic cleanup. The complete section listing survived; subsequent captures
  wrapped the existing tool to retain both ELF inputs, hashes and physical sections
  before cleanup. Capture should have been arranged before the first comparison.

There were no lead runtime fixes after the final report. The final169 unique result
joins current core72 and retained outside97, not169 executions from one source run.
Initial invalid compiles and the repaired survivor remain visible in the report.

## The work product

The prototype answers the bounded experiment, but is not an adoption candidate on
the stated criteria. Lease/raw/control sizes and one source byte are preserved,
ordinary invalid-release checks remain strict, and backing queries retain the full
usable-source meaning without extra refs. Static opt-in still prevents universal
splitting, and external constructor/raw users face an API migration.

Costs remain failures: ordinary images add data/relocations, AArch64 adds code,
object ownership adds four instructions, and the unchanged ordinary local-slice
pair rises93.1 to150.1 instructions after the query correction. The16-owner local
batch separately falls619.1 to602.1; sharing paths must not be generalized together.
No code-generation cause was guessed. More optimization would expand this unit
instead of improving the honesty of its result. Later verdict work should choose
the contract before investing in another representation.

The source-owned query is more subtle than a retain-only slot. Keeping its command
distinction and no-side-effect tests explicit is necessary if it survives review.
The13-case pool file is bounded but now contains geometry, lifetime and query
groups; future growth should split by those behaviors rather than add another large
combined fixture. No restructuring was needed merely to close this experiment.

## Scripts and tools

Extend the existing plan/tools.md requests rather than create parallel tools:

- The retained per-entry mutation provenance request should include full relative
  spec paths in --indices and summaries, source/oracle hashes, unique-entry versus
  repeat counts, and joined-manifest arithmetic. Input is the selected manifests
  and prior retained results; output should distinguish current72, retained97 and
  unique169, including invalid attempts and expected survivors.
- The durable check.py gate stage/aggregate request should retain owning agent,
  tool handle, PID, input revision, start/end times, exit and actual elapsed. Root
  could not poll agent-local14845 although PID1486427 remained live. It monitored
  the freeze, then resumed this owner to collect exit0; the valid gate was not
  restarted. Only the log birth-to-final-write1572.777s remained for whole-run
  duration, explicitly not an independently retained process elapsed value.
- Promote the existing measured --estimate request with this unit's cache-aware
  observations. TAP namespace command oracles were classified as six "image"
  oracles; that label did not mean six QEMU boots. Use actual preset/oracle costs
  and distinguish planned rebuild counts from completed targets. Merge-worker
  already requests actual elapsed/rebuilt-target provenance; another rule is not
  needed for that obligation.
- Extend footprint.py's existing diff path with optional retained inputs, hashes,
  compile provenance and every physical section before temporary cleanup. Its
  existing four grouped sections and folded symbols remain useful concise output;
  the scratch capture wrapper should not become a competing footprint command.
- Clarify lock/collect output as maximum admission load, and show admission,
  sampled range and release load separately. The corrected batch admitted at
  0.33/0.53/0.62/0.85; wall samples reached1.02/1.18 and ended1.09/1.13. All four
  commands exited0 in3m20 from GO, but that is not continuous-under1 evidence or
  a timing speed claim. Instruction results and wall limitations remain separate.

## Instructions

The worker rule says, "Before changing what an interface returns or throws, list
every caller outside the component." This was sound guidance that I applied too
narrowly to constructors and detached records. A partitioning change also needs the
getter/cost consumers and source-retention promises inventoried before the model.

The measure skill says the lock "waits for the 1-minute load below --max-load".
That describes admission, but neither that phrase nor my initial intent wording
made the continuous-load distinction explicit enough. The actual tool did not
promise a continuous bound. The final report preserves the samples above1 and
makes no timing claim; a clarifying output/skill sentence would prevent overclaiming.

The self-review instructions say, "The lead merges your branch, then resumes you
with merge notes." This source was deliberately not adopted. The explicit lead
review/main-up-to-date handoff authorizes this review; inventing a source merge
would misstate its status. Document an equivalent off-main experiment handoff so
the review remains possible without implying acceptance.

Most rework came from my missing contract/baseline checks, not missing permission
or a need for more rules. The single worker/warm tree constraints preserved useful
caches; read-only progress monitoring and owner resumption preserved the live gate.

## Recommendations

- [agent/rule] Inventory retained-cost getters and source affinity alongside raw
  fields before introducing independently writable ownership partitions.
- [script] Extend/promote the canonical mutation provenance, durable gate results
  and measured --estimate requests already in plan/tools.md; add no parallel tools.
- [script] Retain footprint inputs and complete physical section/hash evidence
  before automatic cleanup in the existing footprint diff operation.
- [skill] Label measurement admission versus sampled/release load; preserve noisy
  rows as observations without turning them into speed or strict-cost claims.
- [agent] Recognize an explicit reviewed off-main handoff as a self-review trigger,
  with source adoption and merge status recorded separately.
- [code] Let the later prototype verdict resolve universal support, API migration
  and measured strict-cost failures before further representation optimization.

These are observations for lead filing, not changes implemented by this review.
