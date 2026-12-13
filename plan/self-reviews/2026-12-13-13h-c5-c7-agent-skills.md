# Self-review: 13h C5 and C7 (worker file and five skills)

## 1. Header

- Date: 2026-12-13.
- Task: phase 13h, wave 2, C5 (`.claude/agents/vtr-worker.md`) and C7 (the new skills
  `upkeep`, `merge-worker`, `add-board`, `session-review` and `measure`).
- Branch: `worktree-agent-afb443897b47b2168`; final commit before the merge `35ea6031`.
- Merge notes: fast-forward into main, no fixes. The lead kept the split between
  documents and configuration. The `new-library` pointer to `add-board` went to that
  skill's owner. The `gate` preset finding became a 13h tool item. The lead also pointed
  out that none of the five skills has been run.

## 2. Process

Order: the phase item, the recommendations chapter (12), R-8 and R-9 of chapter 9,
section 10.3. Then the Recommendations sections of all fourteen self-reviews, through one
awk extract (about 200 lines), then their Instructions sections the same way. After
that I wrote the worker file. For each skill I first read the tools it names, then wrote
it: `stats.py` and `digest.py`, `lock.py`, `collect.py`, `ab.py` and `footprint.py`,
then the rpi-zero-2w commits and CMake for `add-board`.

What I would do differently:

- **Try each skill before calling it done.** I wrote five procedures and ran none of
  them. What I did was check that each command's arguments exist (`--help`), that the
  paths exist, and that the awk extract in `session-review` works. That checks the
  procedure's parts, not the procedure. It is the documents version of "a gate passing
  is not evidence". Each skill could have had a cheap dry run inside this task:
  - `upkeep`: run step 1's scan table and record the counts (all of them are read-only
    and take seconds, except `ci.sh status outer`). That is also the first trend row.
  - `session-review`: run steps 1 and 2 on today's fourteen self-reviews (an extract I
    had already made) and check that the cluster step produces a table.
  - `measure`: `lock.py status` (I ran it: load 8.8, two builds, so it would refuse), and
    one `collect.py` against an already-built `_bench` binary, expecting exit 75 on a
    busy machine.
  - `merge-worker`: the lead could follow it on this branch's own merge, which it just
    did.
  - `add-board`: walk it against `rpi-3b` as if that board were new, checking that every
    file the landing commit touched appears in step 1's table. That would cost a few
    greps against `c275ffa5`, `ef31e527` and `06a8a1d1`.

  The proposal (section 8): a skill is done when one task has run it, or when a dry run
  of each step's commands is recorded in the commit message. "None run" stays as an
  unticked sub-item until then (I recorded it that way).
- **Merge main before resolving the plan-file conflict.** I merged main three times.
  The first and second merges both conflicted in the same C4 to C8 block of the phase
  file, because C4, C6 and C8 merged in between. Had I merged main right before ticking,
  instead of ticking first, the second conflict would have been smaller. In practice the
  block is shared by every C worker, so some conflict was certain.

## 3. Inefficiency

- **Three merges of main, two with conflicts in the same block** (about ten edits to
  resolve them, one of which reordered C4 and C5 by hand). The cause is the shared
  checklist: every wave-2 worker ticks a line in one block, and ticked items gain
  multi-line evidence text, which widens the conflicted area. The per-worker anchor line
  I wrote into `merge-worker` would not have helped: these are ticks, not appended
  findings.
- **A wrong `size_check.py --help` read.** It took `--help` as a file name and printed
  "1 files checked". That cost one rerun. The tool has no argparse help.
- **The stale `FILES_PENDING` reference.** I wrote `upkeep`'s table against
  `FILES_PENDING`, and the wave-3 check_release worker removed it while I worked. I
  caught it only because the second merge showed that worker's plan text. A skill that
  names a tool's internals goes stale with the tool; naming the command
  (`ci.sh release`) and its data file is sturdier.
- **`wait.py` changed under me (C9).** I had to recheck the `measure` text after the
  third merge. That was cheap: one `--help`.
- **Reading `examples/web-app/CMakeLists.txt` in two ranges** to find how board twins
  are defined. A `check.py list m1_sim_rpi` would have pointed at the test names faster,
  but not at the CMake function.

No builds were run, so no time went to waiting on builds.

## 4. Rework

- **Mutations wording**, after the lead's mid-task message. My first version already
  sent mutations to `tests/mutations.json`, but in my own words ("as a `--spec` file").
  C4 then landed a canonical sentence in `rules/tests.md`. I changed the worker file to
  point to it. Cause: two workers wrote the same rule in parallel. Under "one home per
  rule" the worker file should only have pointed to it from the start.
- **What a text-only item reports.** My first version said "n/a, documents only". The
  C8 self-review, which merged mid-task, asked for what is reported instead. I
  rewrote it as: the paths and names checked, the older text found, the checks run.
  Cause: I read the self-reviews at the start, and new ones arrived during the task.
- **`upkeep`'s `## Files` row**, rewritten after `FILES_PENDING` was removed (above).
- **Inventory row wording** ("Read before Edit (first line of the file)"), which I
  corrected right after writing it.

