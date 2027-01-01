# Self-review: the tests of shares without a server

**Header.** 2026-12-31; phase 12r, H80 of `plan/tools/h-perf.md`; `load_shares_test`,
`running_test`, and two tests at less than half their time. Written before the merge, as
the lead asked for it in the report.

**Process.** The log of a failed run of another worktree gave the cause of the second
"looked at for 4 s" in minutes, before any code: the text shows each look with its share.
Then the order was right: measure each machine alone, then find where `shares.cpp` can be
cut from the network. It calls six functions of three headers, so a test that defines them
plays whole searches with the tool unchanged. That could have been found when the longer
look was written. Then the eight slow cases would not have been made with a server.

**Inefficiency.**

- Each machine alone and all at once took five minutes of waiting. The sum of the looks
  (1 + 1 + 1 + 1 + 1 + 4 s, and the seconds that each settles) gives the same answer on
  paper; only the question about the one process needed a run.
- The first run of the proof beside other builds had no builds: one target's name was
  wrong, and both ended after 7 s. I saw it after 90 s, by the load.

**Rework.**

- The first commit says that `check.py` knows the words for a skip. That was true for a
  test that it runs by itself and false below ctest, where each line begins with a number.
  The twelve runs at a load of 14 showed it: "12 of 12 passed", with the texts of failed
  checks in between. So the silent pass that I was to remove was still there. The test of
  the words called `known_skips` and not `check.outcome()`, which decides; it calls both
  now, in both forms.
- Three mutants without a verdict at first. Two of `running_test`'s failures quoted the
  words for a skip, and `mutate.py` read them as one. One survived since `note()` takes
  the longer look back as well when more requests came; the case for it has fewer requests
  and a larger share.

**The work product.** Nearly every case of the two tests may now be skipped on a busy
computer. That hides a real fault there until a quiet run. A mutant on a quiet computer is
still killed (11 of 11). `Crowd` has two signs: the tool's own words, and a thread that
waits more than 100 ms for its turn. I measured the second only after the limit was
written: 3 to 5 ms on a quiet computer, 15 to 85 beside two builds, in seven runs.

**Scripts and tools.**

- `check.outcome()` looks for `^SKIPPED: `, which no line below ctest has. `known_skips`
  reads both forms. They should share one pattern.
- `check.py test --repeat` ends with the first skip of a side. To show "never a failure"
  on a busy computer one wants the count of each outcome.

**Instructions.** "No programs that only burn processors" and "show it at a load of 12"
need a build that is there when one wants it. `CCACHE_DISABLE=1 check.py build --all` of
two presets with a time limit gave 8 to 15. That line could stand in the worker file.

**Recommendations.**

- script: `check.outcome()` takes the pattern of `known_skips.CASE`, with ctest's number.
- script: `--repeat` counts passed, skipped and failed runs, and goes on after a skip.
- rule (`tests.md`): a test of a tool's decision plays what it asks for through the seam
  between its files before a case with a real server is written.
- agent: the build line above, for a proof beside load.
