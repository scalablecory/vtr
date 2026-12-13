# agent-workability: what keeps the code base workable for agents

- Status: merged (0f025206)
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
- [x] Measurements at 730e3108: comment coverage of types and functions, comment content,
      sizes, duplication, growth and churn from git, and tool use in the past sessions'
      transcripts (chapters 2 and 8).
- [x] Code read by area (core and io; net; security and storage; time and media;
      platform and hal; compositions and the build system) against one rubric
      (`areas/01` to `07`; chapters 3 to 6).
- [x] Audit of the documents and the plan as an agent's map (`areas/08`; chapter 7).
- [x] Outside research: vendor guidance, empirical studies and practitioner reports on
      code bases agents work in (chapter 1).
- [x] The report directory, with a README that indexes it, and its row in
      `plan/reviews/README.md`.
- [x] At close: carry the open items into the plan. Done 2026-12-13, at merge: the
      owner asked for every finding as the next items, so all of chapter 12 became
      phase 13h (`plan/phase-13h-workability.md`), with A5's correctness questions on
      the M5 path; `plan/upkeep.md` points there for the splits it shared.

## Decisions
- The review proposes and changes nothing: no code, tool, rule, skill or roadmap file
  is edited here, because every recommendation is scope the owner decides.
- A blanket "comment every type and function" rule is not recommended; chapter 4,
  section 4.3 gives the narrower rule and why.
- Reviewer notes are kept verbatim under `areas/` as the evidence the chapters cite,
  not rewritten into them.
- The measurement scripts stay outside the checkout; chapter 12 (E1) proposes
  promoting three of them to `tools/` as its own piece of work.

## Changes to shared rules
None made. The report proposes changes to `CLAUDE.md`, the skills, `vtr-worker`, the
hooks, `plan/rules.md`, memory and the lint and release checks (chapter 9, R-1 to R-11).

## Overlap with `plan/upkeep.md`
The upkeep list already holds the `class stack` split, the `fat.hpp` and `exfat.hpp`
splits and the remaining `## Files` sections. The review found six of its split items
finished but still listed as open (chapter 12, A1).

## Open questions
None blocks the review. For the owner, from the report: whether to accept the forty
`proposed` decision records (A4), and whether to approve the restructure of
`CLAUDE.md` into a map with path-scoped rules (C2).

## Not verified
Nothing was built or run. Claims that code is wrong are unverified (the AArch64
DMA-barrier idiom, the `lan95xx` transmit deadline). Reviewers read about a fifth of
the tree in depth; counts are of the sample. The report's README lists the limits.

## Log
- 2026-12-13: branch and worktree created (`git cow add`). Seven code reviewers, a
  document auditor and a research pass started as read-only agents; measurements run
  from scripts kept outside the checkout.
- 2026-12-13: report written: twelve chapters, eight sets of reviewer notes, 41
  findings (AW-1 to AW-41), eleven rule proposals, an ordered backlog and a scorecard
  against the research rubric. Links and anchors in the report checked (none broken).
- 2026-12-13: the owner asked two follow-up questions (are patterns applied
  consistently; signatures in `foo.hpp` with implementation in `detail/`). Measured and
  answered in chapter 13 (AW-42; backlog items B14 and C13, D7 widened).
- 2026-12-13: two more follow-ups (output-parameter markers, variable naming) answered
  in chapter 13 (AW-43, AW-44).
- 2026-12-13: the owner asked for the review to be polished for consistency. A fresh
  reader proofread all chapters and reported about a hundred items: numbers that
  disagreed (line counts off by one, 106 against 107 components, a header threshold
  given three ways), recommendations with no backlog item, and recommendations that
  contradicted each other. Applied: figures re-verified against the tree; every
  finding's recommendation now names its backlog items; chapter 12 rewritten (68
  items, each naming its findings, with a section on how the groups fit together);
  chapter 9 rewritten around one home per rule and three enforcement states; the
  README's findings table regenerated from the backlog. A script confirmed that all
  44 findings have items, no cited item is missing, and all links and anchors resolve.
- 2026-12-13: merged as 0f025206 (tools/adhoc.py close).
