# Self-review: `check.py done`, a finished feature's tests in ten minutes

- **Date:** 2026-12-28. **Plan item:** `plan/tools.md` N182.
- **Branch:** `worktree-agent-a4bfb11ae450d5f02`, first report at 3474d9da0; then the
  lead's three small things and what they turned up.
- **The lead's notes:** merges 3474d9da0 with nothing changed but the notes for the Linux
  lead. Not said yet: what its first use on somebody else's feature did.

## The lead's question: what of `done.py` would nobody miss?

I expected 260 lines and reported 449. It has 469 now, so the answer in numbers is: little.

**Taken out:**

- The ten "witnesses", tests of others that only call a changed script of `tools/`. The
  closing run took ten footprint tests for them that could not have told anything: the
  script's own tests run first. They are counted in the last lines instead.
- The line that told how many tests fit after the first checks.

**Put in since, 20 lines more than that:** new seeds by a test's time, the runs of an
amended commit, a test's last result at these inputs.

**What I looked at and left:**

- The price of the mutation entries (some 10 lines). Without it every branch with one entry
  gives up three minutes of its tests.
- Other presets for a file that no linux-gcc test reads (some 8). Without them a change for
  Windows alone runs no test at all.
- The features of several branches in one merge (3). If merges are always pushed one by
  one, it can go.

**Why the estimate was wrong:** it counted the choice, which `ci.sh sample` has already,
and not the rest: the allowance over several runs, the stop, what is said at the end. Those
are more than half of the file.

## Process

- **The trials with a planted fault found what 35 unit tests and 33 mutation entries did
  not:** a repair had 11 s left for tests, ran none of 263, and noted the test that had
  failed as left out for good. I had tested the allowance and the choice, each alone. The
  second run after a failure is the common case, and should have been the first real run.
- **I planted the fault well and the repair badly.** My "repair" was a trailing comment,
  which the format check refuses, so the third run failed for a reason of its own, and I
  had to tell the two apart.
- **The page before the code was too long.** The first design had a comparison with long
  runs and a share of faults found; the owner had never asked for it. The rule of
  `INTENT.md` would have said so: a rough figure in a sentence is no requirement.

## Rework

- **The history is shared by all checkouts, and I read "the last result" as mine.** Another
  worker's failure at its own files, 40 s after my pass, made my test run again; the
  opposite, its pass over my failure, would have been a false "passed". It was seen only
  because the output of the eighth run named two tests as failed that the seventh had
  passed. No test had two checkouts in it.
- **`lint` over `benchmarks/`:** I looked at `.cpp`, `.hpp` and `.py` by hand and called it
  clean. The check reads `.c` too, and `done` found the one there. `source_lint.py --all`
  (17 s) after widening a check's reach would have found it before the commit.
- Two Edits lost a space at the end of a string. Both were seen before the commit.

## Inefficiency

- The commit checks run 60 to 90 s of tool tests for each change of `tools/`, and `done`
  runs them again: six commits, six times. `merge.py check` could take the pass that the
  commit made on the same files.
- The checks without a build are most of a run on tools (about 90 s of 1 min 54 s), and
  the tool tests most of that.

## The work product

- **Not shown:** a finished library feature whose header many include. All real runs were
  of tools, `fat` with a planted fault, and the small load tool.
- **A weak place:** a test that was left out stays out until its inputs change. The feature
  is pushed, and only `ci.sh sample` or a full suite comes back to it.
- **Another:** what `done` reads of a test's inputs is right only as far as the build tree
  is. `CMakeLists.txt` is told as read by no known test, though it can break any of them.

## Recommendations

- **Script:** `merge.py check` skips the tool tests that a commit passed on the same files.
- **Rule (`tools.md`):** a tool that reads the shared history has a test with two
  checkouts in it.
- **Rule (`tools.md`):** a check that gets a wider reach runs over the whole tree before
  its commit.
- **Prompt:** the lead's "tell me the lines that you expect" was useful. Ask at the first
  commit too, when the number is known and something can still be left away.
- **Code:** after five to ten features, read `done.jsonl` once: which ran over, what was
  left out, and whether a later run found something there.
