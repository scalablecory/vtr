# M5 adapter lifecycle repair: worker self-review

Date: 2026-12-20. Task: phase 11b current-main PRV-01/04 adapter lifecycle repair.
Branch: `codex/m5-adapter-fixes`. Implementation/report tip: `88123533`.
Main merge: `c8ab189e8aa1be9c4212ef9a8c0037b5199928b6`.
The lead merged without conflicts or runtime fixes. Postmerge deps passed in 109s and
origin/main push passed. I fast-forwarded this tree to that checked merge before writing.
No off-main prototype source was adopted; its conditional repair gap remains open.

## Process

I would start with a compact ownership/error transition table before writing the first
shutdown implementation. The lead correctly required ownership of both the native
awaiter and S, including externally issued operations. Merely moving the hidden write
into a detached frame would leave the native handle vulnerable after presentation
destruction. Stable allocated state was the complete design; its selected cost needed
measurement rather than an unsupported zero-overhead promise.

The local pending-read guard was a useful independent first unit. Its ordinary baseline
failed before the one-line repair. The shutdown unit then needed explicit rows for
known failure before issue, failure during an existing operation, concurrent observation,
native error/EOF precedence, close before resume and final-reference release. Defining
all those rows first would have avoided several source/test iterations.

## Inefficiency

Early combined reads printed truncated output. That bought less certainty than bounded
individual reads and forced later targeted rereads. I also guessed a benchmark smoke
name despite having just searched its CMake declaration; two planner invocations failed
before any build. The actual target is `http_uring_bench`, not the source basename.

The first 15-entry mutation run did not have an external stopwatch. Its elapsed time remains
unrecorded; file timestamps and observer wait duration cannot replace it. Subsequent
runs used `/usr/bin/time -p`: 19 entries took 117.31s, allocation 3 entries took 13.33s
and refresher 10 entries took 58.53s. Estimator outputs of 16/3/9 minutes were planning
estimates, not actuals. The complete gate took 157.34s; its 109s deps stage dominated.
The required preflight and
complete gate repeated deps, an explicit tooling/workflow cost rather than cold C++ work.
Five locally absent link-probe targets scheduled 656 steps but finished in 0.3-0.5s each;
the observed compiler-cache reuse must not be described as 656 cold compilations.

Late historical-preset investigation became an unnecessary final-commit hold. I should
have reported the metadata limitation to the lead and continued the authorized handoff,
without implying that an immutable, unchanged historical proof needed replay.

## Rework

The first external-operation mutant survived because `queue_stream` is only a borrowed
handle to separately owned fixture state. A later successful call did not independently
prove S itself remained alive. The final oracle counts actual native handle destruction,
checks before any subsequent operation, exits normally on premature destruction to avoid
cleanup masking, then checks survival through one awaiter's destruction and release after
the last. The refreshed mutant was killed. The second-reader oracle had the same masking
problem: an unguarded second pending read could panic during cleanup. A normal child exit
immediately after an incorrectly returned second read isolates that admission guard.

The first cached-error implementation let several new awaiters skip native issue while
sharing one error. Another observer could clear it and leave false success. Claiming the
known error into one completed awaiter before skipping native issue fixed that ordering.
Lead draft review also caught postclose writes observing the cached shutdown error before
closed, and hidden shutdown's closed failure overwriting already-terminal native results.
The final ordinary controls and four additional mutants cover those outcomes. Native EOF
is delivered first, leaving the cached shutdown failure for later observation.

Tidy rejected reading the counted fixture's fields after moving its base via the whole
object. Explicitly copying the trivial borrowed base handle while transferring the owning
counter pointer preserves the intended semantics and avoids the misleading move. Nearby
comments also promised frame-allocation throws despite the actual frame allocator's panic
policy; these were corrected without changing allocator behavior.

The host 32-bit probe lacked libstdc++32 configuration headers. An initial cross syntax
capture then omitted the actual constrained-profile definitions and hit the 64-bit chunk-heap
assertion. Reusing the checked Cortex-M33 CPU/page chunk definitions produced the valid
32-bit capture. Neither failed setup was a library runtime defect.

