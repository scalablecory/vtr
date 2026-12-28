# Tidy result reporting self-review

Date: 2026-12-19. Author: the worker for `codex/m5-tidy-result`.
Plan item: [phase 12g, M5 validation](../done/phase-12g-showcase.md#m5-validation),
"Repair the outer tier's runtime and MCU tidy failures (2026-12-18)".
Implementation: `05998e07`; reviewed merge: `e35d8e07`, with generated PLAN refresh
`d888538b`. Main was merged before this review. The lead reported no conflicts or
implementation corrections. Postmerge deps passed in 135 seconds and the three
result fixtures passed on main.

The actual complete Tidy stage remains pending while the lead's KVM build owns
preset metadata. This review does not establish a complete stage, outer or M5 pass.

## Process

The failure was at an adapter boundary: `pool_run` returns counts in a tuple,
whereas `.note` belongs to `Result`. Existing profile and cache fixtures exercised
dry runs, early failures and metadata selection, but never reached a nonempty
analysis pool result. Their passing mutations could not prove this boundary.
Reading both `pool_run` and the actual outer caller's `as_result` first made the
repair small: convert the pool tuple with its log, add the compiler contract note,
and return the Result the outer caller already accepts.

Acceptance preceded edits: success, failed analysis, deadline work left and the
subsequent unchanged run must preserve states and counts. The new fixture calls
`as_result(stage_tidy(...))`, rather than inspecting an intermediate object.
I would retain this boundary-first approach for other stage adapters.

## Inefficiency

The initial combined instruction read was truncated. Narrow section reads would
have avoided lost context; existing instructions already require them.
Worker checks ran between 09:28:03 and 09:30:12 UTC. The 24 fixtures took about
0.4 seconds. New mutations ran first, followed by all 27 entries; all were killed.
No tree build was necessary. Source and size checks passed; run.py remains 995
lines. Python lint found 23 preexisting overlength lines in run.py and none in
the test file. Those unrelated lines were left unchanged.

## Rework

I incorrectly assumed `python3 tools/ci/run.py --help` was a safe invocation check.
Its argument parser instead selects the default outer tier for leading options.
I interrupted it with Ctrl-C; the traceback ended at `stage_format` waiting in
`pool_run`, exit 130. It had not reached builds. Subsequent status showed only the
five intended tracked files, and no remaining task processes. This touched only
my worktree's generated state, never main's caches. I should have read `main`'s
argument parsing before invoking an unsupported flag.

`plan.py write` regenerated PLAN counts after adding the focused completed item.
The brief prohibited PLAN edits, so I restored only that generated diff and
reported the need for lead regeneration; the lead performed it after merge.
There were no lead code fixes to redo.

## The work product

The real thread pool, count conversion, log/excerpt reading and disk ledger are
used by `TidyResults`. Source discovery, metadata selection, regeneration and
compiler execution are controlled fixture I/O. Two tiny sources provide one
success plus one failure or unfinished result; a successful run followed by a
second run proves persisted ledger reuse and the clean compiler-contract note.
Failure checks assert the failed key, diagnostic text, log path and successful
entry only. The deadline fixture returns `(None, '')` from fake execution: it
proves the pool's timed-out-result reporting boundary, not subprocess timeout
enforcement or scheduler exhaustion before submission.

The exact restored-crash mutant replaces
`result = as_result((pool_run(units, work, dl, ledger, log), log))` with
`result = pool_run(units, work, dl, ledger, log)`; it is killed when `.note` is
accessed. Separate killed mutants return `(Result, log)` and omit the contract
note. The outer conversion assertions catch both. No new result protocol or
cache ownership policy was introduced; using the existing adapter is sufficient.

## Scripts and tools

The existing unittest, mutation, source/size and docs checks were sufficient;
no repeated ad-hoc operation warrants a new script. Mutation restoration was
confirmed by the final production diff and another 24-test run. A read-only diff
during mutation execution briefly showed an active mutant; final evidence must
always follow the mutation process's completion.

The new tests expose existing unclosed readers at `tools/ci/run.py:183` in
`Ledger` and `:228` in `excerpt`. They emit ResourceWarnings without changing
test outcomes. They belong with the already recorded file-lifetime upkeep item,
not this reporting fix.

## Instructions

The worker instruction "Run tools/plan.py write as the last step before any commit
touching a phase file" conflicts operationally with this brief's "No PLAN.md"
edits. The lead's explicit regeneration responsibility resolved it; future briefs
could state that exception directly. The broad initial reads and unsupported
flag were execution mistakes, not missing repository instructions.

## Recommendations

- [code] Extend the existing upkeep file-lifetime item to include run.py's Ledger
  and excerpt readers, retaining tests for log and persisted-ledger behavior.
- [script] Consider rejecting unsupported run.py options or supporting `--help`
  before selecting a default tier; prove that help starts no stages.
- [agent] When stage metadata tests pass, include a nonempty result through its
  real caller before claiming the stage adapter works.
- [prompt] When excluding PLAN changes, explicitly delegate generated refresh to
  the lead after merge.

These recommendations are observations only; none is implemented by this review.
