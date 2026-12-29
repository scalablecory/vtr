# Scratch: `check.py done`, a finished feature's tests in ten minutes

A proposal and its measurement (2026-12-28), for the intent check. Nothing is built. The
owner's words are in `plan/rules.md`, "A finished feature waits 10 minutes at most".
Everything else here is an agent's proposal.

## Does a choice of tests find 90 %?

**For faults that a Linux test finds: yes, in 5 to 6 minutes of tests on 4 threads. For
everything that a closing gate finds: not yet, about 86 to 89 %.** What is missing has names
(below).

| What was tried | Rule | 5 min | 6 min |
|---|---|---|---|
| 6,503 planted faults in the changed lines of 159 merged features: did the test run that the mutation entry names? | random | 39 % | 43 % |
| | fastest first | 75 % | 80 % |
| | nearest first, fast ones first | 94 % | 95 % |
| | **the proposed order** (below) | **96 %** | **96 %** |
| 180 real failures from two days' records, 31 worktrees: did one of the failing tests run? | fastest first | 81 % | 83 % |
| | nearest first, fast ones first | 88 % | 89 % |
| | **the proposed order** | **94 %** | **96 %** |
| | the same, second half of the records only | 88 % | 91 % |

- **One build is not enough, three are too many.** Where a failing test ran on both, ASan
  saw all 14 that linux-gcc saw and 6 more; linux-clang saw 3 that gcc did not. ASan costs
  1.8 times as much. A quarter to 40 % of the time for the nearest tests under ASan is
  best: 88 % at 5 minutes and 90 to 92 % at 6, against 81 % with gcc alone, if gcc sees
  85 % of what its tests reach and ASan 97 %. These two shares are my assumption; the 20
  tests behind them are few.
- **Closing gates** (254 failed ones whose log names the step): 138 failed only in format,
  source rules, guides or documents, 33 only in `deps`. Tests are the smaller part.
- **Old mutation entries hardly ever find anything:** 1,766 entries that had been killed
  ran again on other code, and 4 survived. Of entries on their first run, 332 of 4,377
  survived. So the 3 minutes go to the branch's own entries.

## What the numbers do not cover

- A planted fault is not a real one, and its test was written for it: that flatters. An
  entry's own feature was left out when the rule learned which tests kill what.
- The real failures are from two days, and mostly from tests that a worker had chosen.
  The rule was picked on them; the second half is the fairer line. 20 more episodes are
  left out, because my build model did not have their tests; they count neither way.
- 984 planted faults (10 %) belong to Windows, WebAssembly and image tests and 2,070 to
  the tools' own tests. They were not simulated.
- Times are recorded ones, added up at 85 % use of 4 threads. No run has tested them.
- Not one of the faults that only a user would find is in here.

**What closing gates find and this would miss:** 13 of the 254 failed in the standalone
build alone, 5 in kvm-x86_64 tests, 4 on windows-clang for a portable library, about 7 in
tool tests inside `deps`. The last are won by running the tool tests that read a changed
file, which gives 89 %. The rest needs the standalone build, which does not fit. Its
causes are not in those logs; whoever has the next one writes it down, and a cheap check
for that cause is worth more than more minutes.

## The design

`tools/check.py done`: all changed components of the branch, committed or not. No name, no
option needed. It prints its plan, runs, and stops itself at 10 minutes, builds included.

| Minutes | What | Why in this place |
|---|---|---|
| 0 to 1½ | everything that needs no build: format, source rules, guides, documents, plan, `--check-spec`, `deps` without the tool tests | finds most of what gates found |
| to 2½ | clang-tidy, changed `.cpp` files first, then one user of each changed header; headers alone; tool tests that read a changed file | cut at its time, the rest named |
| to 7 or later | the chosen tests: linux-gcc first, then the nearest again under linux-asan | |
| the last 3 at most | the branch's mutation entries without a verdict, then the nearest old ones | time not needed goes to the tests, and is known beforehand |

**The order of tests:** (1) those that failed on this branch before; (2) frame budgets and
cost outputs of the changed components; (3) tests whose own file changed; (4) those that
killed a planted fault in a changed file; (5) the components' other tests; (6) their users.
Within each, cheap first, building counted. One test may not take most of the time. A
component whose tests exist on another preset alone (Windows, wasm, an image) runs there.

**What it prints,** for example:

    done: drive, fat: 41 of 163 tests that read the change, 14 of them also under ASan;
      12 mutation entries; 9 min 20 s likely
    ...
    [FAIL] linux-asan fat_torn_test: fat_torn_test.cpp:88: check failed: ...
    done: FAILED in 9 min 41 s: 1 test
    left out: 122 tests (users of fat: 97), linux-clang, standalone, 1,204 old entries

**Its answer** is 0 (nothing found), 1 (a fault), or 3: its time ended before the checks
without a build, a changed test or a new mutation entry had run. That is said as "not
finished", never as passed. A cold worktree gets fewer tests, and the first line says so.

**It stays honest:** each run is recorded. `done --missed` lists failures that a later
longer run found at code that `done` had passed, so the 90 % is measured again on real
faults. The experiment goes into the tree as a script that anybody can run again.

**Untouched:** `gate`, whole specs, `outer`, `last-line`, `sample`, and all of `tools/ci/`,
which this only reads. Whether `outer`'s 20 minutes become 10 is the open question to the
Linux lead in `plan/claims.md`.

## Texts that change in the same commit

- **`CLAUDE.md`, tiers:** "**Done**, 10 minutes, once, when a feature is finished:
  `tools/check.py done`. It chooses the tests nearest the change, 3 minutes of mutations
  among them, and says what it left out. **Outer** and `gate` are full checks for the
  owner and for a milestone; nobody waits for them to finish a feature."
- **`CLAUDE.md`, "Done means gated":** "`check.py done` passes before an item is ticked."
- **Worker file and `merge-worker`:** the closing gate, the closing mutation pass and the
  price rules around them (28 lines name them) give way to: "Commit, merge `origin/main`,
  `check.py done`. Repair what it finds, run the failed part, and `done` once more. The
  report quotes its last lines." The lead runs it once on the merged tree before a push.
- **`new-library`:** a new library still gets one full `gate`, started by the lead, with
  nobody waiting for it.

## Order of work, if this is wanted

1. The choice and its price, printed only (`done --plan`), compared with the true time on
   three finished branches: a small library, `fat` or `drive`, a tools batch.
2. The run, the limit and the stop, tried with a planted fault of each kind.
3. The texts, `done --missed`, and the experiment's script.
