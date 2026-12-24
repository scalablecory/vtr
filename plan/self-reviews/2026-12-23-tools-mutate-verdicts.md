# Self-review: mutate.py's verdicts and records (tools batch 9)

## 1. Header

- 2026-12-23. `plan/tools.md` A9, A61, A12, A13, A14, A21, A22; A31 left open with its
  numbers; J60 filed. Branch `tools`, commits edc856a08, 6325b979e, 9e384d614, 4d34e155e,
  and the merge of main cbb61f49b. Written before the lead's merge.

## 2. Process

- I read all of `tools/mutate/` before writing and settled the design of all the items at
  once, so one file format served A12 to A14. That held up.
- I should have searched the mutation spec for every line that I was about to change.
  `commit_checks.py` refused both of the first commits for stale entries: 4, then 10.
- The tests for A21 and A22 were written during a pause and could not run. Of 18, 4 failed
  at the first run, 3 of them for one cause (section 4).

## 3. Inefficiency

- The 10 stale entries took over 3 minutes to rerun, because several have the oracle
  `test_mutate_*.py`, every file of the suite, where one file would do (A20 asks for this).
  The same glob made `--test tools/tests/test_mutate_held.py` select 130 entries, 42 to 116
  minutes; I named my 30 by index instead.
- `tools/README.md`'s row for `mutate.py` is one line of over 10,000 characters. Reading it
  to edit it cost more context than any source file of the batch.

## 4. Rework

- The check for other changed files named the run's own verdict file, where git does not
  ignore the save directory. My first test failed on it, and I took it for a fault of the
  fixture and gave that a `.gitignore`. `ci.sh deps` then failed in three cases of
  `test_mutate_since.py`, and only then did I repair the tool. I had also not run that file
  before the merge.
- An Edit whose `old_string` ended in a space lost it, and the source read `left= sum(`. No
  test and no lint sees that; a stale mutation entry did.
- Two mutants were `[INVALID]` because a test let `[REFUSED]` through to its output, and one
  because a wait of 30 s in the test was longer than the mutant's limit of 21 s.
- A fake `python3` in `test_ci_sh.py` printed ctest lines for any script; `ci.sh` now calls
  a second one.

## 5. The work product

- `settled`, `file_ids` and `failed_groups` are in `cli.py`, which is over 750 lines and
  does selection, running and reporting. Splitting off the selection would be the next
  move; not worth doing alone.
- A21 covers the commands, not `cmake` itself. A run that starts while a build is already
  going is still possible; the build would have to hold a shared lock to stop it.
- A spec records no reason for a kill, so whether an old kill was a signal cannot be told.
  The verdict file has no output for a kill either.

## 6. Scripts and tools

- `--rerun-failed` was used on this batch's own two failures, and did what I had done by
  hand with `--only`. It cannot be joined with `--append-to`, which I then wanted.
- `mutate.py --quotes FILE`, or A16's `--touching`: the entries that quote a file, by line,
  before an edit. It would have saved the two refused commits.

## 7. Instructions

- The lead's message said that a mutant which hangs until its limit "stays a kill".
  `.claude/rules/tests.md` has "a hang counts as invalid, not killed", and the tool did
  that; the lead confirmed it.
- `.claude/rules/tests.md`, "Running", "After a run, rebuild before running a test by
  hand": the run says so now. Also new there: "`--rerun-failed` runs what did not pass in
  the last run; `--show-output` prints a survivor's output; exit 4 is a pass but for
  entries whose oracle skips on this machine."
- `.claude/agents/vtr-worker.md`, "while one runs, edit no source and build no preset in
  this tree (`readme_image.py --build` and `footprint.py` build too)": a build is refused
  now; an edit and `lint --fix` are not.
- The hook `tools/hooks/no_shell_edits.py` refused inline Python that wrote only to `/tmp`,
  because its text held repository paths as data. The Write tool did it.

## 8. Recommendations

- rule: the three sentences of section 7 for `.claude/rules/tests.md`.
- script: A16 first among what is left in bucket A; then A20 for the entries whose oracle
  is `test_mutate_*.py`.
- script: `--rerun-failed` with `--append-to`.
- code: J60, one helper for the hello-web tests' temporary directories.
- prompt: a failure in a new test's fixture is a question about the tool first.
