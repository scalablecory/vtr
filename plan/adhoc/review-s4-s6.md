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
- [x] Skills, rules and scripts (S-1 to S-10, R-1 to R-5 of the review). Verified:
      both hooks' self-tests and a conflict-marker repro; `ci.sh build-test linux-gcc`
      (227 tests; the first run failed 42 footprint gates on `uefi` and `x86_64`, two
      more unclassified namespaces, now classified); `check.py gate wide` end to end;
      `mutate.py` killing a `two_prod` mutation and restoring the file; `probe.py` on
      the review's FMA probes; `adhoc.py list`; `check.py lint`.
- [x] Plan cleanup: finished phases (0 to 7, 1,536 lines) to `plan/done/` unchanged
      except relative links; `PLAN.md`'s 7,269-character "Last updated" line and long
      status rows to `plan/history.md`, split at their semicolons, wording kept; the
      ordering bullets about finished phases there too; `PLAN.md` indexes `done/`,
      `history.md`, `reviews/` and `adhoc/`. Every relative Markdown link checked.
- [x] Plan integration:
      - Phase 8: the merged branches' 18 open items, grouped, and the review's open
        findings (FMA builds and explicit FMA, one registry, a measurement lock, the
        `netns` stage, file splits, component names, decision status, simulated twins and
        cross-component tests, `m1_sim_exhausted`, reference tools), plus M3's recorded
        assumptions.
      - Phase 13: the multi-source NTP client.
      - `PLAN.md` rows 8 and 13, a line in `plan/history.md`, notes in the two branch
        documents, and the contraction hazard in the `fmath` README.
- [ ] Sub-agent review of the changes, findings addressed.

## Decisions
None numbered. `-ffp-contract=off` project-wide (review R-5) is a build flag, not a
policy with alternatives worth a record. The explicit-FMA work that would revisit it is
in the plan.

## Changes to shared rules
- `CLAUDE.md`:
  - Read before Edit in a worktree.
  - Re-read after a tool rewrites files.
  - `check.py` output unfiltered, with its new options.
  - `tools/mutate.py` and `SKIP`.
  - Dependent commands in sequence.
  - Standing directions to memory.
  - Measure on a quiet machine.
  - Floating point evaluated as written.
  - The gate's release step.
- Skills:
  - `new-library`: namespace registration, domain checklists, mutation, bench sizes,
    skips, the gate.
  - `adversarial-review`: domain checklists, mutation, `probe.py`, the report kept in
    `plan/reviews/`, unfixed findings into the plan.
- `plan/adhoc/README.md` step 6: merge from the branch's worktree, `tools/adhoc.py close`,
  open items into the next phase.
- Hooks: `no_shell_edits.py` resolves paths; a new `no_conflict_markers.py`.
- `cmake/vtr.cmake`: `-ffp-contract=off` in `vtr_profile`; `SKIP_RETURN_CODE 77` on
  `vtr_test`.
- Harness: `SKIP`, zero cases fail, line-buffered stdout.
- `check.py`, `footprint.py`, `ci.sh standalone`: as in review S-2, S-4 and C-G12.
- New tools: `mutate.py`, `probe.py`, `adhoc.py`, `sessions/digest.py`.

## Open questions
None (the owner delegated decisions for this session).

## Log
- 2026-12-09: worktree created; sessions reduced with `tools/sessions/digest.py` and read
  in full; code reviewed; review file written.
