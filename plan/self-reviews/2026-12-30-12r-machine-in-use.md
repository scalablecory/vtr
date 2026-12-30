# Self-review: a Hyper-V machine in use, and a start that is given up

- **Date:** 2026-12-30. **Task:** phase 12r, two faults that a killed suite showed on
  `vtr-test`: `hv_run.py` waiting after its start was given up, and its image left in the
  runner's inbox. Also the words for a machine in use. Branch `machine-in-use`.
- **Merged:** a49d17af8 as 31725fbff. `one-way-to-databases` was then brought up to that
  main (c37eef3ec) and waits for the check on `vtr-databases`.
- **The lead's notes:** no conflicts, no repairs. The real runs on `vtr-test` come later.

## Process

- **The lock was ready a batch before it was needed.** 3b6d91466 had it, on a branch that
  waits for an install which the lock does not need. If it had been its own commit on its
  own branch, main would have had it when the lead's check found 0 of 35 cells. A piece
  that a waiting branch does not need for itself goes to main alone.
- **What the runner does was read, not tried.** That Windows ignores a second start of the
  task, and that a run's folder is there within 30 s, come from `runner.ps1` and the
  task's settings. No machine was allowed for this task. The report says so; the first
  real run is the test.
- **The first form asked whether the console was there.** The runner makes the run's
  folder before its console, and in that gap a run that had begun would have been ended
  and its lock lost. I saw it only when I read the code again before the tests, and
  `began()` looks for the folder now. A table of the runner's steps against "may this be
  ended?" would have shown it before the first line.

## Inefficiency

- One merge of `one-way-to-databases` was started, ended with 10 conflicts and was given
  up, since the lead waited for the small branch. The same conflicts came again right
  after its merge. `git merge-tree --write-tree --name-only A B` names them without
  touching the tree.
- Four of the 10 files needed no thought: main had a later form of the same text. They
  were taken whole from main.

## Rework

- **A mutant that hung twice.** With the signal's handler taken out, the test waited 15 s
  for each of its children and the run was over its limit. With the image left behind, a
  child of a failed part kept the lock, and the next one waited two minutes for it. A test
  that starts a child holding a lock gives the next child no patience.
- **`rewrap.py --fix` joined the docstring's lines of options** into one paragraph, since
  they have no blank line between them. I put them back by hand, with blank lines around
  the prose.
- **An old mutation entry quoted `image.unlink`**, which had moved. `--check-spec` said
  so, after the edit and before the commit, as it should.
- **A new case of main broke on `one-way-to-databases`**: it started servers on Windows
  without `--databases`, which that branch refuses. No conflict showed it, only the test.
  Each merge of main into that branch needs the suite's tests again.

## The work product

- `hv_run.py` has the lock, the words, the look at the runner's folders and the ends by a
  signal: about 120 lines more in a file that was a thin caller. A file of its own for the
  lock is worth it when a third program needs it, not now.
- The suite's rows do not wait for a machine in use; the databases' machine waits two
  minutes. The reason is in the code for the rows (each would wait) and nowhere for the
  databases.
- A program that is killed with -9 is noticed by the runner's folder alone, after 30 s.
  The runner could say at once whether a run goes on, but its installed files were not to
  change. That is for the next time that they do.

## Scripts and tools

- `mutate.py --only new` during a merge selects the entries that main brings too: 47
  where the branch had 9. After the merge's commit `--only branch` was right.
- `rewrap.py` could leave lines alone that begin with `--`: a list of options in a
  docstring.

## Instructions

- "Keep the brief" and the frozen hashes in it worked: my context was summarized in the
  middle of the task, and no frozen file was touched.
- `.claude/agents/vtr-worker.md` has no rule for a branch that waits for an act of the
  owner. Main's next merge into this one had ten files in conflict.

## Recommendations

- **agent:** a branch that waits for an act of the owner holds only what needs that act.
  The rest goes to main as a branch of its own at once.
- **agent:** before a merge that may conflict, `git merge-tree --write-tree --name-only`.
- **rule (tests):** a child that holds a lock in a test: the next child gets no patience,
  or a mutant is a hang.
- **script:** `rewrap.py` leaves lines of a docstring that begin with an option.
- **code:** at the runner's next change, it answers "a run goes on since ..." itself.
