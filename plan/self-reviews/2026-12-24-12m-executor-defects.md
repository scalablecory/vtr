# Self-review: executor-defects, the four open items of `executor`

**Header.** 2026-12-24; phase 12m, the sub-items of `executor`; branch
`executor-defects` (b0bf08ff8), merged as b9cad95fc. The lead settled a conflict in
`PLAN.md`'s generated part and accepted the cost of a lone task's yield.

## Process

- Measuring before designing was right for the yield: three variants were built and two
  dropped on their instruction counts. The measurements needed two benchmarks that did not
  exist, a pass that resumes one task and a spawn. With them in the first commit, each
  variant took one command.
- "Go through all callers of `world::wait` first" saved the batch. The plan's likely fix,
  a panic in `wait`, would have broken about 60 loops and a destructor.
- I edited tests and code of all four items before the first commit. One commit per item
  would have been possible after the first two, and easier to review.

## Inefficiency

- I ran the 426 tests of the changed headers' users on linux-clang, and then merged main,
  which changed `pool.hpp` and rebuilt all of it. The merge first, then the wide run.
- `check.py test --plan --component-set` over 33 components ran for longer than all the
  edits beside it, and its answer was not used: `affected-tests HEADER --names` had the
  list in one call. I did not know that command until I read the tool's help.
- `rewrap.py --fix` on a CHANGELOG reflowed 27 old entries, and the release check then
  missed two hazards whose names had been broken over two lines. Restored and edited
  again.

## Rework

- `rationed_pool`, 40 lines that refuse each block of each size in turn, was replaced on
  the same day by the shared `refuse_nth.hpp`. Its first version refused nothing, since a
  size with natural alignment may go to the next larger bucket; only the count of
  refusals showed that. The shared hook found one frame more in `when_any` under Clang (6,
  not 5), and tells the test whether the program was refused at all.
- A test's tasks read a flag in the frame of a main task that had ended. GCC passed, Clang
  hung. linux-asan at the test's first build would have named it.
- The example output `executor_cost` holds `sizeof(executor)`. I saw its change only in
  the wide run, not at the edit that added the member.

## The work product

- The hook in the loop, `stalled`, is found by a `requires` on the source's name for it. A
  source that misspells it gets silence. A concept in `async-io` beside
  `blocking_event_source` would say what it is; worth doing when a second source has it.
- `look_after_` is one number that says when a pass ends. It took five tries to get there,
  and its comment does not say why a flag set by `yield` is not enough (the tasks that
  were ready before must run first). Worth a sentence when the file is next open.
- Timers behind 64 and more busy tasks are as late as before. The plan has it as an item
  with its numbers; it is a question of scheduling policy, not a defect of `yield`.

## Scripts and tools

- `check.py affected-tests` prints one line of up to 9 KB, which I cut by `grep -vE` into
  a list without interop, footprint, benchmark and fuzz tests. A `--like-unit` or
  `--exclude REGEX` would save that line, and `check.py test --affected HEADER` the rest.
- `rewrap.py --fix` could leave a CHANGELOG's entries outside "Unreleased" alone.
- `readme_image.py measure --check` says that the numbers drifted, but not whose bytes they
  are. The footprint diff against the merge base answered that: 96 of 4,608.

## Instructions

- `vtr-worker.md`: "before a first full two-compiler run, merge main" is there, and I
  read it as the gate only. The run over a header's users is as costly.
- The worker brief does not name `affected-tests`; it says to "find the touched types with
  grep".

## Recommendations

- agent (vtr-worker): name `check.py affected-tests HEADER --names` where it speaks of the
  users of a changed header, and "merge main before that run".
- script: `check.py test --affected HEADER[,..] [--exclude REGEX]`.
- script: `rewrap.py --fix` skips released entries of a CHANGELOG.
- code: a concept for a blocking source that has `stalled`, with its second user.
