# Self-review: 13h, the mutate.py package split, --quiet, classify, --stats

## 1. Header

2026-12-14. Task: the 13h item from the second tool batch's self-review (split
`tools/mutate.py` into `tools/mutate/`, then `--quiet`, the `classify()` fix,
`--check-spec --stats`, the `tests.md` line). Branch `worktree-agent-a36d5558e62cd5ec3`,
final commit `17223fc4`. The lead merged it as a fast-forward, with no conflicts or fixes.

## 2. Process

The order worked: read the tool, its tests and the spec, then write the five modules, then
the tests, then relocate the spec with a script into the scratchpad, Write it, and rerun
before any feature. If I did it again, I would write the new spec entries before the
first full rerun. A full rerun of 68 entries on the loaded machine took 9 min; the
50-entry rerun before it took a similar time. One rerun would have covered both.

## 3. Inefficiency

- Most of the wall time was spent in two full spec reruns (9 min each, load from two
  build-heavy workers). Each entry runs all 56 tests (5 to 13 s).
- Writing large files through Write after a script had computed them (the 152-line spec,
  then 18 entries) cost context: each was printed once by the script, read, and typed
  again into the tool call.

## 4. Rework

- `Edit` on `.claude/rules/tests.md` failed once: I gave the shared checkout's path, not
  the worktree's. Cause: I typed the path from CLAUDE.md's rule list.
- A stats test lacked a script-test entry, so one counting line would have survived. I
  noticed it while writing the spec entries and added the case before running them.
- Eight spec entries needed new `from` text, not only a new `file`, because the
  parameter passing changed the call text. The self-review that filed the item said the
  `from` would move unchanged.

## 5. The work product

- `Tree(root, save)` is the right replacement for the globals. `cli.main` takes `root`,
  so a test could call it in-process; none does yet. The CLI tests still spawn the tool.
- The package loader (`load()`) is repeated in four test files, 10 lines each. A shared
  helper is awkward because `python3 -m unittest tools/tests/x.py` does not put
  `tools/tests` on `sys.path`. Not worth fixing now.
- **Narrower oracles per entry: not now.** Most entries are killed by a module's own
  test file. Some are killed only through `test_mutate_cli.py`, for example the bytecode
  entry and the `--at` entry. Narrowing would bring a 9 min loaded rerun to about 3 min.
  But each narrowed oracle needs its own run to prove the kill, and a wrong guess is a
  survivor. Do it when the spec is next rerun in full, or add a `mutate.py` mode that
  finds the smallest killing test file per entry. That is the script proposed in section 6.

## 6. Scripts and tools

- A spec relocation script: input a spec, and a map from old file to the candidate new
  files. Output: each entry's new `file` (the one where its `from` occurs once), and the
  entries that match none. I wrote it twice by hand.
- `mutate.py --narrow SPEC`: for each `cmd` entry whose command lists several test
  files, find the smallest subset that still kills it, and print the proposed `cmd`.
- `--union` appends entries on one line each, not in a spec's 3-line style. A
  `--append-to`/`--union` that keeps the spec's layout would have replaced my formatting
  script.

## 7. Instructions

- The brief was clear and complete. "Keep docs_check's exit code" was useful: my second
  docs_check call piped to `tail`, so its `$?` was tail's. The first call, and
  `ci.sh deps`, kept the real exit code.
- The filing note said "the `from` text moves unchanged". That was wrong when globals
  become parameters, because 8 of the 50 changed.

## 8. Recommendations

- [script] `mutate.py --narrow` (section 6); then narrow `mutate_mutations.json`.
- [script] `--union` / `--append-to` keeping the target spec's entry layout.
- [prompt] When a split turns globals into parameters, warn that spec entries quoting
  call sites need new `from` text, not only a new `file`.
- [agent] Tell a worker to pass `--quiet` to every spec run it reads output from. It is
  in `tests.md` now; the brief template could say it too.
