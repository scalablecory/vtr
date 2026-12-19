# Upkeep after the lifetime and diagnostics batch

## Header

2026-12-19; plan/upkeep.md E3; branch codex/m5-upkeep-after-diagnostics.
Audit d1d6a947 merged as ccb932a7. Lead reports no conflicts or fixes, dependencies
passed in 94 s, and main was pushed. No source or behavior checks were added.

## Process

Reading the dependency-stage composition avoided repeating source, size, decision,
index and document scans. Metadata configure preceded compliance. Independent
reporting scans overlapped the fresh 96 s dependency run without library builds.
Next time, read smaller instruction ranges from the outset: the initial combined
read was truncated, requiring targeted rereading.

## Inefficiency

Several short polls bought no information while dependencies ran. One longer wait
after recording the independent results would be simpler. An assumed docs.md rule
path did not exist; the instruction inventory correctly identified plan.md.

## Rework

The first release-ratchet counting expression assumed a components key and printed
zeros. Inspecting the actual held arrays corrected it before recording. No audit
counts needed correction after merge, and the lead made no fixes.

## The work product

The table preserves comparable counts while the detail retains changed coverage
numerators. Dated outer-cache evidence stays distinct from later validation; known
CI integration defects and intermittent HTTPS failures remain open. Final recording
and commit verification ended at 19:21:19 UTC, after the recorded checking window
ended at 19:20:57 UTC. A future pass could record one final elapsed timestamp too.

## Scripts and tools

A small upkeep summary command could read the existing ratchet formats and report
their units explicitly: files, file/check pairs, held components and findings. It
would avoid ad-hoc shape assumptions without rerunning scanners. Existing tools
provided the required audit evidence; no optional scanner approximation was needed.

## Instructions

The skill says to record an end timestamp while the audit record itself still needs
editing and verification. Explicitly distinguishing the checking window from final
recording worked, but a total elapsed field would make the budget easier to assess.
The brief's supplied outer snapshot and explicit retained-worktree ownership were
sufficient; no instruction change or permission request blocked the audit.

## Recommendations

- Script: consider the compact ratchet-summary command when repeated audit cost
  justifies it; preserve the existing scanner results as the authority.
- Skill: clarify whether the recorded budget ends after scan transcription or after
  final commit verification, and retain both timestamps when they differ.
- Agent: inspect JSON shapes before deriving counts, use bounded reads and reduce
  uninformative short polls.

This self-review is text only. No builds, runtime tests, mutations or behavior fixes
were performed; no push or worktree removal was attempted.

## Lead disposition

The existing read-only count-report request in plan/tools.md was promoted with
this repeated evidence. The upkeep skill now asks for both checking and final
verification timestamps and inspection of JSON shapes before counting. Additional
general bounded-read and polling rules were declined: CLAUDE.md and the worker
instructions already cover them. No new summary implementation is needed to close
this audit; its scanner outputs remain the evidence.
