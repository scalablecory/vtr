---
paths:
  - "PLAN.md"
  - "plan/**"
---

# The plan documents

What a tick claims ("implemented", `partial: <gap>`, `untested`) and who decides scope
are in `plan/rules.md`; this file is where things are recorded.

## Where things live

- `PLAN.md`: the index: what is worked on now, what waits for the owner with what each
  thing unlocks, the milestones in order, a row for each open phase in that order, and a
  "Last updated" date. A phase belongs to one milestone, and only `PLAN.md` says which.
- `plan/phase-*.md`: the work items of open phases; finished and closed phases in
  `plan/done/`, whose README says where a closed phase's items went. A number is never
  used again.
- A phase's `## The owner's part`: what needs a board, an account, a machine that is not
  there or an act of the owner. No milestone's "reached when" rests on it.
- `plan/done/dropped.md`: items that left the plan without being done, each with its
  reason (done already, doubled, overtaken); an owner's wish is never dropped.
- `plan/history.md`: what landed when a phase or milestone changed status.
- `plan/milestones.md`: milestone definitions. `plan/rules.md`: the every-phase rules,
  with those on memory, limits and bodies in `plan/rules-memory.md`, of the same rank.
- `plan/claims.md`: who changes what now. A claim that is over goes word for word to
  `plan/done/claims.md`.
- "Details" files in `plan/adhoc/`, one for a phase (`plan/adhoc/phase-12m-details.md`):
  the whole text of open items too long for their phase file. The item links to it, so
  read it before the work.
- `plan/decisions-and-risks.md`: open decisions and risks.
- `plan/upkeep.md`: repository upkeep outside the phases.
- `plan/tools.md`: the index of the requests for tools, which stand in `plan/tools/`, a
  file for each bucket. The Windows PC's sessions number theirs from 60 up in each bucket
  (E60, J60); every other session stays below 60. A worker files a new request as `N-new`
  (its bucket's letter), and the lead numbers it at the merge.
- `plan/reviews/`: review reports. `plan/self-reviews/`: author retrospectives.

Prose lines are wrapped at 90 characters (no check bounds them; tables are not wrapped).
`tools/lint/rewrap.py FILE LINE` refills the paragraph or list item holding LINE, keeping
its marker and hanging indent.

## Recording what the owner said

- Record the owner's words, or a refined statement of them that the owner has confirmed,
  with the date. A refined statement is often the better record (the owner, 2026-12-22).
  Later agents obey what is filed under the owner's name, so a sentence they neither said
  nor confirmed becomes a rule they never made.
- Anything you add (a consequence, a boundary case, a mechanism) goes in a sentence of its
  own that starts "Claude's reading:". A paraphrase is a reading too, until the owner
  confirms it.
- "(the owner, DATE)" goes only on their words, on a statement they confirmed, or on a
  choice they made between options put to them, and then names the options. A general
  "sounds right" to a long proposal is quoted as that; it does not make each detail of the
  proposal theirs.
- A plan line that an agent proposes says so, and a decision record's Context names the
  origin of each default and each "wanted": the owner's words with their date, or an
  agent's list. Check a default against `INTENT.md` before it is written down.
- One home for each direction, where its full text and the owner's words stand: a decision
  record if it has one, else `plan/rules.md` (on memory and limits `plan/rules-memory.md`),
  or `INTENT.md` for what the project is to be. Any other place gets at most a pointer that
  doesn't repeat what the rule says ("memory: decision 0295"), so that a change is made
  once. `CLAUDE.md` alone may state it again, in a sentence or two, because every session
  reads it. A text that says the opposite is deleted or corrected, not annotated.
- `INTENT.md` follows `.claude/skills/anti-monkeys-paw/intent-file.md`.

## When work lands

- Tick its checkbox in the phase file in the same commit as the work, each gap an unticked
  sub-item (`plan/rules.md`, "What a tick claims"). When ticking, reword the item's first
  clause from the defect to what landed (docs-check refuses a ticked line that still says
  "untested"). Check the retained body for stale pre-fix present/future claims too. Work
  that closes another open item's gap in passing (a test that now covers what an item
  calls untested) ticks or rewords that item in the same commit: grep the phase files for
  the test's and the feature's names. A measured regression (instructions, bytes, time) is
  an unticked sub-item with its numbers, not only a number in the tick's text.
- A decision not to do a planned item (it cannot be done as written, or should not be)
  is the lead's (`plan/rules.md` item 6): a worker leaves the item open with an unticked
  sub-item saying why and what would let it be done, and reports it; the lead closes it as
  "Closed without the change" with the reason and the alternative, and reports it to the
  owner after.
- An open item states the defect and its evidence; a fix it names is a suggestion, and
  the worker checks it first.
- Run `tools/plan.py write` as the last step before any commit touching a phase file (an
  edit after it leaves `PLAN.md` stale; a worker whose harness refuses it says so in its
  report; the lead asks the owner before running what a worker was refused): it
  regenerates `PLAN.md`'s "What's left" section (a line per open phase, so two branches
  conflict there only when both tick in one phase; the first items only for the milestone
  in work), and `ci.sh deps` fails when it is
  stale. A conflict there is resolved by taking either side and running it again, never by
  hand: `tools/plan.py resolve` does both and stages `PLAN.md` (it refuses a conflict
  elsewhere in the file). When a worker brief reserves generated PLAN.md for the lead, the
  worker leaves it unchanged and reports any stale-plan dependency-check failure. The lead
  regenerates after merging, then runs the complete dependency check.
  `tools/plan.py left [PHASE...]` lists what is left; never count by hand.
- Update the status row and the "Last updated" date in `PLAN.md`.
- Add a line to `plan/history.md` when a phase or milestone changes status.
- Phase files hold open work. What is done in a file that stays open moves to its record
  in `plan/done/` with `tools/plan.py settle PHASE --write` (word for word; one line stays
  behind); a phase file with no open item is in `plan/done/`.
- `tools/plan.py check` holds each plan file to a size (a phase 40 KB, the files that
  every session reads less), an open item to 25 lines of its own, and a phase file to one
  shape: a "**Reached when**", its open items under `## Items` and `## The owner's part`
  alone, `## Notes` last. What was over when the limits came is in `tools/plan/over.json`,
  which only shrinks (`plan.py write` lowers it). When it fails: `settle`; then a section
  to a file of its own (`plan.py out`); an item's detail goes whole into a design note
  under `plan/adhoc/`, linked from the item. Nothing open is shortened away.
