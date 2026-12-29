# Scratch: `check.py done`, a finished feature's tests in ten minutes

A proposal and its measurement (2026-12-28), for the intent check. Nothing is built. The
owner's words are in `plan/rules.md`, "A finished feature waits 10 minutes at most".
Everything else here is an agent's proposal.

## Does a choice of tests find 90 %?

**For faults that a Linux test finds: yes, in 4 to 5 minutes of tests on 4 threads, though
83 to 88 % is the fairest line for real ones. For everything that a closing gate finds: not
yet, about 86 to 89 %.** What is missing has names (below).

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

- The proposed order is simulated here without its step (1), what failed on this branch
  before. With it the second half gives 93 % at 5 minutes, but that is partly circular: a
  worker who repairs a test runs it again.
- **A second compiler finds little.** Where a failing test ran on both, ASan saw all 14
  that linux-gcc saw and 6 more, of which 2 were only too slow for their limit;
  linux-clang saw 3 that gcc did not. ASan costs 1.8 times as much.
- **Closing gates** (254 failed ones whose log names the step): 138 failed only in format,
  source rules, guides or documents, 33 only in `deps`. Tests are the smaller part.
- **Old mutation entries hardly ever find anything:** 1,766 entries that had been killed
  ran again on other code, and 4 survived. Of entries on their first run, 332 of 4,377
  survived. So the 3 minutes go to the branch's own entries.

## Second measurement: what the self-reviews say found real faults

From the 305 self-reviews since 2026-12-20 and that of DNS over TLS. A search for words
picked 135 sentences about a machine's look, which I read and counted; one event is one
batch in which that look was the first to see a fault of a library, an image or an
example, not of a test.

| Look | Batches in which it found one | Batches that name it as finding nothing | Its price |
|---|---|---|---|
| building or testing the users | 7 | 0 | 1 s a source on 4 threads |
| fuzzing a changed parser | 5 | 3 | 60 s each, and minutes for its first build |
| more seeds of a test that has some | 4 | 4 | 15 to 20 s |
| the 32-bit probe | 4 | 0 | 10 s |
| windows-clang, for a portable library | 3 | 1 | a cold build |
| clang-tidy | 1 or 2 | 1 | 20 to 190 s |
| linux-asan | 0 (3 of tests) | 1 | 1.8 times linux-gcc |
| the standalone build | 1 (1 of a test) | 0 | 100 s and more |

- Of 19 seed loops run with 300 seeds in place of their 2 to 16, 5 broke; at least one was
  a fault that a user meets (`net-config` on a lossy cable). Two tests' own seeds had
  passed on every compiler.
- Reviews seldom say what found nothing, so the third column is too low. ASan may look
  poor because memory faults are caught earlier, in a worker's own loop.
- **Readers found more than all of these together,** and no test had failed for it. Ten
  minutes at the end do not take their place.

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
| 0 to 1½ | everything that needs no or hardly any build: format, source rules, guides, documents, plan, `--check-spec`, `deps` without the tool tests, headers alone, the 32-bit probe; tool tests that read a changed file | finds most of what gates found |
| ¾ at most | the users compiled (syntax only), when a public header changed; nearest first | 7 real faults |
| 3½ to 5 | the chosen tests on linux-gcc | |
| ½ | seeds that never ran, for the seed loops in tests that the change touches | 4 real faults |
| ½ | ASan, for tests whose own file changed; clang-tidy, for changed `.cpp` files not yet looked at | the least for its time; the first to go when time is short |
| the last 3 at most | the branch's mutation entries without a verdict, then the nearest old ones | time not needed goes to the tests, and is known beforehand |

Not in it, by price: fuzzing. Its first build takes minutes, so it stays where the worker
file has it, at a parser's first commit. The run names a changed parser whose target was
not fuzzed since. With tests at 4 minutes the first table reads 95 % of planted faults, and
92 % of real ones (83 % in the second half).

**The order of tests:** (1) those that failed on this branch before; (2) frame budgets and
cost outputs of the changed components; (3) tests whose own file changed; (4) those that
killed a planted fault in a changed file; (5) the components' other tests; (6) their users.
Within each, cheap first, building counted. One test may not take most of the time. A
component whose tests exist on another preset alone (Windows, wasm, an image) runs there.

**What it prints,** for example:

    done: drive, fat: 41 of 163 tests that read the change, 3 of them also under ASan;
      58 of 97 users compiled; 1,900 new seeds of 2 tests; 12 mutation entries;
      9 min 20 s likely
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
