# Self-review: phase 13h C1 and C2 (the instructions), with E2's baseline

## Header

- Date: 2026-12-13.
- Task: sort every rule into enforced, ratcheted or advice (C1); cut `CLAUDE.md` to a map
  with scoped rules in `.claude/rules/` (C2); take E2's "before" numbers and record the
  method.
- Branch: `worktree-agent-a9d73845e92422d8f`. Merged as a fast-forward to `9c54e6ad`.
- Lead's merge notes: no fixes. The lead spot-checked that the owner's directions
  survived. The lead will put `test_session_stats.py` into a `ci.sh` stage and pass the
  heading convention to the C3 to C15 workers.

## Process

The order was right: E2 first, then the restructure.
- E2 had to come first, because the baseline must be taken on the old layout.
- The script was built and mutation-tested before any instruction file changed.
- Its commit (`b3039f51`) is separate, so the "after" run can name the script's exact
  version.

What I would change:
- **Confirm the loading mechanism before building on it.** I asked a claude-code-guide
  agent to check the `paths:` semantics only after all ten rule files were written. Every
  rule file depends on that format; had it been wrong, every file needed rework. That
  check should have been the first call after reading the review.
- **Check facts before writing rules, not after.** I wrote three statements from the
  review's text and then corrected them against the tree:
  - "Register access goes through `vtr::regs`": `nvme` and `virtio` don't use it.
  - "The web app's build table": the table does not exist yet (C12 adds it).
  - "The four early libraries": I had to look up which four they are.

  A short pass of `ls`/`grep` over every path and name a rule file cites, done before
  writing, would have saved three Edit rounds.

Size: about 110 tool calls and 14 minutes. That was right for C1 plus C2 as documents. It
was small for claiming the restructure works. Nothing in those 14 minutes showed that an
agent reading `hal/xhci/src/x.cpp` actually receives `drivers.md`. A five-minute probe
would have tested it: a throwaway sub-agent in the worktree, told to Read one `hal/` file
and quote any rule text it was given. That is the one test I skipped that would have
turned "untested" into evidence.

## Inefficiency

- **Path mistake:** I wrote `.claude/README.md` to the main checkout path instead of the
  worktree. The harness refused it (one wasted call). The cause: I typed
  the main checkout's `.claude/...` path by hand, and the worktree's path also contains
  `.claude/`.
- **Hook refusal:** writing the mutation runner as a heredoc into `$S/run.py` was refused,
  because the hook cannot resolve the variable to a scratch path. I then used Write.
- **`tools/ci.sh deps`:** 57 s the first time (manifest configure), 4 s after the merge.
  It checks no Markdown links today, so for this documentation change it bought nothing.
  My scratch path checker did the real check.
- **`stats.py`:** 17 s per run over 1 GB of transcripts. I ran it three times; acceptable.
- **Reading:** I read all of `CLAUDE.md`, `plan/rules.md`, the three skills and the agent
  file whole (about 900 lines). That reading was necessary, since C1 is an inventory of
  exactly these files.
- **Reading:** I read chapter 9 of the review in full, which was also necessary. From
  chapter 8 I needed only 8.1 and 8.6.

## Rework

- **Three mutations survived the first test version:** first edit only, text blocks, and
  the no-edit median.
  - Cause of the first and third: the fixture had a single edit and a single session, so
    neither rule was distinguishable.
  - Cause of the second: a filter that could not change the result. An image block has no
    `text` field, so the filter was dead code. I simplified the code rather than add a
    contrived fixture.
- **Three factual corrections in the rule files** (see Process). In each, a review
  recommendation (target state) had been written as current fact.
- **The first rewrite of `CLAUDE.md` was 199 lines.** The second was 162. Moving whole
  sections was not enough; every invariant had to be tightened line by line. I should
  have drafted against a line budget per section (from chapter 9: map 25, invariants 35,
  working rules 15) from the start.
- **The lead made no fixes after the merge.**

## The work product

How the inventory and the rule files are split, and what I would change:

