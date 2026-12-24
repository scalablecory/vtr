# Self-review: header reach, the gate's move, and what a text-only deps leaves out

## 1. Header

- 2026-12-23. `plan/tools.md` A38 (19 of 36), A39 (a sample), B4, B26, C17, C19, E2;
  A40 and E20 (E23 since main's E20) filed. Brief: the lead's message for batch 6.
- Branch `tools`, from 9874eb701, with origin/main a30f99bf2 merged in. Written before the
  merge, at the lead's request.
- The lead's notes: a false skip in `ci.sh deps` costs more than the minutes it saves, so
  a mutant for each reason; 13 old findings of a widened check may be recorded, shown to
  be on main already.

## 2. Process

- B4's graph was checked against ninja's recorded dependencies on five presets before it
  was used. The two pairs it missed had one cause (a header reached through a directory
  another target adds), and after the fix it missed none of 16,382.
- E2's list of tests that read documents came from recording what each test opens, not
  from reading the tests, and the same recorder now checks the list in every full run. A
  hand-made list would have gone stale without a sign.
- The scanner fix (C19) was compared before and after over every tracked C++ file. That
  sweep, not the fixtures, showed that a requires-expression's body was the larger fault.
- B26 was counted on the real trees first. The first count said nothing was wrong while it
  could not see any image: "made by no known step" had to be printed beside it.

## 3. Inefficiency

- The reboot cost the scratch directory: `missed.py`, `samemove.py` and the document
  recorder's output existed only in `/tmp`. The numbers survived in the scratch plan.
- The A39 sample ran twice for two of its specs, because `--check --compile` had left 45
  entries unchecked for want of a built object, and its summary does not say why (A40).
- A foreground run that I expected to take two minutes was moved to the background.

## 4. Rework

- **Two commits went in with failing checks.** B4 had two stale spec entries, and C17 a
  failing `decisions.py check` and a broken `build_target_labels.py` (it loads `check.py`
  under another module name). Both times the check and the commit were joined by `;`, or
  the check was read through `tail`, whose status hides the failure. Since then every
  check is joined to the commit by `&&`.
- **A test that could not fail.** The case "a file that is not there" opened a path
  outside the checkout, so its mutant survived. The mutant for each reason found it.
- **A directory taken for a made file, and a tool for its user's output,** in B26: a
  POST_BUILD line names both. The fixture found the first; the second came from asking
  what else such a line names.
- The merge of origin/main brought back three requests that this branch had finished,
  because both sides had edited the same list.

## 5. The work product

- `tools/reach.py`, `tools/tests/build_target_labels.py` and `tools/cmake_tests.py` each
  read `build.ninja` or CTestTestfile.cmake in their own way. One module for a configured
  tree (edges, POST_BUILD outputs, tests with their commands) would serve all three. Worth
  doing when one of them changes next.
- `size_check.py` now holds 70 lines about requires-clauses for two scanners. They belong
  in a module of their own beside `cxx.py`; the size rule importing from `lint/` was the
  reason not to.
- A preset whose tree predates a CMake change is skipped in B26, so on a machine that
  seldom configures the no-OS presets the check sees linux-gcc only. The `[skip]` line
  is in the stage's log and not on the screen.

## 6. Scripts and tools

- `tools/lint/sweep_decls.py BASE`: what the scanner reads in the tree with two versions
  of itself, as lines gone and new. I wrote it by hand (`sweep.py`, `cmp.py`); every
  change to `cxx.py` needs it.
- `tools/py_split.py FILE NAME... --to NEW`: moves functions of a Python module and
  compares their syntax trees. C17 was 490 lines quoted whole in one Edit.
- `tools/commit_checks.py`: plan, docs, decisions, py_lint and `--check-spec` in one
  command with one exit status (15 s). It would have stopped both bad commits.
- A second branch in the notes: what a changed ratchet finds on a branch that is pushed
  and not merged (`origin/pi` here) was a script by hand too.

## 7. Instructions

- `.claude/rules/tests.md` line 95: "the gate's standalone step in `tools/check.py`"
  should be "the gate's standalone step in `tools/gate.py`".
- `.claude/rules/tools.md`, "Reuse the full tool suite in deps": add "A test that reads a
  document of the tree is named in `DOCUMENT_TESTS` (`tools/ci/deps_reach.py`); the full
  run fails until it is."
- `.claude/agents/vtr-worker.md` says of a documents-only item that it "builds nothing"
  and runs `docs_check.py`: `tools/ci.sh deps` now fits it too: 26 s in a clone whose
  only change was a document, with no configure, where the whole stage took 148 s.
- The brief's "never add" to a ratchet had no word for a check that begins to see old
  code. `record_files`' docstring and `tools/README.md` now have one.

## 8. Recommendations

- script: `commit_checks.py` (section 6), and the merge-worker skill naming it.
- script: A40, then the rest of A39 in parts: 6,277 C++ entries at 2 s each are about
  3.5 hours one after the other.
- script: E23, the tool tests several at a time: 148 s of `ci.sh deps` to about 55 s. It
  is the largest saving left in that stage.
- rule: the two lines of section 7.
- code: the 13 names of C19, when their components are next gated.
- agent: scratch scripts whose numbers go into a report are copied into the worker's
  scratch plan before a pause, not after the message that announces it.
