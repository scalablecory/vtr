# Self-review: PostgreSQL and memcached in a machine of their own on Hyper-V

- **Date:** 2026-12-30. **Task:** phase 12r, "The databases' own machine" in
  `plan/adhoc/phase-12r-details.md`. Branch `databases-machine`.
- **Merged:** 410b5de66 as d7a1cb59d.
- **The lead's notes:** no conflicts and no repairs; fifteen suite tests, the clients'
  tests with real servers, `test_install_line` and `test_hv_run` passed after it.

## Process

- **The way back in the installer was wrong from its first line.** I built, tested and
  mutated the return of the earlier runner before a security reader looked at it. What
  stands in a folder that the user can write is not to be put back by an administrator.
  Half a page of who may write what, and when, would have shown it; the reader should have
  had that page and not the finished code.
- **A machine that is shared needed its table of who waits for whom first.** The suite
  took the lock of the databases in WSL, which it did not start. No trial of mine could
  show it, since each had a folder of its own. The lead's first run beside another job
  did.
- **The contract in QEMU came late and once.** ASP.NET Core's failure showed in the first
  whole run, an hour before the hand-over. One such run for each server right after the
  first cell worked would have left time to explain it.

## Inefficiency

- **Twelve runs of the one failed case, alone,** took nine minutes and showed nothing: the
  case fails only after those before it. The five whole runs after them should have come
  first.
- **I changed the code of the wire before I knew the cause.** Lost segments and small
  windows were there and fitted, so I repaired them; two runs with nothing lost failed the
  same way. That took about half an hour. A capture of one failed call would have been
  cheaper than four variants compared by their counters.

## Rework

- The runner's log check, the installer's order, and a case for a task that may be started
  too early: all after planted faults or a reader, none after a real run.
- Three mutation entries went stale at the merge, since they quoted lines that main had
  changed too.
- **The first edits of the lock repair were made by a Python script,** against the rule. I
  saw it when I read the next rule file, read the whole diff, and went on with Edit.

## The work product

- **`place.take` uses the environment** to tell the programs that it starts where the
  databases are. It works through four kinds of start, but each new way to start one has
  to pass it on: WSLENV was forgotten, and no test on Linux can see that. One function
  that makes the environment of a child would be the better shape, with the old path's
  removal.
- The lock by the machine's name is in `place.py`. `hv_run.py` started by hand does not
  take it. It belongs into `hv_run.py`, with its next change.
- What `conformance.py` holds back in the machine is not what its relay holds back on
  Linux: a relay ends TCP on both sides, the machine's queue is inside one connection. The
  rule of counting was written for the relay. This is open.

## Scripts and tools

- `conformance.py` has no way to run one case after those before it, nor to repeat until
  it fails and keep the capture. `--until-it-fails N --capture` would have replaced five
  scratch scripts.
- `check.py done` told that a test "failed the last time" in a run that was not mine, and
  ran it first. That was right, and it named no run.

## Instructions

- "A test that failed once is run 12 times": it does not say whether alone or as it
  failed. It should say: as it failed.
- The harness of this session allows edits through the shell, and the rules of this
  repository do not. The sentence in `vtr-worker.md` says so, but `CLAUDE.md` does not.

## Recommendations

- Agent: a failure is repeated in the run in which it came, before it is run alone.
- Agent: what an administrator runs begins with a table of who can write each file at each
  step, read by somebody else before the code.
- Agent: a repair that rests on "it fits" waits until a run without the fault has passed
  where one with it failed, as often as the failure's rate asks.
- Script: `conformance.py --until-it-fails N --capture`.
- Code: one function that makes the environment of each program that the suite starts.
