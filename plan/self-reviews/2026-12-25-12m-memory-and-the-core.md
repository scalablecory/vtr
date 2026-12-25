# Self-review: 12m batch 1, memory and the core

- Date: 2026-12-25. Task: the calls that the guides of `core`, `random`, `telemetry`,
  `allocators`, `gheap` and `buffer` asked for, and a ready heap on Windows (decision
  0256). Plan items: those six and `gheap-windows` in
  `plan/phase-12m-apis-from-examples.md`. `random`, `telemetry`, `allocators` and `buffer`
  are ticked, the others stay open.
- Branch `worktree-agent-ac040a06bf1eb9b0a`, reported at `28ebcc82f`, merged as
  `f78de838e`.
- The lead's merge notes: no conflict but the generated ones; no change to the code. The
  outer tier and two boots were still to run when this was written.

Times are local, from `tools/sessions/stats.py --waits` and the commits. Building took
from 06:56 to 09:56. What is marked as a guess was not measured.

## Process

- **The three hours.** Waits of 15 seconds and more were 112 minutes of the 180:

  | | waits | what was done |
  |---|---:|---|
  | 06:56 to 08:00 | 29 min | core, random, telemetry, allocators: written, tested, read, committed |
  | 08:00 to 08:59 | 31 min | gheap with Windows, buffer |
  | 08:59 to 09:56 | 53 min | the end: nothing new was built |

  The last hour in order: deps, boards, footprints (4.2), deps again (2.1), mutations
  (11.1), dependents (4.5), the gate that failed (12.1), the gate again with the boots
  (11.9).
- **What would have halved it.** Not less code: the end. (1) `precheck` and the standalone
  step for each component at its commit, seconds each, would have left one closing gate in
  place of two (12 minutes). (2) Most of the 11 minutes of closing mutations ran entries
  that had been killed at their own writing. For `core`, `random` and `telemetry` nothing
  had changed since. `--only branch` runs all the same; `--since origin/main` with
  `--skip-proven` selected all of them too, because main's merge changed their inputs. (3)
  The mutations and the dependents ran one after the other. Host builds are refused while
  `mutate.py` holds a mutant, so a second worktree at the same commit is the way to run
  both. Together some 25 of the 53 minutes (a guess). The rest of a half would have to
  come from the middle: `gheap` and `buffer` were each written twice, before and after
  their reader.
- **Readers.** Each guide had one, and `buffer` two. They found what tests did not:
  providers used by two threads, a refusal while the cache was full, the order in which
  a lease gives back, `static_storage` in a vector, counts cut to 32 bits. Your third
  message said to send them the header before the guide is written. For `buffer` it came
  too late, and its guide, README and mutation entries were written twice.
- The second reader was asked to construct the program that goes wrong, compile it and run
  it under a sanitizer. That one instruction made the difference: the first four findings
  each came with a program. I would write it into every reader's brief.
- Reporting core, random and telemetry at three hours was in the brief. At 09:47 the last
  gate was running, so I waited for it. `core`, `random` and `telemetry` were committed by
  07:40, but two of them still held a fault that only the whole gate shows (below).

## The three faults that the closing gate found

| Fault | Committed | Shown in time by |
|---|---|---|
| `core_raise_footprint` failed without optimization: the copy of `raise` in `core_raise_probe.cpp` was not `raise`'s text | 07:07 | `check.py gate core --only standalone`: it built in 1.4 s and its tests ran in 1.1 s |
| `telemetry_refused.cpp` had no `compiler-contract` label | 07:40 | `check.py precheck telemetry` |
| `gheap_linux_first` printed 388 in place of 392 MiB on a busy machine | 08:59 | running it under load: `check.py test gheap_linux_first_runs --repeat 5 --load 16`, or 40 at once, which took seconds |

- The first two are one mistake. I ran `gate NAME --only release,lint` after each commit
  and took it for the cheap half of the gate. `precheck` is not in it, and neither is
  `standalone`. The worker file names `precheck` for "before the first gate"; I read my
  partial gates as not being that.
- The third came from my own change: large blocks now give memory back after a second. I
  reran `gheap`'s tests after it, not the example programs of `gheap-linux`, which use the
  same store. They would have passed on an idle machine, as they did on two of three
  presets in the gate. A change to when memory goes back needs its users' examples run
  under load.

## The mutations of gheap

- **Three survivors by design of 216.** One is mine: without `pages_in`'s check of a run's
  length, the loop's own check reads one place past a table and finds a zero there. That
  is a weak reason, since the zero is luck. A canary behind the table in the test, or a
  table that says its own size, would kill it. The other two are older: a sweep that has
  always been enough, and a heap that asks its provider once too often.
- **What makes 216 entries take 15 to 44 minutes is compiling, not testing.** Of the 41
  entries with `gheap_store_test`, one took 3.5 s on average and the test itself 0.5 s.
  `gheap_hardening_test` runs in 0.1 s, `gheap_heap_test` in 1.2, `gheap_retention_test`
  in 2.2. The library is headers alone, 80 of the 216 entries are in `heap_impl.hpp`, and
  each mutant compiles a whole test file anew. Before that, each is compiled once more,
  for its syntax only: 2.5 to 3 s. One mutant runs at a time, because it is written into
  the tree.
