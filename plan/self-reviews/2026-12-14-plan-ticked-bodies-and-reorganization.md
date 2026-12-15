# Self-review: ticked bodies to plan/done/, the closures and the reorganization

- Date: 2026-12-14.
- Task: move the ticked bodies of the open phases to `plan/done/` ("What a tick
  claims"). The scope then grew to the approved closures of 10, 12 and 13b, the eight
  reorganization changes with questions 2, 3 and 6, decision 0108's edits to 12g, and
  0108's acceptance amendments.
- Plan item: none of its own. The work was the two approved proposals,
  `plan/reviews/2026-12-14-phase-closures.md` and
  `plan/reviews/2026-12-14-plan-reorganization.md`.
- Branch: `worktree-agent-a061488a8f73ec517`; final commit bf5a054e; merged as 0860ad6b.
- Lead's merge notes: no conflicts. The lead added `plan/tools.md` and `plan/done/` to
  CLAUDE.md's map, the one edit I left. Every check passed after the merge.

## Process

- The task grew three times mid-session (closures, reorganization, 0108, its
  amendments). Each new scope moved items that my first splits had already stubbed.
- The right order, which I took for the second half, was: structural moves first,
  then the ticked-body split, then additive edits. I learned it only after splitting 10, 12f, 13e
  and 13g, and phase 10's split was then superseded by its close (11a11c38 became
  dead work).
- Knowing the deliverable, I would have asked the lead at the start whether moves were
  pending, and held the split until they landed.
- I wrote the split script (`split.py`) and its verifier (`verify.py`) before applying
  anything, and simulated each split on a full copy of the tree. The simulation caught
  three index regressions that a check on the real tree would have reported only after
  the commit:
  - a plain-group stub lost its group status;
  - P10T-5 changed state;
  - links needed rewriting.
  That was the best decision of the session.
- I read the proposals only by section, as I needed each one. That was right: they are
  lookups.

## Inefficiency

- Writing the split results into the checkout. The rule forbids cp, so about 4,200
  lines had to pass through Write. I handed them to four general-purpose agents (about
  400k subagent tokens and four minutes) and checked each file with `cmp`. A sanctioned
  "install this scratch file" path for verified, generated content would have cost
  seconds.
- The hook blocked twice:
  - a redirect to `$S/...`, needing literal paths;
  - a read-only inline Python that called `open('PLAN.md')` and `.write` on a
    scratch path, which the hook read as a write to the repository.
  Each cost a retry, and the second forced a long manual Edit of PLAN.md's Ordering
  section.
- Finding item extents and parents by hand. `extent.py` and `anc.py` were written
  mid-session; I ran `anc.py` about 15 times for change 6 alone. `plan.py find` (already
  requested in `plan/tools.md`) would have covered it.
- Fork 2 (13h to `plan/tools.md`) took 10 minutes and 368k tokens for a move that was
  mostly computed by its own script. That was fine as parallel work, but its report then
  needed my review and two follow-up fixes (the 13b code span and the "13h's D23"
  references).

## Rework

- Phase 10 was split, then closed whole. Cause: the closure approval arrived after the
  split. The split commit is now history only.
- Phase 10's stubs were first cut at the line width, then rewritten to keep their first
  sentence. Cause: I did not check how `plan.py left` lists a ticked item with open
  gaps; truncated stubs made its output unreadable.
- 12g's 0108 citations were written as "(proposed)", then changed to accepted an hour
  later. Cause: the lead's message order, not avoidable.
- 13k item 4's text fix (change 3) was missed in change 3's commit and landed with
  change 7. Cause: I worked from the move table and skipped the proposal's "Text fixes
  with it" paragraph below it.
- The merge conflict in 13h: main edited a line that my branch had moved to
  `plan/tools.md`. Resolved by hand. A move-aware merge is not worth building; the
  conflict was one line.

## The work product

- Stubs:
  - `- [x] <first sentence>... (done: plan/done/X.md)` reads well in `plan.py left`.
  - The "Under:" context lines in the done files keep the parent chain readable.
  - The done files are large (13h's is 707 lines) but are lookup-only.
- Moved sub-items sit under "From phase N, <old parent>:" bullets. These are
  load-bearing for the indexes: a bullet that names an id puts it in the "placed" state.
  That is subtle. I record it here because the next mover will trip on it: a parent
  bullet must cite an id only if the id was open before the move.
- `plan/tools.md` has no header saying how `plan.py` and `indexes.py` read it. I added it
  to `indexes.py`'s plan files, but `plan.py` does not count it. That is intended (it
  gates nothing), but it is said nowhere a reader would look.
- I would keep the scripts. `split.py` and `verify.py` belong in `tools/plan/` if ticked
  bodies are to keep moving at each phase's growth. Worth doing when the next split is
  due, not now.

## Scripts and tools

- **`tools/plan/split.py PHASE...`** (a promotion of the scratch script). It moves
  ticked bodies to `plan/done/` with stubs and `--check`s itself by line multiset; its
  output is one line per file. It would have replaced every split commit's manual
  verification and the four copy agents, if it may write into the checkout as a
  sanctioned generator like `plan.py write`.
- **`plan.py find "FIRST LINE"`**: the item's file, line range, ancestor chain and open
  sub-items (already in `plan/tools.md`). My `anc.py` is a working prototype: about 25
  runs.
- **`tools/plan/move.py --from FILE:LINE --to FILE:HEADING --label "From ..."`**: moves
  an item word for word under a labelled parent bullet, re-indented to 2. It would have
  replaced about 40 manual Edits in changes 3, 5, 6 and the closures, and each moved
  block's re-indentation, which I did by eye.
- **`indexes.py diff REV`**: each id's state before and after, against a revision. My
  `dump_index.py` plus diff did this about 8 times.
- The `no_shell_edits` hook's inline-Python check matched a read of PLAN.md that only
  wrote to the scratchpad. It should judge the write target, not the presence of `open`
  and `.write`.

## Instructions

- The worker file: "no script, `cp` or redirect writes into the checkout". For content
  computed and verified by a script (byte-identical, multiset-checked), this forces
  every line through a model, which is the costlier and less exact path. A sanctioned
  exception for generated plan files, checked by `cmp` against the script's output,
  would fit the rule's intent.
- The reorganization proposal's tables gave first lines as anchors, which worked well.
  Its "Text fixes with it" paragraphs, though, sit below the tables and are easy to
  skip. Proposals should list every edit in the table.
- The brief said "commit per file or a few commits"; it did not say whether pending
  moves existed. A brief for a mechanical pass over the plan should list the approved
  but unapplied moves first.

## Recommendations

1. script: promote `split.py` and `verify.py` to `tools/plan/split.py`, with a check
   mode, as a sanctioned writer like `plan.py write`.
2. script: `plan.py find` (already requested) and `tools/plan/move.py` for labelled,
   word-for-word moves.
3. script: `indexes.py diff REV` for before/after id states.
4. rule: in `.claude/rules/plan.md`, a moved sub-item goes under a "From phase N, <old
   parent>:" bullet, indented 2. That bullet cites a review id only if the id was open
   before the move; otherwise it changes the index.
5. code (hook): `no_shell_edits` judges an inline script's write target, not its use of
   `open`.
6. prompt: a brief for a plan-wide mechanical pass lists the moves already approved and
   not yet applied, and says which goes first.
7. skill (merge-worker): a proposal's text fixes go in its move table, so a worker that
   applies the table applies them.
