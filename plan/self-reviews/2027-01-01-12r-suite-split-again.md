# Self-review: `done`'s new seeds, `suite.py` in five files, one cell again and again

## 1. Header

- **Date:** 2027-01-01. Tools alone: B67, the split of `benchmarks/suite/suite.py`, H74.
- **Branch:** `worktree-agent-ac4e9b02896a42a70`, merged as 9331a420d (final code
  0f3d27966).
- **The lead's notes:** no conflict and no repair.

## 2. Process

B67 began with a run and not with the plan's list of four programs: each built program
with a `sim::search` got ten new seeds. The list was right, and the run is what says so.
It saw 8 programs of some 28, since the others were not built here.

The split was parked for two days because it waited for "a real measurement before and
after". The file moved on meanwhile, 1,314 lines again, and the parked commit was worth
only its pattern. What stood in for that measurement took a minute to write: a script
that compares the text of each of the 54 definitions before and after. It could have been
there on the first day.

H74's real trial came after its tests and mutations. It found nothing, but it was the
first thing that showed the split at work with a real server, and it belonged before the
split's commit.

## 3. Inefficiency

- 32 mutation entries changed their path and nothing else. `mutate.py` and `done` count
  them as never run, so `done` ended NOT FINISHED twice, with 17 left. Each run of
  `suite_test` takes half a minute, so those six minutes proved what the comparison of the
  text had proved.
- `--again` was first tested inside `suite_check_test.py`, which went over its limit of
  1,500 lines; the cases moved to a file of their own ten minutes later. The size check on
  that file, before the first case, says it in a second.

## 4. Rework

- The plan said "of the 15 programs" before I had counted; a count said 8. Found before
  the commit, by asking for the number.
- A default argument `now=time.monotonic` is bound when the module loads, so a test that
  replaces the clock had no effect.
- The first message of the split said 30 entries and nine runs; it was 32 and eight.

## 5. The work product

`suite_check.py` has 999 lines of 1,000. The option went into it although its table and
its rows are two seams that were in sight: the split belonged before the option.
`--normal-priority` has never run with real programs on Windows.

## 6. Scripts and tools

- `mutate.py` could carry a verdict over when an entry's `file` changed and the text
  around its `from` did not (`move_entries.py` knows both places). It would have saved
  both of `done`'s refusals, and every pure move has them.
- The script that compares definitions (`build/moved.py`, 25 lines) would serve each split
  of a Python file: `tools/lint/moved_py.py OLD NEW...`, one line for what is lost, new,
  twice or changed.

## 7. Instructions

"Splitting a file is a commit of its own, before the change that needed it" was followed
for `suite.py` and not for `suite_check.py`, which I saw at 977 lines and went on.

## 8. Recommendations

- Tool: verdicts go with entries that only moved (`mutate.py`, `move_entries.py`).
- Tool: `moved_py.py`, as above.
- Rule: a split that is parked says what it waits for, and something that takes minutes
  stands in for a wait of days.