The lead made no fixes.

## 5. The work product

- **`vtr-worker.md` grew from 136 to about 185 lines.** Each addition comes from a
  self-review, but the file is a system prompt read by every worker, and B11 will budget
  it. Candidates to move out:
  - the pre-report checklist (five sub-bullets), which could live in `merge-worker` or a
    `tools/` script, and become one line;
  - the text-only report paragraph.
  Worth doing when B11 sets the budget, not now.
- **`merge-worker` holds two jobs**, the brief and the merge. That is right for the
  lead (one skill per delegation), but its name hides the first. `delegate` would have
  been a better name. Renaming now would break the CLAUDE.md pointer and the inventory
  for little gain.
- **`add-board` is web-app-specific** (`m1_test.py`, `m1_sim_board`,
  `VTR_WEB_APP_BOARD_*`). The only board compositions today are the web app's, and the
  `rp2350-gpsdo-hat` is a different shape (firmware templated over a board). D8 will
  generalize compositions (`native_composition`), and the skill should be revisited
  then. It also tells the worker to pass `--presets` to `gate`. The lead's tool item on
  the `gate` preset makes that line stale when it lands.
- **`upkeep`'s scan table names nine commands.** It should become one script,
  `tools/upkeep/scan.py`, that prints the counts as the trend row (section 6). Until
  then, the skill is a checklist a fresh session follows by hand.
- **`session-review` embeds a shell loop.** That is acceptable for an awk one-liner,
  but it is the one thing in the skills that is code without a test.

## 6. Scripts and tools

- **The self-review section extract** (`awk '/^#+ .*Recommendations/...'` over
  `plan/self-reviews/*.md`). I ran it three times with different section names, and it
  is now embedded in `session-review`. Proposal: `tools/sessions/self_reviews.py
  [--section NAME ...] [--since DATE] [--tag agent|skill|script|...]`. It would print
  the named sections of each self-review, or with `--tag` only the recommendation items
  with that tag. That would have saved the two follow-up extracts and the hand
  filtering by tag.
- **The upkeep scan:** `tools/upkeep/scan.py`, which runs step 1's table and prints one
  line per count plus a Markdown row for `plan/upkeep.md`. The first upkeep pass would
  otherwise run nine commands and read their output by hand.
- **Paths cited in Markdown.** I checked the paths and commits my skills cite with an
  ad-hoc `for p in ...; [ -e $p ]` loop. B6, or the C1/C2 worker's proposed
  `tools/docs/paths.py`, over changed Markdown would make that a check. This is the
  same recommendation as the C1/C2 self-review's.
- **Tools that misled me:**
  - `size_check.py --help` (no argparse, so `--help` is read as a file name);
  - `ci.sh deps` printed 1 s on its second run, presumably a ledger skip, without saying
    it skipped. A one-word "(unchanged)" would tell the reader it did not recheck.

## 7. Instructions

- **The vtr-worker file I was given:** "Every behaviour you add or fix has a named test
  that fails without it." For a skill, the equivalent is a run of the procedure, and
  nothing said so. Nothing in the rules defines when a skill (or an agent file) is
  done. The new-library gates cover components only.
- **My prompt:** "Some recommendations are already 13h tool items: leave those to the
  tools, and don't restate them as rules." This was clear and useful. It still left
  calls to make for interim workarounds: is `merge-worker`'s "reconfigure before
  `deps`" a restated tool item? I kept such workarounds, each with the item that removes
  it, and recorded those as gaps.
- **My prompt:** "You own `.claude/agents/vtr-worker.md` and the new skill directories.
  ... That one bullet is yours to edit." The "Skills:" line directly below it in
  CLAUDE.md also needed the new names. Ownership by bullet was narrower than the change,
  so I edited it and said so. "The Delegated work bullet and the Skills line" would
  have covered it.
- **`plan/rules.md` "What implemented means"** speaks of tests and inputs. A procedure
  document has neither. Section 8 has a proposal.

## 8. Recommendations

- [rule] A skill or agent file is done when one real task, or a recorded dry run of
  each step's commands, has followed it. Until then, "not yet run" is an unticked
  sub-item. Put this in `plan/rules.md` next to "What implemented means".
- [prompt] For a task that writes a skill, name the dry run in the brief (for example
  "`upkeep`: run step 1 and record the first trend row").
- [script] `tools/sessions/self_reviews.py --section/--tag`, to extract self-review
  sections and tagged recommendations; `session-review` would call it.
- [script] `tools/upkeep/scan.py`, which prints `upkeep`'s counts and the trend row.
- [script] `size_check.py` gains argparse `--help`; `ci.sh` says when a stage was
  skipped by its ledger.
- [prompt] When several wave workers tick lines in one checklist block, have each put
  its evidence text in its own commit's message or a sub-file, and keep the tick line
  one line. That stops the block's conflicts from growing.
- [skill] Rename `merge-worker` to `delegate` if it is ever restructured. Revisit
  `add-board` with D8 and when the `gate` preset tool item lands.
- [agent] When B11 budgets `vtr-worker.md`, move the pre-report checklist into a
  script or into `merge-worker`.
