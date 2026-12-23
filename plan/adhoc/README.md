# Ad-hoc branches

Work the owner starts outside the roadmap: an idea to explore, a library wanted ahead of
its phase, an experiment that may never merge. It runs on its own branch with its own
plan document, and it does not touch `PLAN.md` or the phase files. The roadmap stays
the owner's statement of scope; an ad-hoc branch is a proposal to it.

## Process

1. **Start.** The owner asks for the work. Create a worktree on a new branch
   (`git cow add -b <branch>`; it goes to `~/.worktrees/vtr/<branch>`) and, in the first
   commit, `plan/adhoc/<branch>.md` from the template below, plus a row in the index.
2. **Plan document.** It records what the branch is for and what has happened in it:
   the owner's request in their own words, scope, work items, decisions, open questions
   and a dated log. Update it in the same commit as the work it describes, as the phase
   files are for roadmap work. The session decides design questions itself and records
   each decision and its reason here (the owner, 2026-12-08 and 2026-12-09; `plan/rules.md`,
   "The owner's standing directions"). Only what needs the owner (scope beyond the
   request, pushing, merging, anything outward-facing) goes under "Open questions", and
   the session asks it too.
3. **Same bar as the roadmap.** `plan/rules.md` applies unchanged: "implemented" means
   complete and robust, libraries pass the `new-library` gates, every parser is fuzzed,
   decision records for policies with alternatives (numbered as usual, `proposed` until
   the owner accepts them), the `adversarial-review` skill before an item is called
   implemented. Items use the same status words (`partial: <gap>`, `untested`).
4. **No roadmap edits.** Don't tick, add or move items in `PLAN.md` or `plan/phase-*.md`.
   When the branch overlaps a roadmap item, the plan document says which item and how
   (for example "provides the estimators phase 13's statistics item needs"); the owner
   decides at merge whether the roadmap changes. Two exceptions:
   - At the close (step 6), the branch's open items are added to the next phase's
     carried items.
   - The owner may ask for plan changes in the branch's request, as the 2026-12-09
     review did. The plan document quotes that request.
5. **Shared rules may change.** A branch may change what every branch must follow
   (`CLAUDE.md`, skills, tools, check-deps, library areas) when its work needs it. The
   plan document lists those changes, so the owner sees them before the merge.
6. **End.** The owner decides: merge (the plan document stays as the record, its status
   `merged` with the commit, and any roadmap changes the owner wants made in the merge),
   park (`parked`, branch kept) or abandon (`abandoned`, with the reason). Pushing and
   merging need the owner's go-ahead. Closing is the branch session's own work, not
   another session's:
   - Merge from the branch's worktree (rebase onto main there, then fast-forward main),
     not in a main checkout another session may be using.
   - `tools/adhoc.py close <branch> --merged <commit>` (or `--parked`,
     `--abandoned "why"`) sets the plan document's status and the index row together and
     prints the open items.
   - Every open item of a merged branch goes into the roadmap, in the next phase's
     carried items, with its gap (the owner's standing direction: open items go into the
     next phase). None is left only in the branch's document.
   - `tools/adhoc.py list` shows each branch's state; check that the index and the
     documents agree, then remove the worktree once the merge is in main.

## Self-reviews

A **self-review** is an author's retrospective companion to a plan. It records
what the author would change about the development approach and the actual code,
with reasons. It is distinct from the fresh-session adversarial reports in
`plan/reviews/` and does not replace their evidence or release gates. Delegated
roadmap workers write theirs into [../self-reviews/](../self-reviews/README.md).

Keep it beside its owning plan as `<plan-stem>-self-review.md`; for example,
[smartvektor-patents-self-review.md](smartvektor-patents-self-review.md). Include
the document type, date, author, owning-plan link and reviewed revision. Separate
process observations from code/design observations. When recording a conversation,
preserve the requested responses and their questions. Date subsequent additions
so the original assessment remains understandable.

Link the self-review from the owning plan and record its creation in the plan log.
It is a companion document, not another branch: do not add a branch-index row or
branch-status field for it. Recommendations are observations until separately
taken up as plan work; recording them does not implement or accept them.

## Index

