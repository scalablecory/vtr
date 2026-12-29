# Tools: F. plan.py, indexes.py, decisions.py and adhoc.py

## F. plan.py, indexes.py, decisions.py and adhoc.py

*6 done: [in full](../done/tools.md).*

- [ ] **F60.** The plan stays small by more than a size for each file: `plan.py check`
  refuses a new ticked item over 3 lines (its evidence stands in the commit and the
  CHANGELOG); the open plan files together have a total that may only fall; `merge.py
  check` names the claims that cite the merged branch, so that a claim ends with its work.
  (From the plan reorganization's self-review, 2026-12-28.)
- [ ] **F2.** `decisions.py governs` for one record and as a diff: `--write NNNN`, record
  selection for normalization, write, check and diff output, and `--diff`, so a rewrap is
  told apart from a real change. Keep `decisions.py check` as the coverage check. (From
  the 13j E1 self-review, 2026-12-13; also M5 contract verdict, 2026-12-20: adding 0119
  normalized 23 records, and the unrelated sorting had to be reverted; the Windows PC's
  13g and 13i self-reviews, 2026-12-22; 12m setup-again, 2026-12-24: 40 records reverted
  by hand. Until it is done, `--write` without a number refuses.)
- [ ] **F3.** A decision record that retires a concept lists the retired phrases on a
  `Retires:` line, and `tools/decisions.py check` fails on a new hit outside history
  (`plan/history.md`, `plan/done/`, `plan/reviews/`, `plan/self-reviews/`, CHANGELOGs);
  also settle whether the Governs check covers `plan/`. (From the workers'
  self-reviews, 2026-12-13: three "cannot be armed" texts survived 0093's sweep.)
- [ ] **F4.** `tools/decisions.py` exempts the area READMEs (`libraries/<area>/README.md`)
  from the Governs rule as it exempts the top-level indexes; then restore their decision
  citations. (From the workers' self-reviews, 2026-12-13.)
- [ ] **F5.** `tools/indexes.py declare REPORT PREFIX`, so a new review's `Index:` line is
  one command, and the index validation reports declared finding ids missing indexed
  headings, inline plausible findings included, where they can be told from ordinary
  references. (From the workers' self-reviews, 2026-12-13: 84 Read and Edit calls for 42
  reports; also M5 prototype review, 2026-12-20.)
- [ ] **F6.** `plan.py move --batch FILE` (every move in one pass, no driver script) and
  `--prune` (drop the "From" bullets and headings a move empties). (From the plan
  reorganization self-review, 2026-12-17.)
- [ ] **F7.** `plan.py check` notes "Done" and "Started" status rows that disagree with
  the counts, and with `--milestones` fails an open phase in no milestone row, in two, or
  only under a range row; `left --ids` takes the review-id prefixes from `indexes.py`'s
  report declarations. (From the plan What's left self-review, 2026-12-14; also plan
  reorganization, 2026-12-17.)
- [ ] **F8.** `plan.py sections PHASE` (open and ticked per heading) and `plan.py moves
  FILE` (a proposal's anchors unique, each phase's count after its moves). (From the
  reorganization self-review, 2026-12-14.)
- [ ] **F9.** `plan.py add-sub "PARENT LINE" TEXT`: a sibling sub-item at the right depth.
  (From the 0114 step 3 self-review, 2026-12-17.)
- [ ] **F10.** tools/plan/split.py (the reorganization's scratch split and verify scripts
  promoted): moves a fully ticked subtree to `plan/done/` with its stub, verified by a
  line multiset, writing into the checkout as `plan.py write` does. (From the plan
  reorganization self-review, 2026-12-14.)
- [ ] **F11.** `plan.py move --write` leaves `tools/plan.py write` and `tools/indexes.py
  write reviews` to the caller (it prints them); a move into a section ending in a fenced
  block, or whose item holds one at its own indentation, is untested. (From the plan
  reorganization self-review, 2026-12-14.)
- [ ] **F12.** `tools/plan/move.py` splits into find and move, and
  `indexes.plan_citations` takes in-memory texts, so a move's state check drops from about
  4 s to under 1 s. (From the plan find/move tools self-review, 2026-12-15.)
- [ ] **F13.** `adhoc.py list`'s worktree field is checked against Git's worktree
  registry: at main 3040b62d it reported no worktree for the active `vtune-profile`,
  while `git worktree list --porcelain` showed it at /tmp/vtr-vtune-profile. Keep a
  fixture whose worktree directory differs from the branch name; tell absence from an
  unsupported lookup. (From the upkeep after TAP audit, 2026-12-21; evidence then in
  /tmp/vtr-m5-upkeep-after-tap-adhoc.log and its worktrees.log.)

Done:

- [ ] **F14.** `plan.py move`'s default label is one 90-column line (the parent's first
  clause), and its dry run prints the label's length; a batch dry run for many moves.
  `plan.py close "FIRST LINE" --reason R --alt A` ticks an item with the standard
  "Closed without the change" sentence, wrapped at its indent, and refuses a first clause
  still starting "partial:" or "untested". `decisions.py item NNNN N` prints one
  numbered item of a record. (M5 audit apply, 2026-12-24.)
- [ ] **F15.** `decisions.py renumber` prints each line it changes and leaves alone a
  citation of another record with the same number (one in `plan/claims.md` naming the
  PC's 0238 was rewritten to the renumbered record's). (12g async log, 2026-12-24.)
