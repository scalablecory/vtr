# agent-workability: what keeps the code base workable for agents

- Status: active
- Started: 2026-12-13, from 730e3108
- Worktree: ~/.worktrees/vtr/agent-workability

## Request
2026-12-13, the owner: "In this session, i want you to create a worktree and perform a
systematic code review with a focus. i want you to research what makes a large, diverse,
complex code base like this one highly navigable and understandible for agents. many
code bases degrade in workability over time. the outcome of the session is an in-depth,
thorough review (a directory, of multiple files with a README.md to navigate them) making
suggestions on what can be done. is the code well organized, does it have high-value
comments in the code that make an agent successful with less context? does every type and
function have a comment saying what it does? are concerns separated clearly? what
anti-patterns are happening that need to be corrected for? what rules, skills, etc. need
to be updated and what updates do you recommend? the review should answer these
questions, and also infer what other questions in the area should be presented that i
haven't asked for."

## Scope
A review and its report, `plan/reviews/2026-12-13-agent-workability/`. No code, tool,
rule, skill or roadmap changes: every recommendation is a proposal for the owner. It
follows the navigability survey of 2026-12-11 (`plan/reviews/2026-12-11-navigability.md`,
branch `nav-review`), which measured sizes, layout and names; this one reads the code and
its comments, the documents and the past sessions' transcripts. It overlaps
`plan/upkeep.md` (the open navigability items) and no phase item.

Not a correctness review: it does not look for bugs, and it ran no build or test (the
machine was at load 23 from other sessions).

## Work items
- [ ] Measurements at 730e3108: comment coverage of types and functions, comment content,
      sizes, duplication, growth and churn from git, and tool use in the past sessions'
      transcripts.
- [ ] Code read by area (core and io; net; security and storage; time and media;
      platform and hal; compositions and the build system) against one rubric.
- [ ] Audit of the documents and the plan as an agent's map.
- [ ] Outside research: vendor guidance, empirical studies and practitioner reports on
      code bases agents work in.
- [ ] The report directory, with a README that indexes it, and its row in
      `plan/reviews/README.md`.

## Decisions
None.

## Changes to shared rules
None made. The report proposes changes to `CLAUDE.md`, the skills, `vtr-worker`, the
hooks, `plan/rules.md` and the lint and release checks.

## Open questions
None yet.

## Log
- 2026-12-13: branch and worktree created (`git cow add`). Seven code reviewers, a
  document auditor and a research pass started as read-only agents; measurements run
  from scripts kept outside the checkout.