- **What to do,** in this order:
  1. Leave out the syntax pass where the oracle's build compiles the same file next. It
     finds an entry that does not compile early, and costs about as much as the run.
     That is worth it for new entries, not for old ones.
  2. Run mutants side by side. A header-only library allows it without a copy of the tree:
     the changed header goes into a directory of its own in front of the include path, the
     test file is compiled by its own command from ninja's list, and linked to a name of
     its own. Four at once would make it about a quarter (a guess).
  3. `--since` selected 199 of the 216 for "build": any input of the test had changed. For
     a header-only library that is every change. It should tell an entry whose function or
     test changed from one that only shares a file.
  4. Fewer entries: 40 for the hardening's checks are many of one kind. One table-driven
     mutant for each check, not for each caller, would do. I have not read them all.

## Rework

- **`git add` while `mutate.py` held a mutant** put `mask & 0` in place of `mask` into the
  index. I saw it in the next `git diff` and staged again after the run. The worker file
  says to edit nothing then; staging is not an edit, and nothing refuses it. A commit at
  that moment would have carried a mutant.
- **The order in which a lease gives back** was written in three shapes, and measured on
  `hello_web`: +448, +992 and +3,248 bytes. The later change of the counts to
  `std::size_t` made it 656 fewer. So the number that chose the shape was noise of the
  inliner. I did not measure the three again.
- **0256 was edited after each measurement** (+448, −688, −656), and what is in it (−656
  and −2,048) is again not what the last merge gives (−624 and −4,096). A record should
  give the order of size and the date, not a number that the next merge changes.
- `freestanding_link_probe` is no test's name; the brief and I both used it. It is a
  target, and the tests are `_no_gc` and `_qemu`. It cost one run.
- `memory_probe.cpp` named the wrong lock policy for the presets with several processors.
  It built on two 32-bit presets and failed on kvm-x86_64.
- The guide of `gheap` told the reader how large an array to give it, and was wrong for
  blocks above 1 MiB. A reader measured it.

## The work product

- **Would I still build `line_reader`, with no user in the tree? Not in this batch.** The
  12m item asked for it because the guide failed twice to write one on a `chain`. The
  cheaper answer was the sentence that the guide now has for other input of strangers:
  copy each packet behind the last into one lease. I would have shown that in ten lines,
  and left the class until something here reads lines from a peer.
  - Now that it is there I would keep it. It is 114 lines, `hello_web` does not pay for
    it, and it answers a question that people get wrong: the same lines and refusals
    however the packets are cut, with an exact limit. The libraries are meant to be used
    alone, so a user outside the tree counts too.
  - What it cost is proof: about 230 lines of test, reference and fuzz target, ten of the
    buffer's mutation entries, and two findings of a reader.
  - I looked for a first user. `nmea`'s framer reads raw serial bytes, needs `$`, a
    checksum and no lease. The HAT's `commands.hpp` is nearest: it reads lines by hand
    into a buffer of its own, but starts each at a `$`. Neither gets simpler. If M6 ends
    without a user, it should be judged again.
- **`share` and `chain`** I would not write today either. `share` has a planned use
  (decision 0053 item 9). `chain` has none, and its guide spends a paragraph on when not
  to use it. If one of the three goes, it should be `chain`.
- **`pages_in`** belongs in `allocators`, beside `span_provider`, which it corrects. I put
  it in `gheap` because the need came up there. It would be better to make `span_provider`
  join neighbours, or to say in its name that it does not. Worth an item, not a hurry.
- **`error_list`** saves a library two functions and an object, and loses the compiler's
  finding of a missing code. The guide says so. `core`'s own item is open for that reason.

## Scripts and tools

- **`check.py gate NAME --only early`**: precheck, lint, release and standalone, for after
  a component's commit, with one line for each step. It would have shown two of the three
  faults at 07:07 and 07:40, and saved the second closing gate.
- **`git add` guard**: `commit_checks.py`, or the hook on `git`, refuses while
  `build/mutate/lock` is held.
- **`mutate.py`**: the two changes above (no second compile, mutants side by side), and
  `--only branch --skip-proven` that goes by the entry's own function and test.
- **`check.py test --plan`** could print the example programs of components that link the
  changed one: `gheap_linux_first_runs` was three directories away from what I changed.
- My own `t.sh` (tests on several presets, short output) and `fp.sh` (a footprint diff in
  eight lines, its base kept) were run 12 and 4 times. `check.py test -p A,B,C` running
  the presets side by side, and `footprint.py diff --short`, would replace them.

## Instructions

- "Before the first gate, `check.py precheck NAME`" (worker file): say "after a
  component's first commit", and that `--only release,lint` does not contain it.
- "One writer per tree ... edit no source": add "and stage nothing".
- "If the batch passes some three hours, report core, random and telemetry first" does not
  fit a worker whose report ends its run. A tag that the lead may merge at any time, set
  after each component's early gate, would.
- The usage-guide skill has readers check statements. Add: "construct the program that
  goes wrong, and run it under a sanitizer".

## Recommendations

1. **script**: `gate --only early`, as above.
2. **script**: `mutate.py` without the second compile for proven entries, then several
   mutants at once for libraries of headers.
3. **script**: refuse staging and commits while a mutant is in the tree.
4. **skill** (usage-guide): the reader constructs the program that breaks, before the
   guide is written.
5. **agent**: after a change to when memory goes back, or to anything that depends on
   time, run the dependents' example programs under load.
6. **code**: move `pages_in` to `allocators`, and give `span_provider` its joining or a
   truer name.
7. **code**: a canary for the survivor in `pages_in`.
8. **prompt**: a new class needs a first user in the tree or a named one outside; without
   either, show the few lines in the guide.