- **The inventory restates every rule's state; the rule files mark only some.**
  - The inventory (`.claude/README.md`, 172 lines) carries each rule's state.
  - The rule files mark state only where a rule is not advice ("Checked:", "Advice: not
    checked").
  - So a rule's state lives in two places and will drift, which is the same failure
    AW-36 found.
  - Better: put the state in one place, as a tag on each rule line in its home file
    (`[enforced: ci.sh deps]`), and generate the inventory from the tags with a script.
    The inventory stays as a view.
  - Worth doing once C3 to C15 have written into the files, not now, because their edits
    would immediately make a generated inventory stale.
- **Some inventory rows are history, not inventory.** The table "Moved out of `CLAUDE.md`
  (2026-12-13)" is a change log. It helps the next week's reviewers but is dead weight
  afterwards. It belongs in this phase's record. Delete it from `.claude/README.md` at C15.
- **The split overlaps on `platforms/`.** `toolchain.md` and `compositions.md` both cover
  `platforms/**`, so a board edit loads both (about 4.8 KB). That is acceptable, since
  board work usually needs both.
- **`tests.md` is the largest rule file** (81 lines) because it took the `new-library`
  skill's test section whole. Its "Shared helpers" list is a hand-written index that will
  go stale. B12's scan should generate it, or it should become a pointer to a `testing/`
  README.
- **`code.md`'s two empty C3 sections** ("Phase 13h's C3 writes this section") are fine
  as placeholders. If C3 does not land soon, delete them.
- **`CLAUDE.md` at 164 lines.** The extra 44 lines over the 120 target are mostly the
  "Checked:" notes. Those could move to the inventory if the inventory became generated
  (first point). Then the invariants fit in about 35 lines, as chapter 9 proposed.
- **`stats.py` is about 190 lines** and fine. One thing I would add: a `--by-day` mode, so
  E2's "after" run can show whether the numbers move with the change rather than drift.

## Scripts and tools

- **A path checker for documents.** I wrote
  `scratchpad/paths.py FILE...`. It lists backticked repository paths and Markdown link
  targets in the given files that do not exist (skipping globs and placeholders like
  `<name>`), and resolves `vtr/...` against every `include/`.
  - It would have caught my three factual errors' file halves.
  - Propose it as `tools/docs/paths.py`, run by `ci.sh deps`. It overlaps B6 (anchors);
    give both to the wave-3 deps worker.
  - Output: one line per missing path.
- **`mutate.py` for Python tests.** It lacked a mode for Python tests when I started, so I
  hand-wrote a mutation runner. Main gained `--cmd` while I worked, and I used it once
  after the merge. Nothing more is needed.
- **A test that rule files load.** Nothing tells an agent whether a path-scoped rule
  actually loaded. Propose `tools/sessions/stats.py --rules`, which counts in transcripts
  how often each `.claude/rules/*.md` was injected (if transcripts record the attachment).
  That would make C2's untested claim measurable.
- **`ci.sh deps` misled me.** My prompt called it the link check ("`tools/ci.sh deps`
  (links)"), but it checks no Markdown. A passing run said nothing about my files.

## Instructions

- **The prompt says "`tools/ci.sh deps` (links)".** The deps stage has no link check
  today. Either the prompt meant B6, which has not landed, or the claim is wrong. A
  documentation worker should be told to check paths themselves.
- **`vtr-worker.md` says "Every behaviour you add or fix has a named test that fails
  without it. Show this with `tools/mutate.py`".** Until `--cmd` landed (mid-session),
  `mutate.py` ran only ctest tests, so for Python the rule could not be followed as
  written. It now can.
- **The review asks for "about 120 lines"**, and the prompt asks that the owner's
  directions "survive word for word in meaning". Both cannot hold at 120 with a "Checked:"
  note on every invariant. The prompt could have said which wins. I chose meaning and
  recorded the gap.
- **The `new-library` skill line "A new area goes in ... the area lists of `CLAUDE.md`"**
  still holds (the map lists the areas). It is a prose copy of `registry.json`'s areas,
  which the review says to replace with a pointer. I left it for C4.

## Recommendations

- [script] `tools/docs/paths.py` (or B6's check) over changed Markdown, in `ci.sh deps`.
- [script] `stats.py --by-day` and a count of rule-file loads, for E2's "after".
- [prompt] For C3 to C15: append under the existing `##` headings; don't restate a
  rule's state in prose. Put it in the inventory, or later in a tag.
- [code] Make the rule state a tag in each home file and generate `.claude/README.md`
  from the tags (after C15). Then remove the "Checked:" prose from `CLAUDE.md` to reach
  about 120 lines.
- [agent] A documentation worker's first step: confirm the loading mechanism it relies
  on, and grep every path it will cite.
- [skill] Delete the "Moved out of `CLAUDE.md`" table from `.claude/README.md` at C15.
