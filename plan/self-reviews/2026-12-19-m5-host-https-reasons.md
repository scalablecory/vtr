# M5 host HTTPS reasons: intermediate self-review

## 1. Header

2026-12-19; phase 12g, "Diagnose intermittent host HTTPS handshake failures";
branch codex/m5-host-https-failures. Source merged as aee31508 without conflicts or
source fixes; lead evidence 02df375e. Merged-tree checks passed: four new tests after
a four-step build (9.5 s), showcase measurement/check (seven steps, 40.2 s,
unchanged), deps 103 s, and PLAN write/check. Main was pushed by the lead.
This closes only the second diagnostics cycle. All three causal cases remain open.

## 2. Process

The retained Clang transcript narrowed M1 to ClientHello sent with no incoming server
flight shown. One registered Clang run passed locally at a different load; it could not
establish a cause. Tracing the actual legacy listener and host handshake catch exposed
the missing server error code. The optional hook was a justified intermediate, rather
than evidence of a runtime correction. I should have settled its nonthrowing contract,
metadata cases and output carrier before the first footprint measurements.

## 3. Inefficiency

Moving the compile-time noexcept assertion after initial measurements required repeating
the four image comparisons. A foreign fixture include cost a failed 99-second dependency
stage; the focused dependency suite would have caught it in about 0.4 s. An ambiguous
mutation anchor then cost a partially invalid run before the corrected closing run.
Full component validation was substantial but useful: it covered the actual callers and
exposed the existing ASan week-duration gap. No unchanged gates were repeated afterward.

## 4. Rework

I initially reused credentials from another component's examples directory, contrary to
the dependency boundary. Replacing that include with M1's own test credentials and
compiled-chain/key helpers avoided widening a library API merely for this fixture.
The dependent provider/check includes also needed an explicit grouping so formatting
could not put the adaptation before its declarations.

The first mutation anchor matched both a requires-expression and the actual callback.
It needed the complete call and a line boundary. The new, untracked spec had not appeared
in the global spec check; staging it made the full check include it. Final validation
killed all fourteen entries. Lead review also correctly required full success-fixture
failure output instead of a 4000-character prefix; the final oracles retain the full log.

## 5. Work product

The fixture exercises the actual host accept/handshake/cleanup path. Its converted I/O
failure throws at await_resume after returning the lease; deadline cancellation returns
false. Peer/local alerts, shutdown racing an I/O error, release, ordering and the
eight-line bound are observed through the actual M1 failure-output function.

The positive oracle was essential: eight verified TLS clients must leave eight completed
handshakes, zero failures/slots and no error report. Without it, changing the failure
guard to report successful handshakes could have survived the negative-only fixtures.
That mutant is now killed. The hook remains optional and noexcept, and records no secrets
or packet bodies. It supplies observations, not a diagnosis of the intermittent failures.

## 6. Scripts and tools

Independent current-main comparisons proved +0 sections and identical symbols for
plaintext and ordinary HTTPS images on both architectures, plus ordinary HTTPS on Linux
GCC. Selected Linux costs were measured separately on GCC and Clang and remain open
measured-cost items; no budget was raised. Raw nm was needed for oversized template names
that did not demangle. Settle source contracts before collecting those artifacts.

A small CTest-log summary command would save manual extraction: input log paths and a
case name; output batch count/time, largest individual case, and that case's status/time.
The ASan batch's 140.8 s and m1_sim_week's 96.63 s are different facts. Existing logs
showed GCC 22.22 s and Clang 9.30 s; these are not isolated performance comparisons.
The lead found the canonical upkeep item, so a duplicate implementation task was avoided.

## 7. Instructions

The brief's "do not redefine success as diagnostics" remained the correct boundary.
Passing gates and warm integration runs did not close any original causal obligation.
The source/ownership rules were sufficient; my foreign include and short mutation anchor
were execution mistakes, not reasons to weaken those rules. The explicit no-jobs handoff
let the lead update phase evidence and PLAN after merging, without duplicate worker deps
for the final documentation-only record.

## 8. Recommendations and declines

- Agent: inventory owned fixture providers and declare direct dependencies first.
- Agent: include success/no-error behavior when adding failure observations; validate
  metadata values and origin through the real retention path.
- Tool: make explicit-spec checking clearly report whether an untracked requested spec
  was included, before any compilation.
- Tool: provide the bounded CTest summary described above, retaining input provenance.
- Process: query existing upkeep items before filing a measured duration followup.
- Scope: do not reduce simulation workload, raise timeouts, invent a regression claim,
  or expand this unit to repair the week test. Its existing upkeep item remains open.
- Scope: do not infer a shared TLS cause from EOF or passes. Preserve the worktree and
  obtain the next actual server reason before choosing a runtime correction.

Main was merged first. This review started no builds, tests, mutations, fixes or pushes.
The original scratch plan, active worktree and detached baseline remain preserved.

## Lead disposition (2026-12-19)

Filed fixture ownership, positive no-error oracles and real-carrier metadata checks in
the worker instructions. Added the canonical-item lookup to the merge procedure. Promoted
the existing retained test-log summary request with separate batch and individual timings.

Declined a new untracked-spec checker: `mutate.py --check-spec PATH` and
`--spec PATH --check` already validate explicitly named files independently of Git tracking
(`tools/mutate/cli.py`). The worker instructions now name those existing modes; a global
tracked-spec scan is not evidence that an untracked file was checked. No new tool was
implemented or claimed complete.

The scope recommendations reaffirm the existing task boundaries. The week-duration gap,
selected diagnostic costs and all three causal failures remain open; no deferral or budget
waiver was accepted. The original investigation worktrees remain preserved.
