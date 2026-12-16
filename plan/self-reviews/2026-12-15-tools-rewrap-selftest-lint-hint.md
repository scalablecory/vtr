# Self-review: rewrap --selftest-tree and lint's refill hint

- Date: 2026-12-15
- Task: the two items in `plan/tools.md` under "From the rewrap self-review (2026-12-15)"
- Branch: `worktree-agent-a70041d6458846f4c`, work commit 776cc6f4, merge 2701f6fc
- Lead's merge notes: no conflicts; plan, docs_check and deps passed after the merge.

## Process

The order worked: read the rule and the tool first, then a prototype sweep in a scratch
script, timed and profiled before any code went into the tool. The profile showed that
one function, the C++ comment scanner, took the time, so the fix was a small jump to the
next special character, checked against the old scanner on all 1,707 C++ files before
anything was built on it. With hindsight, I would have looked for the C++ length
reporter first: I first assumed something like `source_lint` bounded lines, and it was
the clang-format dry run.

## Inefficiency

- One `--only new` run selected nothing because I had committed the WIP first ("new" is
  measured against HEAD's spec). I reset the commit and reran; about a minute lost.
- The sweep took 21 s at a load of 11 and 55 s at a load of 16, so the first timing I
  wrote into the docs had to be corrected in four places (the tool's docstring, the
  README, the rule and the plan).
- `ci.sh deps` took 89 s for a Python-only change. That was expected, but it is most of
  the wall time of a light item.

## Rework

- The first `test_check_lint` case failed because `cmd_lint` calls `os.path.relpath` on
  the paths clang-format prints, relative to the working directory; the fake had to print
  absolute paths. Cause: the test's fake did not match how the real tool prints paths.
- The py_lint test's non-docstring line was indented at module level and failed to parse.
  The fix was to write it as an ordinary assignment.
- I added a guard for deleted files in `refill_hints`, then removed it after finding that
  `changed_files` already drops them. Without that removal it would have been a
  surviving mutant.

## The work product

- `selftest_text` compares words after dropping one-word comment markers (`#`, `//`), so
  a lost `#` word goes unseen. A per-line check that strips each line's lead would close
  that gap. Not worth doing now.
- `rewrap()` still replaces paragraphs back to front with slice assignment, which grows as
  paragraphs times lines. In practice it is cheap (the profile showed no cost there).
  `fill` rebuilds `' '.join` for each word, which is quadratic in line length but bounded
  by the limit.
- `check.py` names the refill command only when the format step fails without `--fix`.
  With `--fix`, clang-format breaks long comments unevenly with no warning. Running the
  refill before clang-format in `--fix` would be better, but it changes what `--fix`
  writes, so I left it.
- The sweep is a manual step. A cheaper CI form, sweeping only the files a branch changed
  (seconds), would fit `ci.sh deps`.

## Scripts and tools

- I ran a prototype sweep and a cProfile one-liner by hand. `--selftest-tree` now covers
  the sweep. A `--profile` flag isn't worth adding.
- `mutate.py --only new` compares against HEAD, not the merge base with main. On a branch
  with a WIP commit it selects nothing, and it says only "0 of N entries selected". A hint
  in that message ("new = not in HEAD's spec; committed entries: use --since main or a
  range") would have saved the reset.

## Instructions

- The brief's "Mutation entries right after each test (`--only new`)" combined with the
  worker file's "Commit after each coherent unit" conflict: committing the unit before
  running its new entries makes `--only new` empty. Neither document says to run the
  entries before committing.
- `.claude/rules/tools.md` said "run `py_lint.py FILE`", which flags every long line in the
  file, older ones included (`check.py:216`). The lint check itself holds only added lines.
  This is fine but worth knowing.

## Recommendations

- script: `mutate.py --only new` prints why it selected nothing, and offers a selection
  against the merge base (`--only branch`).
- script: `rewrap.py --selftest-tree --changed [REV]`, a sweep of the branch's files only,
  cheap enough for `ci.sh deps`.
- code: `check.py lint --fix` refills overlong comment paragraphs with rewrap before
  clang-format, so a comment is never broken unevenly.
- agent: in vtr-worker.md, "run a unit's new mutation entries before committing it, or
  select them by index".
