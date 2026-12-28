# 0275: A test names what must be true, and gets the seed that breaks it

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-28)
- Date: 2026-12-27
- Phase: 12m
- Governs: `libraries/io/simulation/`, `tools/check.py`, `tools/mutate.py`,
  `tools/testing/src/`

## Context

The simulator could always make a thousand evenings out of a thousand numbers. What was
missing was everything around it. 140 files made a world, a clock, a backend, a network
and an executor by hand, 73 had the same loop with a hook that says when a task is done,
and 117 loops over seeds told what they found in 117 ways. When a run went wrong, the test
knew its number and nothing else: no line anywhere said that a message had been lost.

## Alternatives

- **Runs on several threads.** 200,000 evenings take 0.7 to 0.9 s on one thread and 0.25 s
  on eight; `netstack`'s twenty uploads 82 to 106 ms and 19 ms. A rule may add to a
  variable of its test, and many of ours do, so more than one would have to be asked for.
  Nobody who waits a second for a thousand runs asks. (Machine: 32 threads, loaded.)
- **Go on to 20 bad seeds and tell the simplest.** "Fewest faults" picks well for a pizza
  and almost at random for TCP, whose runs have some 2,000 faults each. The first bad seed
  is enough to repair the program, and only one broken run stays behind.
- **Make the weather gentler until the rule holds.** One message that is no longer lost
  shifts every later draw: the smaller story is another run, perhaps of another bug.
- **Unwind or destroy a broken run.** Its tasks wait with references into the frames
  around them. The program could end there, as `network-testing`'s did; then a test
  program with forty cases ends at the first.
- **A run in a child process.** It costs a `fork` for each seed, which Windows has not,
  and a debugger sees the wrong process.
- **A hook in `vtr::panic` for every build,** to say the seed. Each hosted program would
  carry it. A handler of `SIGABRT`, there only while a search runs, does the same.
- **Count the checks that hold,** so that a search with a `CHECK` and no `must()` is known
  to have asked something. The count would stand in each of the tree's 60,000 checks.
- **End a run that takes 60 s of real time.** It would be the one answer that depends on
  the machine. A test runner has a limit already.
- **A fuzz input as the seed.** The seed goes through a mixer, so inputs that differ by a
  bit give unrelated runs, and coverage guides nothing. The input as the dice would work
  and would change the draws that every test's trace depends on.

## Decision

- **1. A run is `sim::trial`**: its seed, its dice, its rules (`must`) and its story.
  `sim::test_bench` is one with a world, a clock, devices, a network and an executor in
  it, and the only loop that turns them. A test that has a world of its own takes a
  `trial` and says `watch()`.
- **2. `sim::search(seeds, test)`** gives the test the seeds from 1, one after another on
  one thread of its own, and stops at the first that breaks a rule.
- **3. Rules that hold unasked**: a task ends, within a day of the world's time; it does
  not wait for what can never come; it does not go round while the clock stands; and what
  was started ends when `closing()` is told. A failed `CHECK` or `REQUIRE` of
  `tools/testing` is a rule too.
- **4. Silence is a failure**: what the test asked for and nobody looked at breaks a rule
  (an `always()` under a loop of the test's own, a task that nobody waits for), and so
  does a search in which no run asked for anything. No seed, and a `VTR_SEED` that is
  none, end the program.
- **5. A broken run stays**: its thread sleeps until the program ends. That is at most two
  threads for a search, and none for a good one. What the run uses has to stay as well.
- **6. The broken seed is run once more**, in the same process, and a report says when it
  tells another story, keeps every rule or does not end. It waits 3 s of real time and 20
  times what the first run took.
- **7. `VTR_SEED=n`** runs that seed alone and tells its whole story. `check.py test`
  hands it on only with a named case, and `mutate.py` never: it would judge a mutant by
  one run.
- **8. The story is made of what the devices say** through `world::watch`. No draw, event
  or trace record depends on it, so every seed in the tree keeps its run.
- **9. A panic, an exception or an abort in a run ends the program**, and its text then
  has the seed, by a handler of `SIGABRT` that a search sets and takes back.

## Consequences

- A test of a program with tasks and a network is as long as what it says about them.
- A `CHECK` that holds is not seen. A test with nothing but checks and no `run()` has to
  say one of them as a `must()`.
- What a test lends to its runs must outlive the program or be made in the run. A pool
  outside panics as a leak at the end of its test, after the story is out.
- The handler prints with `stdio`, which takes a lock. An `abort()` in the program's own
  code comes on the thread that would hold it, never in the middle of a print of its own.
  A `SIGABRT` that somebody sends from outside to exactly that thread, while it holds
  `stderr`'s lock, would hang there.
- An outage longer than a run, or an event in "0 of them", shows only to who reads the
  report.
- To be looked at again when a fuzzer is to drive a simulated world, or when a search
  takes so long that somebody wants threads.

## Evidence

2026-12-26 to 2026-12-28, g++-14 `-O2` on a PC with 32 threads, others building.

- 1,000 evenings of the guide's shop: 2.6 ms (mild weather) and 3.6 ms (foul) by hand, 3.4
  and 4.7 ms by the search.
- A thousand evenings of the careful shop that lose one message of a hundred are three
  different ones. The report says so, which the old loop did not.
- 2,000 seeds over UDP and 300 of TCP over Ethernet, with every fault, gave the same trace
  hash, count and end time before and after, watched and not. `simulation_story_test`
  keeps twelve such hashes.
- The traces of 520 tests from before and after (482 programs, 115,875 simulated worlds)
  are the same but for two: `sd_test` has the 1,000 runs of its new searches, and
  `mdns_test` differs from itself in 36 of its 548 worlds from one start to the next,
  because its seed is the address of a variable.
- With a TCP that sets no timer after its first timeout, `netstack`'s twenty uploads pass,
  and the case with an outage breaks at seed 1
  (`plan/reviews/2026-12-27-netstack-outage.patch`).
- `sd` and `usb`: a card and an adapter that go at any moment, 500 seeds each, each with
  mutants that they kill.
- A fresh reader's programs found sixteen faults and then seven, most of them a search
  that said "no rule broken" of something it had not looked at: hence item 4.
