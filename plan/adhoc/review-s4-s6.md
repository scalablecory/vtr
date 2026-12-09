# review-s4-s6: Code and session review

- Status: active
- Started: 2026-12-09, from b47ba9c
- Worktree: ~/.worktrees/vtr/review-s4-s6

## Request
The owner, 2026-12-09 (`~/Documents/next-review.md`, run as a goal): in a new worktree,
review the code systematically:
- robustness, try-hard optimizations, platform flexibility;
- whether the floating-point library uses fused multiply-add appropriately;
- consistent patterns and organization for the number of libraries;
- large files, and navigability by agents;
- integration tests and cheater tests;
- the planning documents;
- whether the NTP client can query several servers concurrently and converge like chrony.

Then review sessions S4, S5 and S6 for:
- rework, bugs found later, unfinished work, revisits;
- ad-hoc scripts that could be deterministic tools;
- inconsistency with the process.

Root-cause each finding to the plan, the skills, the rules, the prompts or the thinking.
Then:
- write a review file with all findings and recommendations;
- make the recommended skill, rule and script changes;
- move finished things out of the plan and clean it up;
- integrate the findings into the plan;
- have a sub-agent check that nothing was lost.

Commit after each step. The owner stepped away: "make decisions and complete the review
without me".

## Scope
The request includes plan edits: moving finished phases out of the index, and adding the
findings to phase 8 and phase 13. Those edits are the owner's instruction, not a branch
proposal, so this branch changes `PLAN.md` and the phase files, unlike other ad-hoc
branches.

## Work items
- [x] Review file: `plan/reviews/2026-12-09-s4-s6.md` (all findings, root causes,
      recommendations).
- [ ] Skills, rules and scripts (S-1 to S-10, R-1 to R-5 of the review).
- [ ] Plan cleanup: finished phases to `plan/done/`, the history out of `PLAN.md`.
- [ ] Plan integration: the findings in phase 8 and phase 13.
- [ ] Sub-agent review of the changes, findings addressed.

## Decisions
None numbered. `-ffp-contract=off` project-wide (review R-5) is a build flag, not a
policy with alternatives worth a record. The explicit-FMA work that would revisit it is
in the plan.

## Changes to shared rules
Listed in the review's "Recommendations"; each lands with its commit.

## Open questions
None (the owner delegated decisions for this session).

## Log
- 2026-12-09: worktree created; sessions reduced with `tools/sessions/digest.py` and read
  in full; code reviewed; review file written.
