# Light tools: unknown names, a moved file, a seed at another commit

- **Date:** 2027-01-01. **Task:** `check.py test` refuses an unknown name;
  `suite_check.py` split; B99; the programs of quic that didn't link for Windows; A78.
  **Branch:** `worktree-agent-ac4e9b02896a42a70`, d592befe4, merged as a0015ed9b.
- **The lead's notes:** no conflict, no fix. The round's `deps` failed in
  `test_cable_trial.py`, which the batch had not touched; its repair came with this
  review.

## Process

`done` passed at its first run, in 2 min 40 s. Each item had been tried for real before
its commit, and that is where every fault of the batch was found, none of them by a unit
test.

Two designs were written before I had looked at the one fact that they rested on:

- The header that asks for the processor's AES went into crypto's `testing/` folder. I had
  "check that check-deps accepts it" on my own list, and did it last: the programs were
  built and run on three presets first, and the commit was refused. `check.py precheck
  crypto` says it in seconds.
- `more_seeds.py --at` was built on `probe.py --at`, because I had done it so by hand
  three times. 15 mutation entries were killed against that form. Its first real run said
  "100 sources of its own": the test is a `REFUSES_NTH`, whose libraries are compiled into
  it. A link by `probe.py` would have left refused frames out, in a test that is about
  them.

## Inefficiency

- The mutation entries of `--at` ran before its first real run. Three of the 15 were then
  thrown away or written anew, and the others had been killed in code that changed.
- The lint of the changed test files ran after their edit but not before the long job that
  held it, so the one-letter name was found only when that job had ended.

## Rework

- The helper moved from crypto to `tools/testing`, in six files and three lists of CMake.
- `--at` was written twice. The second form met two more facts at its first run: at the
  older commit the test had fewer `DEPS`, and at a still older one it was not registered.
  So today's `vtr_test(...)` goes along with today's folder.
- A mutant lived since a test asked only for exit 2, which another refusal gave too. It
  asks for the words now.

## The work product

- `registered()` reads CMake with a regular expression. It knows a plain `vtr_test(NAME x
  ...)` and leaves a name that a loop makes as the old commit has it. Good enough; the
  message of a build that fails says what is missing.
- A rule that breaks while a handler still writes has no "what the client got" in its
  story. The place for that would be the harness: a function of the test that runs when a
  rule breaks, in place of a note in every good run.

## The cable's test

The failed line was "the last came at 2.23 s, before that change", at a change that was
asked for at 2.2 s. It was easy to read as "a busy PC", and upkeep had a cause on file
since 2026-12-28: a shell program that misses a short outage. That is another fault. Here
the program had seen the cable, and was listed before it: `cable_trial.py` told of a
change after `ip` had returned. An `ip` that returns 0.2 s late gave the same message 3
times of 3, and it is the tool that was wrong, for its users too: a quick program's answer
was "no such line".

So the message of a failure is read for what it says of the order of events before "busy"
is taken as its cause.

## Scripts and tools

- `tools/plan.py` or `check.py start` could print, for a new file under a library's
  `include/`, what check-deps refuses there. `precheck` has it; nothing reminds one to run
  it between `git mv` and the first build.
- A test that failed under load twice has two lines in `plan/upkeep.md` and no count. A
  third failure with another cause looked like the first.

## Instructions

- `vtr-worker.md`: "An option of a tool that no run has used yet is tried with a real
  program on the first day". For a tool of one's own it should say: before its mutation
  entries.

## Recommendations

1. **agent:** a new mode of a tool runs once for real, on the program that it was asked
   for, before its mutation entries are written.
2. **agent:** a file that is new in a library's `include/` gets `check.py precheck NAME`
   before the first build of what uses it.
3. **rule (tests.md):** a failure "under load" is first read for the order of events in
   its message; a program in front of the real one (`ip`, `ping`) that is slow before and
   after its work makes that order come at will.
4. **code:** `sim::trial` takes a function that adds to the story when a rule breaks, also
   in the middle of a run.
