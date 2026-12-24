# Self-review: the firmware mailbox's one bound

- Date: 2026-12-23. Phase 13f, under BSF-08: "That wait spins the single core".
- Branch `pi`, commit 8bf6a5734. Reviewed before the merge into main, so it holds no merge
  notes.

## Process

- The callers were read before anything was designed, and that decided the item: all five
  run before an executor exists or in a program without one. The item had asked for a wait
  driven by the executor, which nothing would have used. The question "who calls this, and
  what runs beside it" belongs in an item before its remedy.
- The time without a clock is itself a clock that moves on at each reading (`poll_clock`),
  so there is one code path, and the tests move time instead of counting ten million looks.

## Inefficiency

- The three waits were given bounds in two earlier batches, one after the other. Each time
  I looked at the loop in question, not at the longest time a whole request can take.
- The default clock's tests still make ten million looks each, 0.5 s in all. One case
  needs that; the others could move to the test's clock.

## Rework

- The first version checked the time twice before sending. The second check made the first
  one's mutant survive by construction, so I folded them before running it.
- The formatter and the lint found four short names in the new test code. Running the lint
  on the test file before writing the mutation entries is in the brief; I did it in time.

## The work product

- A mailbox call grew by 236 to 408 bytes in the images that make one, none in one that
  does not. Most of it is the wait in `begin()`, now out of line.
- `firmware` has its clock as a template argument with a default. A program that has a
  clock and forgets to give it gets the coarser bound silently. That is acceptable for
  start-up; a form for live work should require the clock.

## Scripts and tools

- `footprint.py diff --base REV` against the branch's own last commit shows one change
  alone; the default, against main, mixes in the earlier batches of a branch not merged yet.

## Instructions

- "If the interface changes for callers, convert them all" and the list of files that are
  off limits met in `examples/web-app/rpi.cpp`; the brief's exception named only
  `platforms/web-host/`, so I converted it.

## Recommendations

- rule: a wait's bound is stated for the whole call, and a test measures the whole call.
- agent: for a branch with unmerged batches, `footprint.py diff --base` its last commit.
- skill: an item that asks for an asynchronous form names the caller that needs it.
