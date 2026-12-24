# Self-review: a lost signal, directories that go, and a gate that reuses deps

## 1. Header

- 2026-12-23. `plan/tools.md` J22, E60, J60, C8, C9, B9, B10, A18, D13 and D28. Brief: the
  lead's message for batch 11, the last seven of my own choice.
- Branch `tools`, from 5599e8fbd; main at aa98559f7 merged. Written before the lead's
  merge, at the lead's request.
- The lead's notes: bound J22 on the event, not on time; choose by what saves a worker the
  most often.

## 2. Process

- J22's text blamed the host and the load. Reading the test first showed that no host runs
  in it: a Python stand-in does, and it could lose the signal. A library that holds
  `pause()` up for 50 ms made the failure happen each time with the reported words. That
  took minutes, and settled what reruns under load could only have made likely.
- J60 asked about killed runs. Counting what lay in `/tmp` before writing anything showed
  that runs which pass left most of it.
- For C9, a table of every component against the presets that register a test of it came
  before the code: it found the eight Windows components and `storage-demo`, which the
  request did not name, and that no other component's presets would change.

## 3. Inefficiency

- J22's statistics (some 25,000 runs of the stand-in) added little once the failure could
  be made at will.
- Five edits of `footprint.py` made seven mutation entries stale. I looked for the entries
  that quote its lines after the edits, not before.

## 4. Rework

- J60 broke `test_hello_lab.py`, which replaces `hello_lab.tempfile`. I had run the real
  network tests and not looked for tests of the lab itself. E60's check, written an hour
  later, found it on its first run: the case that E60 was filed for.
- `deps_passed.py` first copied git's index without its time. Git then trusted a file
  edited in the same instant as the index, so an edit could have kept a pass. One of five
  repeats of its test failed; a single green run would have let it through. The case now
  has a test that does not depend on timing.
- That test's first form let its mutant live: git marks such entries itself when it
  writes the index. The mutant showed it.
- `cmd_list` had a loop variable named like the one a nested function read, so `--exact`
  matched against the last component. Its test found it.
- J61's first text said that the other scripts leave their directory on every run. I had
  not looked, and reworded it before the second commit.

## 5. The work product

- C8's state leaves out two things: ignored files that a tool test reads, and programs on
  PATH. A pass counts for a day at most for that reason. `tools/ci/run.py` still runs deps
  in every tier, since the list of stages is not mine to change.
- E60 finds a test by the names in its text. For a changed `tools/check.py` it runs 62
  files (13 s); a test that reaches a tool only through another one is left to deps.
- C9 leaves the choice by directory name in place, and asks the CMake files only whether
  it holds. Dropping the names would add the host tests of `rpi-3b` to its gate.
- `check.py` grew by about 90 lines, to some 1,860. `list` would read as a file of its own.
- Four test files replace `deps_passed.passed`, or a pass in the checkout would change
  what they see. A new test of `cmd_gate` has to do the same.

## 6. Scripts and tools

- "Which mutation entries quote the lines I am about to change" (A16's request) was missed
  again: `mutate.py --quotes FILE:A-B` would have saved one round here.
- `mutate.py --only new` without a spec reran the ten rewritten entries in one call, the
  first use of A18.

## 7. Instructions

- `.claude/agents/vtr-worker.md`: "(a hyphenated component's tests use underscores and are
  not found: read its `CMakeLists.txt`)" is no longer true (B10).
- The same file could name `check.py list --tests NAME` where it asks for a component's
  tests, and say that a gate straight after `ci.sh deps` does not repeat it.

## 8. Recommendations

- agent: drop the line on hyphenated components; name `list --tests`.
- rule (`tests.md`): a stand-in process that waits for a signal blocks it from its start
  and uses `sigwait`; a handler with `pause()` can lose it.
- rule (`tests.md`): a test's temporary directory comes from `tools/netns/run_dir.py`.
- script: J61, and A16.
- code: `check.py list` in a file of its own.