| Branch | Started | Status | Summary |
|---|---|---|---|
| [anti-monkeys-paw](anti-monkeys-paw.md) | 2026-12-22 | active | A skill and its reviewer agent that judge whether a plan or change is what the owner wants, and `INTENT.md`, the record of it |
| [vtune-profile](vtune-profile.md) | 2026-12-20 | active | Repeatable VTune profiling with compact agent output and durable artifacts |
| [ntp-math](ntp-math.md) | 2026-12-08 | merged (82268a9) | Multi-precision integers and exact time-stability estimators; next, clock estimation and control for a GPSDO, NTP and PTP |
| [review-s4-s6](review-s4-s6.md) | 2026-12-09 | merged (72b0ef8) | Code review and review of sessions S4 to S6: findings, tool and rule fixes, plan cleanup |
| [color](color.md) | 2026-12-09 | merged (c088888) | A typed, freestanding color library (spaces as compile-time tags, planned conversions, explicit adaptation, gamut mapping and quantization) and the `media` area |
| [coro-alloc](coro-alloc.md) | 2026-12-09 | merged (dad1be4) | Allocator family (pages, arenas, bucketed and single-instance pools, std/pmr adapters) and coroutine frames from any of them |
| [rp2350-riscv](rp2350-riscv.md) | 2026-12-10 | merged (0258e7f) | The RP2350's Hazard3 RISC-V cores as a supported target: an RV32 constrained profile on QEMU first, the chip in phase 15 |
| [gap-review](gap-review.md) | 2026-12-11 | merged (48a07336) | Review of protocols and features that fit the libraries but are in no phase: 34 findings (radio networks, the io_uring backend, epoll and Windows backends included) with evidence, dependencies and a suggested order, and an I/O design in three layers: buffers (decision 0053), the stream contract (decision 0054) and parsing kernels (`plan/reviews/2026-12-11-gaps/README.md`) |
| [nav-review](nav-review.md) | 2026-12-11 | merged (7b194d2b) | Survey of how navigable the code base is for an agent: 7 findings and 8 recommendations (`plan/reviews/2026-12-11-navigability.md`) |
| [smartvektor-patents](smartvektor-patents.md) | 2026-12-10 | merged (f7be1444) | Branch `research/smartvektor-patents`: ZO-inspired parametric audio enhancement with continuous strength and extensible controls |
| [gpsdo-hat](gpsdo-hat.md) | 2026-12-12 | merged (03e39a1a) | A GPSDO HAT for the Raspberry Pi 3B, 4B and 5 (Quectel LC99T, CTI OSC5A2B02, a TCXO, an RP2350 with time-to-digital converters): GNSS, steered-OCXO and ensemble outputs; the hardware profile, bill of materials and the firmware testable without the board |
| [agent-workability](agent-workability.md) | 2026-12-13 | merged (0f025206) | Systematic review of what makes the code base workable for agents and what is degrading: organization, comments, separation of concerns, anti-patterns, rules and skills (`plan/reviews/2026-12-13-agent-workability/README.md`) |

Companion documents, not branches: besides its self-review, `smartvektor-patents` has
an API review ([smartvektor-patents-api-review.md](smartvektor-patents-api-review.md)),
the artifact work's API and acceptance review
([smartvektor-patents-artifact-api.md](smartvektor-patents-artifact-api.md)) and its
investigation plan
([smartvektor-patents-artifact-plan.md](smartvektor-patents-artifact-plan.md)).

## Template

```markdown
# <branch>: <title>

- Status: active | parked | abandoned | merged (<commit>)
- Started: YYYY-MM-DD, from <base commit>
- Worktree: ~/.worktrees/vtr/<branch>

## Request
The owner's words, quoted or closely paraphrased, with the date.

## Scope
What the branch will and will not do. Roadmap items it overlaps, and how.

## Work items
- [ ] Item. Status words per plan/rules.md; the test or gate behind each tick.

## Decisions
Decision records written or changed on the branch, with status.

## Changes to shared rules
CLAUDE.md, skills, tools, check-deps, areas: what changed and why.

## Open questions
For the owner: only what the session may not decide (step 2). Remove when answered
(the answer goes to the log).

## Log
- YYYY-MM-DD: what happened, what was found, what changed course.
```
