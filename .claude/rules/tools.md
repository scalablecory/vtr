---
paths:
  - "tools/**/*.py"
  - "tools/**/*.sh"
---

# Development tools

Tools may use third-party dependencies (`tools/README.md`); a new external program needs
a decision record (`CLAUDE.md`, "From scratch"); a stock utility of the base system that
the tool only runs (`cpio`, `setpriv`, `gcc`) does not, but prefer what the kernel or the
standard library already does. Mutation in general is `.claude/rules/tests.md`.

- **A decision cited in a tool** needs the tool in that record's Governs line: run
  `tools/decisions.py check` (under a second) before the commit, not only `ci.sh deps`.
- **A C file under `tools/`** is not formatted by `check.py lint`: run `clang-format-20
  -i` on it before its first real run (a hash of its text keys caches).

- **Reuse the full tool suite in deps.** Use focused tests during development;
  `ci.sh deps` already runs complete tool discovery. Stage new files before tracked
  source checks. A separate full discovery run before or beside deps needs a concrete
  failure investigation, rather than duplicating the same evidence. A test that reads a
  document of the tree is named in `DOCUMENT_TESTS` (`tools/ci/deps_reach.py`); the full
  run fails until it is.
- **Lint:** `tools/check.py lint` runs `tools/lint/py_lint.py` (100 characters a line).
  Run `py_lint.py FILE` before the first edit of a Python file: lines already over the
  limit are flagged once the file is touched; wrap them in a commit of their own first.
  `tools/lint/rewrap.py FILE LINE` refills a docstring or comment paragraph. After any
  change to `rewrap.py`, run `tools/lint/rewrap.py --selftest-tree` (20 to 60 s). A script
  with a `#!` line is executable (`py_lint.py` checks it).
- **Tests run on fixture trees,** never on the checkout: a mutant can widen what the tool
  writes, and a timeout's SIGKILL skips its restore. Pass every output path in a test. In
  a git fixture, give a deleted and an added file different content, or git reports a
  rename and hides the deletion.
- **Tests run side by side:** several test files at a time, and beside another worker's
  run. A test looks for a process by something no other run has (its PID), sets the
  signals that it needs, and times nothing by a wall clock that a loaded machine can
  stretch. What a thread does every few milliseconds isn't counted: the test asks for each
  step itself.
- **Import fixtures own their packages.** Isolate the search path or create a regular
  fixture package, and verify the imported origin. An installed host package must
  not mask a missing fixture module or library.
- **Cache fixtures isolate one changed input.** Establish a clean baseline before each
  change; cover an earlier variant while the final variant stays unchanged, and resolve
  relative files in the declared working directory. Check currentness after the first
  execution and after a changed input. An output path must not masquerade as an input;
  prefer a check-only mode when no artifact is needed.
- **Stage result tests reach the real caller.** Exercise a nonempty work result through
  its caller's conversion, including success, failure and unfinished work. Metadata
  selection and early-return fixtures do not prove the reporting adapter.
- **A change to `check.py` or the gate** meets a real gate of a small component before its
  first commit: a fixture tree has no tests whose names surprise it. One that makes a gate
  stricter runs what is new on every preset of that gate before it is reported. A changed
  `precheck` (`tools/early_checks.py`) meets a component with faults planted in it once,
  before and after: `tools/plant.py precheck i2s` plants a missing frame budget, a guide's
  shape, a header that does not compile alone and a capturing coroutine lambda, and says
  which were found. A tool's time is measured at two loads. A change to what counts as
  passed is tried on the kept logs of all worktrees, the old judge against the new one.
- **A limit, a cancel or a kill** of a tool is run for real, at several moments of a run,
  before its tests with stand-ins are written.
- **A tool that deletes** has a test of what it leaves, and a fresh reader twice: the second
  look is for the repairs of the first.
- **A new tool's first real result is read down to its raw log.** What looks odd in it is
  explained, or named as unexplained, without a guess at the cause. One that looks for a
  fault runs first on a tree that has it: "0 found" says nothing before. One that measures
  runs first on a program whose numbers are known, with its own cost beside them.
- **A planted fault** has its expected message written down first; look for that text, not
  for `[FAIL]`, and see in the whole log that no other check prints it. Ask the check
  itself about it before the tool that runs the check, and plant one at a time: a second
  fault can hide it.
- **A new step of the gate** has run inside a full gate, not skipped, before its item is
  ticked.
- **A check of "the change"** has a test for a merge that is not committed yet: what the
  merge brings is not its author's.
- **A count that is the difference of two looks** says what happens when one of them finds
  nothing: "0 before" credits the program with all it did since its start.
- **That a message is absent** proves something only beside a control in which the same
  command prints it.
- **A tool that selects** ends with "M of N", and names what it left out with a reason, also
  what it left out on purpose.
- **Import a tool by path** in a `tools/tests/` test
  (`importlib.util.spec_from_file_location`) when its module name could clash with
  another tool's (`tools/run.py` and `tools/ci/run.py` both import as `run`).
- **Sweep the tree in memory first:** a tool that reads or rewrites the tree's files runs
  over every tracked file in memory (writing nothing) before its fixtures are written;
  the sweep finds the cases fixtures miss. One that compiles or takes minutes is tried
  first on the component with the oddest layout, `platforms/web-host`. A parser of outside
  documents (RFCs, vendor files) runs over ten of them, of different ages, just as early.
- **A tool's mutation entries run as each test is written**, in a batch too: a second each.
- **A stand-in for a function of the tool gives all that the real one gives,** also what the
  test does not need: one that filtered more than the real one hid a mutant.
- **A runner of tests or mutants records its results** through
  `tools/ci/history/record.py` (`from_check`, `from_junit`, `from_ctest_output`,
  `Mutations`), never failing on the store, and runs a mutant's oracle with
  `VTR_HISTORY=0`. A test that drives a runner as a subprocess sets `VTR_HISTORY_DB` to a
  file of its own: in-process unit tests record nothing without it, and a subprocess would
  write into the shared store. A tool that reads the store has a test with two checkouts in
  it: the newest result of a test can come from another worker's half-written code.
- **A check that gets a wider reach** (a new directory, a new kind of file) runs over the
  whole tree before its commit.
- **Its mutation spec** (`tools/tests/<tool>_mutations.json`) runs the tool's tests under
  `mutate.py` (`--cmd`). Run new entries alone (`--only new`, `--match`, or `--only
  branch` once committed): `--since main` on a spec whose oracles share one test glob
  selects every entry.
