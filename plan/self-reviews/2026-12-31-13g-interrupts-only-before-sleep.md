# Self-review: Hyper-V interrupts a core only before it sleeps

- **Date:** 2026-12-31. **Phase:** 13g (Hyper-V on all cores), decision 0292, step 9.
- **Task:** the mask of a lane's ring comes off only before a sleep: ring and lane, a
  fresh reader, the boards, footprint, a run on the host. Beside it, what the run on the
  two halves of the processor says of the dearer request.
- **Branch:** `hv-lanes`, `8ee1f9c8e`; merged as `6af4764b7`.
- **The lead's notes:** no conflicts and no fixes. On the host the interrupts equal the
  sleeps, and a request takes 4 to 9 % less. My command for that run was refused at first.

## Process

The order was right: the table of who waits for whom came before the code, and the reader
before the boards. The reader found no hang, and the six points for the boards were a list
to build from.

The footprint came last, and it should have come with the promise itself. The 937 bytes of
one assertion were in `4ff264976` from its first build, and I measured after the commits,
the tests on four presets and the mutants. The change then cost a second round of mutants,
images and tests. The worker's rules say "right after the first edit of each such unit".

## What my own tests should have had before the reader

- **The host on a thread of its own against the first core.** My design named the lost
  wake-up as the hang to fear, and my threads case tried it on the bare ring. In the
  driver's fixture the host ran on the first core's own thread, so it could not happen
  there. A table of who runs on which thread in each fixture would have shown the gap.
- **A quiet lane that stops since its other ring is full.** It was a row of my own table
  of waits, answered by reading. Each row needs the name of a test.
- **Sleeps that were refused, apart from sleeps.** The step is judged by interrupts above
  the sleeps, and the loop counted a refused sleep as one. I chose the number and did not
  ask what raises it.
- **A promise that comes too late** did nothing and said nothing: the seventh question for
  a public call, what does its user believe afterwards that isn't so?
- The reader's seventh finding, a host never told of its room, is older than this work,
  but it goes through `ring_reader::refill()`, which I changed.

## Inefficiency and rework

- Four commits in one command failed twice: a mutant that did not compile, and then
  `commit_checks.py`, which refuses a message older than the commit before it. Messages
  written ahead of time can't be used in a row.
- A survivor, "a coroutine that waits is interrupted, also on a core that asks": its test
  sent one packet, and the first one interrupts in both cases. The entry was written with
  the test and not run with it, against the rule.
- Clang unrolled my first repair of the assertion, a sum over the lists, to 1,091 bytes. A
  count that attach and detach keep was the plain answer, and there was room in padding.
- clang-tidy refused a lambda that is a coroutine and captures. CLAUDE.md says "named
  coroutine functions, not capturing lambdas"; the lint step right after the file's first
  build would have said it before its commit.

## The work product

- `asks_before_sleep()` is a promise about code elsewhere, and only its being late is
  checked. A core that promises and then sleeps in another way hangs, and nothing says so.
  `asking_idle` makes and keeps the promise in one object; `guest` and `lanes_core` do it
  by hand. If a third board comes, it should have no way but that object.
- I reckoned the saving from the hypervisor's times alone, and it was 1.02 to 1.64 us
  instead of at most 0.55 to 0.74. The reckoning was called "at most", and it left out our
  own handler and the caches. It was a floor of a part, and the word was wrong.

## Scripts and tools

- **`count_runs.py`:** when `suite_check.py` refused to run, it ended with 0 and a table
  of "no look got there", which reads as a result. A judge needs the row "nothing ran" in
  its first table of cases. The copy in the scratch folder now ends with 1, tried on a
  folder without results; its way into the repository is H-new in `plan/tools/h-perf.md`.
- **The link to the databases' disk:** every new worktree needs `build/databases-machine`
  by hand, and mine had none. I gave the lead a command that I had not started once, and
  said so, but `suite_check.py` would have refused it in a second. Filed beside the other.

## Instructions

- "I run Hyper-V: ask with the exact command" left nobody to try the command. What ends
  before it starts a machine can be tried by the worker, if the brief says so.

## Recommendations

- **Rule (worker):** a command handed to the lead is started once up to the point that
  only the lead may pass, or the report says what it needs that was not looked at.
- **Rule (tests):** a table of waits has a column with the test of each row, and a fixture
  with threads says which party runs on which.
- **Rule (code):** no `VTR_ASSERT` in a loop over a fixed array: Clang unrolls it, with a
  panic for each turn.
- **Rule (measure):** a saving reckoned from a part of its costs is called "at least", and
  the parts left out are named.
- **Tool:** the two entries H-new.
- **Code:** a third board on Hyper-V takes `asking_idle`, or `guest` is changed to hold
  it.
