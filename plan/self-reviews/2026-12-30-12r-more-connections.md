# Self-review: a share is asked with more connections before it is called not reached

- **Date:** 2026-12-30. **Task:** phase 12r, message 156: the load tool asks a server that
  only waited with up to 512 connections, Windows' normal priority for the shares, and an
  item for "had work and no processor". Branch `image-shares`.
- **Merged:** 1e0ed3c54 as 5d60da880.
- **The lead's notes:** conflicts in `PLAN.md` and `mutations.json`, both solved by the
  tools; 955 entries, 0 problems. It is on origin/main. The shares of the real servers on
  Windows, for which it was made, had not been told to me when this was written.

## Process

- **I should have looked at the first row that took 512 connections, not written it into
  the test.** The case came out with `[8, 512]` where a plain sum says 128. I found why (a
  look without a warm-up counts the time in which its connections open), wrote that beside
  an assertion that accepts both, and reported it as a property. The lead asked for the
  repair in the next message, and it is one `std::max`. An answer that a sum refutes is a
  finding about the code, not a tolerance of the test.
- **That flaw was in the runs that matter.** `suite_check.py` passes `--warm-up 0` for
  every server that is a program, so the rows for which the feature was made would have
  named 512 often. I had called it a matter of the test's settings.
- **What was right:** one rule in the load tool for all servers and platforms. `suite.py`
  and `suite_check.py` read the number and decide nothing.

## Inefficiency

- The first build failed on a name: `load::most_connections` was there already, as a
  struct in `system.hpp`. One grep would have shown it.
- `main.cpp` grew from 943 to 991 of its 1,000 lines. The split should have been the first
  commit of that batch, as the brief for workers says; it was a batch of its own after it.

## Rework

- **A new case that always skipped passed for tested.** The shared `skip_when_crowded()`
  also skips when only the load tool stood in line, which it nearly always does here. The
  run said OK. Only a mutant that survived (its "survived" was the first sign) led to the
  `skipped=1`. After the repair the case showed two more faults at once: the 512, and a
  pattern with a `%` that was used as a format.
- One mutant had the same effect as the code from 32 connections on. It is out.
- 14 tests of `suite_check.py` failed since each cell got an empty note. Now a note is
  kept only when it says something.
- I took a done line out of the phase file to gain room, and put it back;
  `plan.py settle` is the way.
- A sentence in the plan said that the low priority held vtr at 50 %. It rests on one pair
  of runs, and says so now.

## The work product

- `rate_for()` calls itself after more connections were found. It ends, since `tried` only
  grows, but the reader has to work that out. A loop over "search, then more connections"
  in `measure_shares()` would be plainer. Not worth it alone.
- The two looks at full load (`measure_shares()`, and the second one in `rate_for()`) are
  still measured from their start on without a warm-up. For them it only makes the search
  begin a little lower, and nothing is decided by it that is not looked at again.
- The case that times a look is a stand-in for the better question, whether the share is
  right. `plain_server` answers its connections in step when they are many: with 300 ms of
  delay and 6 ms of work it is at 70 %, however long one waits before measuring. So it
  cannot show the fault by its share each time.

## Scripts and tools

- `check.py test NAME` prints "100% tests passed" for a Python test of which cases
  skipped. It knows CTest's skips of whole tests, not unittest's. It should print
  "N case(s) skipped" with their names, from unittest's `skipped=N`. It would have shown
  the case that never ran at its first run, and not when a mutant survived.
- Moving 700 lines between C++ sources has no tool: `split_header.py` is for headers, and
  the rules leave only Write, so I wrote all the lines again and compared them with the
  old file, sorted. `move_entries.py` then moved 14 mutation entries in a second. A
  `tools/lint/move_lines.py FILE FIRST-LAST TO` would save the writing. Such a split comes
  up in every second batch.

## Instructions

- "A `[SURVIVED]` test does not test the behaviour" held. What is missing beside it: a new
  case that skips has not run, whatever the last line says.
- The brief for workers says that `main` means `origin/main`. When the lead says "merged
  as X; its round runs now", X is on no remote yet, and a branch from `origin/main` lacks
  the batch it is to repair. I noticed only when the function to move was not there.

## Recommendations

- **Script:** `check.py test` prints the number and the names of skipped unittest cases.
- **Script:** a tool that moves a range of lines from one source to another.
- **Rule** (`tests.md`): "A new case is seen to run, not only to pass: look for `skipped`
  in its first run." And: "An assertion that accepts two answers says why the second one
  is right, not only how it comes about."
- **Agent** (`vtr-worker.md`): work on a batch that is merged and not pushed begins at the
  merge commit that the lead names.
