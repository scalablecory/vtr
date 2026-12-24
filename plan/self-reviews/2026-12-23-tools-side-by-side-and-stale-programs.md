# Self-review: tool tests side by side, the checks of a commit, and stale programs

## 1. Header

- 2026-12-23. `plan/tools.md` E20, E21, E22, E23; E12 measured and left open; J1 to J7
  freed for the next batch. Brief: the lead's message for batch 7.
- Branch `tools`, from 85e001c2c, with origin/main 4ebc309fd merged in. Written before the
  merge, at the lead's request.
- The lead's notes: a test that shares something is found, not tried for; a failure stays
  readable; no stage or budget changes.

## 2. Process

- For E23 (E20 in its commits: main gave that number to another request) I first looked for what the test files share (inotify watches, and a preloaded
  library that recorded locks, ports and kills), and found nothing. Two suites side by
  side on 4 cores then found two faults in ten minutes, neither of them visible to the
  survey: a search of the process list, and an inherited ignored SIGINT. I would run the
  two suites first next time and use the survey to explain what they find.
- E22 was tried on whole builds of three presets before I trusted it. That is also how
  the failed 32-bit build of main came to light.

## 3. Inefficiency

- The SIGINT fault looked like a race. I looped the case 300 times under load, all of
  which passed, before I asked what differed between the two ways of starting it (a
  shell's background job).
- One `mutate.py` run was lost to a baseline that failed: I had run the changed test file
  alone, and its spec's oracle runs `test_mutate_*.py` together.

## 4. Rework

- **949d53d5b went in with a failing check.** I joined the commit to the check through
  `tail -3`, whose status is 0, one line after writing the tool that prevents it into my
  list. The check was right: mutate.py's own tests hashed every edited file of the
  checkout, a document among them. b3a62b5ad repairs it.
- My first repair of that read the files only when needed. It fixed one case, and the
  tests still ran in the checkout. The second gave them a repository of their own, which
  `.claude/rules/tests.md` asks for ("never on the checkout").
- E20's `test_mutate_contain.py` first got longer real limits (1, 5, 25 s) where the
  request asked for a clock or a signal; the lead's message had me do it again. The limit
  now ends when the oracle has started its processes.
- In that repository a recorded mutant survived: the test accepted any usage error, and
  another one now came first. It was seen because I reran the entries of the tests I had
  moved. 148 older entries with those two oracles were not rerun (over an hour).

## 5. The work product

- `commit_checks.py` decides by path prefixes what a check reads. A check that begins to
  read another directory must be told there; `ci.sh deps` still runs everything.
- `stale.py` sees what ninja sees. A program built with a wrong dependency list passes.
- A test that names no build target needs the whole tree up to date. None is left in a
  configured linux-gcc.

## 6. Scripts and tools

- "Which test of this file opens that document" was a scratch script (`who.py`, 20
  lines). `[FAIL] test_x.py opens Y` could name the test: the recorder knows the file only.
- `mutate.py --test FILE` also selects entries whose oracle is a glob that holds FILE.
  That is right, but `--estimate` then says "62 min to 2.5 h" with no hint which oracle
  costs it.

## 7. Instructions

Text for the skill and the worker brief, as asked:

- `.claude/agents/vtr-worker.md`, "Commits and gates", first item: "Join
  `tools/commit_checks.py` to every commit: `tools/commit_checks.py && git commit -F FILE`.
  It runs the plan, document, index, decision, Python and mutation-spec checks that the
  change needs (2 s, 11 s with a test file). Never put a pipe between a check and `&&`:
  the status is then the last command's."
- `.claude/skills/merge-worker/SKILL.md`, the checks after a merge: "`tools/commit_checks.py
  --since origin/main` before the push, in place of the single commands. `ci.sh deps`
  still runs."
- `.claude/rules/tools.md`, after "Tests run on fixture trees": "The tool tests run several
  files at a time, and beside another worker's. A test looks for a process by something no
  other run has (its PID), sets the signals that it needs, and times nothing by the wall
  clock that a loaded machine can stretch."
- `.claude/rules/tools.md`, "Reuse the full tool suite in deps": the suite takes 18 s now
  (`tools/ci/unit_tests.py`), so "rather than duplicating the same evidence" costs little.

## 8. Recommendations

- agent, skill, rule: the four texts of section 7.
- script: `unit_tests.py` names the test, not only the file, that opened a document.
- script: the hook that refuses a shell edit could refuse `check | tail && git commit`.
- code: `libraries/net/quic/src/buffers.cpp` lines 17, 26 and 43 do not compile where
  `std::uint32_t` is `unsigned long` (qemu-cortex-m); no tier of the last days built it.
