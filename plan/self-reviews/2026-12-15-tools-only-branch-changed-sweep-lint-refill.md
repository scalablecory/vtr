# Self-review: mutate --only branch, rewrap --selftest-tree --changed, lint --fix refill

- Date: 2026-12-15
- Task: the three items in `plan/tools.md` under "From the rewrap selftest self-review
  (2026-12-15)"
- Branch: `worktree-agent-a3a9685fa74f7d345`; merged as `a6703acf`
- Lead's merge notes: no conflicts; plan, docs_check and deps passed. The lead asked me to
  fix the two problems I found (a 101-character line in `tools/check.py`,
  `cmd_lint --fix` leaving files open), done in `4d1fe3f8`.

## Process

The order worked: one item at a time, each with its tests, then its mutation entries,
then `--only new` before the commit. Item 1 was committed alone after its 14 entries were
killed. Items 2 and 3 shared one commit because their entries ran in one mutate run.
Committing item 2 first would have been cleaner, at the cost of a second run.

Better: before writing item 2's deletion case, find out how `git diff --name-only` reports
a deleted file whose content matches an added one. It reports a rename and lists only the
new name. The test passed for the wrong reason, and mutate showed it as a survivor
(`rewrap_mutations.json#40`). Debugging took about ten minutes: a scratch copy of the tool
and its test, plus a print to `sys.__stderr__`, because the test redirects stderr.

## Inefficiency

- Debugging survivor #40: three attempts. The first was inline Python, which the
  shell-edit hook refused because it wrote under the checkout. The second was a mutant
  oracle that printed, but mutate does not show an oracle's output. The third, a scratch
  copy, needed the tree layout because `limit_of` reads `ROOT/tools/lint/py_lint.py`.
  A mode that shows the oracle's output would have taken one step.
- `ci.sh deps` took 71 s. That was expected, and it ran once.
- Nothing else was wasted: no C++ builds, and each tool test runs in seconds.

## Rework

- Survivor #40: the fixture's deleted file had the same content as an added one, so git
  reported a rename (cause: a wrong assumption about git). Fixed by giving the fixtures
  different content.
- Survivor #41: the `merge-base` return-code check cannot be reached by a test, because
  `git diff ''` fails anyway. It stays in the spec as an expected survivor.
- A test expectation was wrong twice: the number of comment lines rewrap produced, which
  I had guessed rather than computed. Then the hint text was ungrammatical ("1 entry ...
  are"), so I reworded it.
- The lead's follow-ups (line 216, unclosed files) predate my change. I saw them and
  reported them but did not fix them in the branch. Fixing them in the branch would have
  saved a round trip.

## The work product

- `--only branch` reuses `entries_since` with a different revision. `indices_since` and
  `branch_base` sit in `cli.py`. `branch_base` takes the `ArgumentParser` to raise an
  error, which mixes concerns: a helper returning None, with the error raised at its two
  call sites, would be cleaner. Not worth changing now.
- `changed_files` in `rewrap.py` duplicates `tools/mutate/since.py`'s merge-base logic,
  and check.py has a third copy. A shared helper, `tools/gitbase.py` with
  `merge_base(rev, root)` and `changed_since(rev, root, untracked=False)`, would replace
  all three. Worth queueing in `plan/tools.md`.
- The `ci.sh` step's guard (`git rev-parse --verify main`) is in shell rather than in
  the tool. A `--changed-or-skip` flag would hold it in one tested place.
- `refill_comments` handles C++ only. If `lint --fix` ever rewrites `.py` files, the
  same hook applies.

## Scripts and tools

- `measure.py` (scratch) timed the changed-files sweep over the last N merged branches.
  It could become a `--measure-merges N` mode of the sweep, but one measurement does not
  justify it.
- `mutate.py` lacks a mode that prints a surviving mutant's oracle output, for example
  `--show-output` with `--only N`. A survivor needs the test's view, and today getting it
  means copying the tree by hand.
- `py_lint FILE` flags old long lines in a file I touched (line 216). `check.py lint` uses
  the since-HEAD mode, so lines my diff added are told apart from old ones, but plain
  `py_lint FILE` does not do that.

## Instructions

- The brief's item 2 said "(plus untracked tracked-to-be? no: tracked and
  staged/modified)". That was clear enough, but it was a question left in a brief. I
  read it as: untracked files excluded.
- `.claude/rules/tools.md` says "Tests run on fixture trees". It does not warn that git's
  rename detection changes what `diff --name-only` lists in a fixture. That belongs in
  the rule's fixture advice.
- The worker file says to file findings as unticked sub-items. For problems that predate
  the change and take one line to fix, the lead asked for a fix instead. The file could
  say: fix a trivial old defect in a file you touch, and report it.

## Recommendations

- script: `tools/gitbase.py`, a shared merge-base and changed-files helper for
  `mutate/since.py`, `rewrap.py` and `check.py`.
- script: `mutate.py --only N --show-output`, which prints a survivor's oracle output.
- rule (tools.md): in a git fixture, give a deleted file and an added file different
  content, or pass `--no-renames`, because a rename hides the deletion.
- agent: fix a one-line old defect (an overlong line, an unclosed file) in a file the
  branch touches, rather than only reporting it.