- Keep it consistent with `README.md` and the directory READMEs.
- An open item about a ratcheted backlog cites the command that counts it
  (`tools/lint/backlog.py CHECK`), not a number, which goes stale.
- Index tables kept by hand are one short line per entry, sorted, so that two workers'
  additions merge cleanly.
- Moving items between phases (who approves: `plan/rules.md`, "Closing a phase"): moved
  sub-items go under a one-line bullet "From phase N, <old parent>:", and a group heading
  left open only by sub-items that moved is ticked. That bullet cites a review id only if
  the id was open before the move; a citation added on a ticked or new line changes the
  id's state in `plan/reviews/README.md`.
  `tools/plan.py move "FIRST LINE" --to PHASE --section HEADING` does such a move (dry
  run; `--write`; dry-run every move of a batch before the first `--write`, with `--label`
  where the default is long) and refuses one that changes an id's state;
  `tools/plan.py find` shows where an item is, and `tools/indexes.py diff main` the ids
  whose state a hand edit changed. `plan.py section PHASE HEADING --to PHASE` moves all
  of a heading, `plan.py close PHASE` a phase without open items to `plan/done/` with the
  paths that name it, and `plan.py census REV` says that no item open at REV was lost.
  Order a pass that both moves and splits: structural
  moves first (commit them), then the ticked-body split, then additive edits. A script
  driving many moves only calls `plan.py move`; it never opens or writes a plan file
  itself.

## Ad-hoc branches

Work the owner starts outside the roadmap runs on an ad-hoc branch with its own plan
document, `plan/adhoc/<branch>.md`, and does not touch `PLAN.md` or the phase files while
it is open. Two exceptions: at its close it carries its open items into the next phase,
and the owner may ask for plan changes in its request. The process and the index of
branches are in `plan/adhoc/README.md`. In such a branch its plan document takes the
place of the phase file (update it in the same commit as the work); the rules in
`plan/rules.md` apply unchanged.

## Self-reviews

An author self-review is a retrospective kept beside its owning plan, covering the
development approach and the code and design choices. The format and naming are in
`plan/adhoc/README.md` ("Self-reviews"); a worker's sections are in
`.claude/agents/vtr-worker.md`. It is distinct from the independent adversarial review
that `plan/rules.md` requires.