## The work product

The stable state, ref ownership order and detached completion hook are appropriate for
the supported generic delayed-completion contract. The isolated global-new test executable
proves refusal and exact allocation/free counts without affecting the main test binary.
The selected bridge now explicitly pays one state allocation and two shutdown frames;
unselected HTTP ELFs remain byte-identical. No further refactor is justified in this unit.

The mixed mutation ledger must remain precise. Current GCC adapter coverage is 29 unique
entries: 27 kills and two existing expected survivors. The unchanged 74 retain the accepted
historical 87-run compile/verdict evidence. Its self-review does not retain effective
preset, argv or raw log; a historical GCC default does not prove absence of an override.
The lead verified all 50 consumed project inputs and all 74 entry objects directly equal
historical `e8c7d0de` as well as checked base 19d. This establishes source/entry continuity,
not new historical compiler metadata. The aggregate 103 ledger is explicitly mixed
historical/current: 100 kills/3 expected; it is not 103 fresh GCC proofs.

Unobserved exception storage also needs exact accounting: close prevents shared-cache
observation, but the exception remains stored until final state-reference release. The
final public comment and report state that distinction. After this comment-only change,
GCC/Clang syntax probes and formatting/source checks passed and selected cost captures
were rebuilt; no redundant runtime or gate replay was needed.

## Scripts and tools

Repeated manual composition of mutation selections and overlap accounting could become
`mutate.py --ledger`: input spec, source revision and completed run logs; output unique
entries, compiler/preset provenance, clean baselines, kills/expected survivors/invalids,
overlap and explicit missing metadata. It would distinguish 32 executions from 29 unique
entries and expose historical preset uncertainty before the final report.

The existing named `check.py test --plan` was effective when used with actual metadata.
A future `check.py build --plan TARGET` would let build-only callers and link probes be
planned directly, without choosing a related ctest name solely to inspect build scope.
It should retain explicit targets and refuse unlabelled fallback, not estimate the tree.

The ad-hoc retained-closure capture compared 74 spec objects and 50 Ninja-consumed project
inputs with the checked base and recorded filtered source paths and compile commands.
A deterministic ledger/closure tool should include the historical proof revision and
available execution metadata as separate fields; source equality cannot fill missing argv.

## Instructions

The brief's statement that "an unselected consumer" must cost zero was useful, while
the lead's clarification that selected correctness overhead may be positive prevented a
fake zero-cost design. The native handle, external awaiters and hidden shutdown must be
costed together rather than treating only the hidden operation as the resource.

The worker rule "Run tools/plan.py write as the last step before any commit touching a
phase file" is qualified here by the lead-owned generated-file handoff. That process
worked: I stopped jobs, staged the concrete phase/report changes, the lead regenerated
and checked PLAN, then I committed. No permission from the user was needed.

The existing instruction "A mutation entry is a claim until mutate.py shows it killed"
needs the expected-survivor and retained-proof qualifications already used by the tools.
An execution ledger should distinguish a fresh kill, a justified existing expected
survivor and accepted immutable historical evidence, without inventing compiler metadata
or forcing a broad replay when changed-path coverage is complete.

## Recommendations

- [agent] Define the terminal/error transition table before implementing hidden native
  operations; include handle lifetime and external awaiters, not only the internal frame.
- [tests] Resource lifetime oracles should independently inspect destruction before any
  later operation, with normal child exit preventing unrelated cleanup guards from masking
  a missing check.
- [tool] Add explicit build planning and mutation execution/closure ledgers with missing
  metadata recorded separately from source equality and accepted proof status.
- [brief] Copy the exact freestanding profile definitions into syntax/layout capture plans;
  do not infer ABI support from a host-m32 command or incomplete target flags.
- [process] Record provenance limitations early and let the lead decide retained-evidence
  acceptance while independent authorized work continues. Do not manufacture a replay hold.

These are recommendations only. No rule, tool, runtime or additional plan scope was changed
in this self-review. Artifacts and the worktree remain preserved.
