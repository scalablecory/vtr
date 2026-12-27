# Author self-review: selected native capacity progress

- Date: 2026-12-21
- Author: Codex, implementation worker
- Task: automatic selected native operation-slot/SQE recovery without source polling
- Plan: [phase11b capacity sub-item](../done/phase-11b-io-model.md),
  [current proof and costs](../adhoc/m5-native-capacity-cost.md)
- Branch: codex/m5-native-capacity
- Final worker source/proof: 19211882445b00560649060c5d7b47d10bf51d0d
- Source adoption/reviewed main: a855c77c8473172f593718b3a8bee4d4520daeda
- Lead notes: merged without conflicts or lead source fixes. Main deps actual0,
  direct105.76s; origin/main push actual0. Checked main was fast-forwarded into this
  tree before this review. No runtime edits, builds or mutations were made for review.
  This is an author retrospective, not an independent adversarial review.

## Process

The initial supported-state table correctly separated source buffers, native operation
slots and SQEs. Looking at op_table release semantics mattered: a completed slot can
be returned after the corresponding CQE was already observed. A CQE-triggered source
notification alone would miss that transition. Making the selected binding the real
blocking source gave poll and idle entry a usable capacity observation without adding
ordinary ring fields or recurring source acquisition.

I would inventory every public producer of a waiter before writing the callback cast.
The initial proposal treated buffer_waiter as exchange-private even though native()
exposes the ordinary buffer ring, whose public API accepts custom waiters. Lead review
found this before closeout. Checking retry identity before the cast and relinking
unknown waiters with ring context was the small correct boundary; the added custom
waiter publication control proves it without changing ordinary state.

The bounded unit stayed separate from initial read admission failures and production
HTTP/application source-root migration. Actual executor pressure and idle-entry tests
were necessary in addition to simply passing the binding to an existing shared suite.

## Inefficiency

The first eight-entry mutation selection took84.84s: eight compiled, five clean
baseline oracles, seven killed and one survived, no invalid entries. Poll mutation65
used an executor oracle whose wait path supplied the missing recovery. Rebinding only
65 to the manual-poll pressure case killed it in55.93s. That case continued across
its modes after each bounded child failure; it was valid but slower than a fail-fast
oracle would have been. No seven-entry replay was needed.

The full uring gate took183.25s, including deps108.2s and tidy17 translation units9.2s.
The lead explicitly consolidated the required deps/release checks into this gate,
avoiding an identical preliminary run. Standalone correctly skipped unchanged CMake
packaging; forcing it would not have tested a packaging change. These timings belong
with the existing gate-cost observations, not a new benchmarking project.

I again batched some reads too broadly and produced truncated output. This repeats the
previous source unit's lesson; it does not warrant another rule or tool proposal.

## Rework

The expanded close fixture initially expected a closed result value. The accepted
stream API throws state_conflict(closed); four close modes failed. The fixture now
asserts the exception separately from canceled values. Reading await_resume's failure
mapping before writing the scenario would have prevented that build cycle.

The initial capacity callback's unchecked cast was repaired after the lead's public
custom-waiter finding. The source-observer bounded-loop mutant also needed its filter
updated when the pressure case was renamed; check-spec caught that immediately.

Lead concern about mutation67 being unbounded was based on the earlier2391d352 test
snapshot. Before launch I had already added alarm(5) and alarm(0) around the custom
waiter case. The actual run had no invalid proof, and no rerun of67 was necessary.
Reporting the exact live source state resolved this without editing under a live job.

Headline footprint comparisons were insufficient to describe all inactive allocated
cost. Final full maps found Clang HTTP .eh_frame16156 to16152 bytes while text,
rodata, data, bss and defined symbol bytes stayed unchanged. Moving the selected
helper after original definitions reduced local exception-label renumbering but did
not eliminate it: two zero-size renames remain, four diff rows,410 names both sides.
The lead accepted no positive allocated-cost delta, explicitly not literal map/raw
symbol equality, and independently verified decoded unwind coverage and semantics.
No further placement loop was justified. Raw tool exit1 and paired artifacts remain.

## The work product

The selected wrapper reuses the ordinary native ownership and NOP completion engine.
Capacity callbacks submit work but never resume continuations inline; active reads
need published buffers while canceled/closed waits do not. A bounded snapshot and
per-attempt capacity checks preserve idle behavior and multiple-waiter progress.
The wrapper adds no state or coroutine frame beyond the selected binding's existing
source observer. Ordinary concrete identities and fields remain.

The largest test now holds several related pressure modes. A future test maintenance
edit could extract the pressure fixture and fail fast after the first child failure;
there is no need to restructure correct source merely for this review. Production
HTTP/application bindings remain the next unit, not an outcome claimed here.

## Scripts and tools

I repeatedly compared footprint output, readelf allocated maps and raw defined nm
output for four paired ELFs. The footprint tool's headline summary and symbol mode
do not by themselves establish equality of every allocated section. The small raw
capture stayed under the retained artifact directory and did not become a tool.
An extension to the existing footprint diff command could print all allocated-section
size deltas alongside zero-size local-symbol differences, with distinct exit status
semantics. That would have exposed the unwind difference at the first comparison.

Job ownership used the existing exact-PID/session/raw-log/direct-stopwatch procedure.
Observer completion was never substituted for the author's actual exit collection.
The source stayed frozen during builds, mutations and the gate. No new job wrapper
or session-store access was required.

## Instructions

The tests rule says, "Trace the path the test's input takes to the mutated line" and
"a test that an earlier check rejects passes for the wrong reason." Mutation65 was
the analogous alternate-path mistake: wait repaired disabled poll. This is an example
for that existing guidance, not a reason for a new mutation workflow or approval gate.

The worker rule says a changed header's closing selection is "--since main" for
library/runtime specs. The lead's explicit bounded scope avoided replaying unrelated
historical entries merely because they share a header or test binary. Seven new
entries plus the genuinely affected renamed oracle supplied the current proof.
Keep the brief's exact override and rationale visible rather than inventing an
automatic broad replay obligation or silently weakening proof coverage.

## Recommendations

- **Rule/tests:** add the poll/wait alternate-recovery example to existing oracle-path
  guidance; do not duplicate the existing bounded-failure or preset requirements.
- **Script/footprint:** extend existing diff diagnostics to include every allocated
  section and distinguish zero-size local-label changes from allocated-byte changes.
- **Agent/code review:** when an opaque callback casts an intrusive public node,
  inspect public insertion APIs and prove unknown-node behavior before casting.

No recommendations are implemented in this review. Artifacts and the worktree are
retained; no jobs remain and the worker has not pushed.

## Lead filing

2026-12-21: extended the existing oracle-path guidance with alternate recovery,
and the code rule with implementation identification before narrowing public
intrusive nodes. Extended the canonical footprint capture/diff request with all
allocated sections, zero-sized labels and literal-equality versus no-growth claims;
recorded183.25s in the existing aggregate gate-timing request. Existing bounded
oracle, saved-preset and current/historical evidence rules already cover the other
lessons, so no duplicate workflow or broad replay rule was added. A fail-fast
pressure fixture is a future maintenance improvement, not an incomplete proof:
the actual targeted reproof was bounded and valid at55.93s. The Clang unwind
decrease and local-label renames retain their explicit report disposition.
Production HTTP/application source-root migration remains the next M5 unit.
