# nav-review: how navigable the code base is for an agent

- Status: merged (7b194d2b)
- Started: 2026-12-11, from 07bc0438
- Worktree: ~/.worktrees/vtr/nav-review

## Request
2026-12-11, the owner: "In a worktree, review the current code base. How easy is it for
an agent to navigate? Are things componentized small enough to keep into context? Do
things have clear separation of concerns? are things well documented? What would help
make it more navigable or managable?"

## Scope
A survey and a report. No code, tool, rule or roadmap changes; the recommendations are
proposals. It overlaps no roadmap item.

## Work items
- [x] Survey sizes, layout, names, documents and lookup tools from a fresh worktree;
      report in `plan/reviews/2026-12-11-navigability.md` (7 findings, 8 recommendations).
- [ ] The eight recommendations, none started: `.ignore` for fuzz corpora; `check.py
      list` without a configure; split the large files; a `## Files` README section; a
      size rule in lint; README summaries; toolchain detail out of `CLAUDE.md` and
      shorter `PLAN.md` rows; the four directory names that differ from their include
      path. Each waits for the owner's choice.

## Decisions
None.

## Changes to shared rules
None. Recommendations 4, 5 and 7 would change the README template, `plan/rules.md` and
`CLAUDE.md`.

## Open questions
- Which recommendations to carry out, and whether here or as carried items of a phase.

## Log
- 2026-12-11: survey done. `git cow add` took over two minutes and the first
  `check.py list` 180.6 s (configure), both recorded as finding 3. check-deps: 67
  libraries, 0 errors.
- 2026-12-11: merged as 7b194d2b (tools/adhoc.py close).
