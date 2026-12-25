# 12m, a program is its tasks: the second part

- **Date:** 2026-12-25. **Task:** `callback`, `start`, `fixed_frames`, `sync`'s turns and
  `time`'s text and queue. **Plan items:** the four in
  `plan/phase-12m-apis-from-examples.md`. **Decision:** 0252.
- **Branch:** `worktree-agent-a624574611e6af3be`, merged as 53989efda without a conflict.
- **The lead's notes:** one defect, found by reading `callback.hpp`: an answer whose
  constructor throws left the task waiting for ever. Fixed after the merge in 97fd70362,
  with the same shape in the undo, which the lead's question led to.

## Process

- The calls were prototyped with the record, then written, tested and mutated in three
  commits (`coro` with `executor`, `sync`, `time`), better than the first part's one.
- I would write a table for each call before its tests: every step after "taken off the
  list", against what it can do (throw, call back, destroy the frame). `callback` has three
  such steps. Two were wrong, and a table of five lines shows both.
- The merges should have been fewer. `origin/main` moved three times, and I ran the
  footprint and the probes once for a tree that I then merged over.

## Inefficiency

- The gate of the four components ran twice in full, and exited 1 both times for `deps`
  alone: two board pages that a new dependency (`time` on `charconv`) made stale, then
  the race in `test_browser.py`. `ci.sh deps` after the commit that added the dependency
  would have shown the first.
- `test_browser.py`'s race also cost a failed commit check.
- `commit_checks.py` spent 30 to 60 s in the mutation specs at each commit.
- `check.py build` takes one preset, `footprint.py` a list of them. I gave the first a
  list and lost a run.

## Rework

- **The lost answer.** `done(value)` took the wait off the table and then made the T. My
  tests answered with `int` and `unique_ptr`, whose making cannot throw, and 77 mutants
  said nothing: a mutant changes a line that is there, and here a line was missing.
- **The undo.** `begin` had asked the source when its undo was moved into its place. A move
  that threw left the source asked and nothing to take it back. It is now made in place.
- **The channel.** All its functions are `noexcept`, so a throwing move ended the program
  without a word. It is a compile error now. `start` was right: its handler is copied
  while the task is still the caller's.
- **A test that depended on the one before it.** `coro_refused_test`'s case of a refused
  detached start failed when it ran alone. The gate runs whole binaries and passed; the
  mutation run's baseline, which filters, found it.
- **A sweep that passed without compiling.** My script gave GCC a flag of Clang's, all 493
  sources stopped at it, and the script exited 0. Its log showed it.
- `sync_dropped_0` failed on windows-clang, whose target needs flags that a bare compile
  line does not have. The tests are not registered there.
- The guides' second reader, given them without their grades, found several wrong
  statements (who wins a tie, what `spawn` returns, how long a yield waits). I had read
  each sentence with the code in mind.

## The work product

- `callback` and `exec::callback` share one wait, so one fix served both. The header has
  about 250 lines, and its `detail` types could move to `detail/` when it next grows.
- `sync_dropped.cpp` now holds a case that is no dropped result. `sync_refused` would be
  the truer name; worth it with the next such case, not now.
- An `exception_ptr` in an answer is kept until the executor's next turn. In an image that
  holds one of a core's four exception slots, which the README says only in general.
- `done.fail` wants `make_exception_ptr` for a program's own exceptions. It could take the
  exception itself; the guide has to explain that it does not.

## Scripts and tools

- `build/scratch-12m/sweep.py PRESET SECONDS HEADER...` compiles every source that
  includes the headers, alone. I used it on GCC, Clang, Windows and the images. As
  `tools/sweep.py` it must exit 1 when a source fails, and say how many it compiled.
- The comparison of object code before and after a header's change, for one scratch file
  and both compilers, answered "no cost" in two seconds, where a footprint diff takes four
  minutes. `tools/probe.py --same-code BASE_REV` could do it.
- `check.py test` could run each case of a changed test file alone once: that finds cases
  that need another one before them.

## Instructions

- `.claude/rules/code.md` has nothing on a step that can throw after something was taken
  off a list.
- `.claude/rules/errors.md`, "Conversion boundaries", says that `catch (...)` belongs
  "only at" a list of places. `callback`'s answer, a call from a source that nobody can
  throw to, is not among them. I named it in `coro`'s README and left the rule.
- `.claude/rules/tests.md` asks for exhaustion and for failing operations, not for a value
  type whose constructor or move throws. For a template over T that is the missing case.

## Recommendations

- **rule** (`code.md`): what takes a waiter off a list or a table does nothing after it
  that can throw, or turns the throw into that waiter's outcome.
- **rule** (`tests.md`): a template that stores a caller's T is tested with a T whose
  constructor throws, and one whose move does, or refuses it at compile time.
- **rule** (`errors.md`): add an answer given to a waiting task to the conversion
  boundaries.
- **agent**: run `ci.sh deps` right after the commit that adds a DEPS entry; the generated
  board pages follow from it.
- **script**: `tools/sweep.py` and `probe.py --same-code`, as above.
- **script**: `check.py build -p` takes a list, as `footprint.py` does.
- **prompt**: keep the second reader for guides, without the grades.
