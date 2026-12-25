# 12m, a program is its tasks: the first part

- **Date:** 2026-12-25. **Task:** close the frictions of `coro`, `executor`, `sync` and
  `time` that phase 12l's guides named. **Plan items:** the four in
  `plan/phase-12m-apis-from-examples.md`. **Decision:** 0252.
- **Branch:** `worktree-agent-a624574611e6af3be`. Its first three defects were merged as
  39b0fa817. This part is `run`, the literals, `when_all`, `with_scope`, `within` and the
  races. The lead asked for the review with this part, so it is written before that merge;
  the second part's review adds what the merge shows.

## Process

The record came before the code, and each call was a prototype in `build/scratch-12m`
that ran under both compilers, ASan and Windows. That order was right: the lead's six
changes to the design cost edits to prototypes of a hundred lines, not to four
components. What I would do differently is the order after the approval. I wrote the
library code of all six calls, then the tests, then the mutations, then the guides, and
committed at the end: at one time some 70 files were uncommitted, over a summary of my
context. `time`, then `coro`, then `async-io` could each have been a commit when its
tests passed.

The guides' examples should have been rewritten before the tests of the calls. They are
what the work is for, and two changes to the calls came only from them.

## Inefficiency

- The executor's examples ran on six presets, and then `contest` in `when_any.hpp` became
  simpler, so those runs did not count for the races any more.
- The mutation entries were run as three lists at the end. One survivor cost another run
  with a baseline.

## Rework

- **A test that passed for the wrong reason.** "a failure ends the race" had an
  uninterruptible second task whose value at 20 ms ended the race by itself. The mutant
  that ignored the failure survived. The test now also has a race in which nothing but
  the failure can stop the other task, at a time that only the failure explains.
- **A flag that nothing needed.** `decided_` in the race repeated what a cancel source
  already guarantees: a second request does nothing. A mutant showed it.
- `co_await` beside `&&` in the freestanding probe: the `await-operand` lint found it,
  after the probe had been built on four presets.
- The README of `time` had no Files section. It was needed from its first source on, and
  `usage.py status` said so only once the guide was ready.
- **A table with wrong sizes.** I took the frames of the new calls from what an allocator
  was asked for and subtracted one word, where the frame also stores the allocator. Two
  documents had 88 and 80 bytes for 80 and 72 until `frames.py list` read the debug
  information. It should have been the first source.
- The guide's example gave up its `when_all` without results, and `coro_frames` measured
  that example: the first gate failed on it. It measures `coro_elide_test` now. A check
  of a size should not hang on a program that is there to be read.
- **A name that a user already had.** `time::minutes` made every call of the web app's
  twin ambiguous, which has its own beside `using namespace vtr::time`. I had noted the
  risk when I wrote the function and left it to the last sweep. A `git grep` of the new
  name takes a second and belongs before the declaration.
- 0210 was cited in `executor` without its Governs line. The commit check found it.

## The work product

- `join.hpp` in `coro` and `detail/calls.hpp` in `executor` carry `when_all`, the races
  and the scope between them. That is one machinery, where the older forms are made of
  coroutines around coroutines: 4 allocations where GCC made 7.
- With Clang the older race makes 2, since its frames go into the caller. The calls take
  tasks from functions that they call themselves, which Clang does not elide. It is in
  the record as a cost.
- Two ways to say one thing now stand side by side in `when_all.hpp`, `when_any.hpp` and
  `scope.hpp`. An open plan item has the end of the older ones; until then a reader meets
  both.

## Scripts and tools

- `sweep.py PRESET SECONDS HEADER...` (scratch): a syntax-only compile of every source
  that reaches a changed header, one line for each distinct error, within a time limit.
  It answers "does this break a caller" for a header that most of the tree includes, in
  minutes and without a build of the tree. Worth a place as `tools/check.py callers`.
- `check.py test` takes no `-k`, while `build` and `gate` do.
- `frames.py list BINARY REGEX --instances` already gives what my scratch program for
  frame sizes gave, but for the allocations of a whole call.
- A background command that ends in `echo` reports exit 0 for a failed gate.

## Instructions

- "Build all items of the brief against fast, targeted tests; gates, mutations … run once,
  at the end" and "Write and run each entry right after the test it proves"
  (`.claude/rules/tests.md`) say two things. I followed the first, and the survivor and
  the needless flag came late. The second is cheaper for new code.

## Recommendations

- **Agent:** a component whose tests pass is a commit, even when the item spans several.
- **Rule** (`tests.md`): a test that something ends early compares the time at which it
  ended with the time at which anything else could have ended it.
- **Rule or agent:** say which of the two sentences on mutations holds for new code.
- **Script:** the sweep above.
- **Tool** (`usage.py status`): name a missing Files section also before a guide is done.
