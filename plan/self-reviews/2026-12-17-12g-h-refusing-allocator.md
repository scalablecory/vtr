# Self-review: 12g (h), the twin under a refusing allocator

- Date: 2026-12-17
- Task: `sim::faulty_allocator`, twin cases under refusals, the `fixed-pool` lint
- Plan item: `plan/phase-12g-showcase.md` (h); decision 0113 item 11
- Branch: `worktree-agent-a76ade46784843001`, last commit `d42e0ea5`; merged as `0bfd35f4`
- Merge notes: merged with no fixes reported; the push waits on the lead's checks.

## Process

- The first broad build (22 library tests on linux-clang, 103 s) found that `netstack_test`
  was killed at 25 GB: a test took a simulated host's frames until the pool came back
  empty, which a growing pool never does. I should have grepped first for every test
  that drains a `basic_sim_host` pool (`->tx.try_acquire()` loops) before changing the
  pool's type. The grep took seconds. The kill cost a rerun and a per-case memory sweep.
- The cookie-ACK defect turned up while I was designing the twin cases, from reading
  `accept_cookie`. I fixed it after the twin and mutation commits, so the netstack gate,
  a second footprint diff and the QEMU runs all came late. If I had read the refusal
  paths of every library the twin crosses (netstack's SYN and cookie paths, receive_loop,
  the arena's 503) before writing any test, the fix would have gone into the first build.
- Writing the twin cases only after the shared-header change built and passed on the
  existing tests was the right order. All four cases passed on their first build.

## Inefficiency

- `footprint.py diff --symbols --base main` ran twice per arch (about 10 minutes in all).
  Main had moved since my branch point, so the first diff mixed in another branch's
  `start<>(stack_limits)` changes. The diff has to be taken against `git merge-base HEAD
  main`, which I only realised after reading 188 changed names.
- Finding the memory-hungry case: the runner gives no per-case peak RSS, so I looped
  `/usr/bin/time` over 48 case names by hand. My first version sent `time`'s output to
  `/dev/null` together with the test's, so it ran twice.
- "Subprocess killed" in the ctest log said nothing about the cause (OOM). An `ulimit -v`
  run hid the failure: the cap made the pool refuse, so the test passed.

## Rework

- A mutation of `recover()` that kept the granted count survived. The test's `fail_after
  = 1` was refused with or without the reset. I raised it to 2 so that one more run must
  be granted. Cause: I wrote the check before listing the mutant it had to kill
  (tests.md says to list the mutants first).
- The new IPv6 cookie case first failed: the SYN-ACK never left because the peer's MAC was
  unresolved. `flood6` does the neighbor solicitation and my case skipped it. Cause: I
  copied the case's shape without reading the helper's setup.
- `ci.sh deps` refused "0014 cited in simulation": my new header comment named decision
  0014 in passing. One more commit.

## The work product

- The twin's arena refusal goes through raw `arena_memory` take/give hooks with two free
  functions in the test. A small adapter in simulation (`faulty_heap_hooks(memory,
  faulty)`) would let other twins reuse it. It is worth doing when a second twin needs it.
- `faulty_allocator` counts pages from requested bytes, not from the power-of-two run the
  page heap actually takes. That is fine for limits, but `pages_held()` is not the gauge's
  number. The README says "pages", which could mislead; I would state the difference.
- `twin_pages.cpp`'s cases each build a second twin for the baseline, so two twins run per
  case (0.1 to 0.3 s). That is cheap now. A cached baseline per seed would keep it cheap
  if the cases grow.
- The web-app twins are still not under the refusing allocator (an open sub-item). Their
  boards keep `fixed_buffer_pool`s in `sim/`. That is the larger remaining value of item
  11.

## Scripts and tools

- `tools/check.py test` could report each test's peak RSS from the harness and say "killed
  (signal 9, likely OOM: peak N MB)". That would have saved the per-case loop.
- Proposed: `tools/test_cases.py TEST [--rss]`. It runs each `TEST_CASE` of a binary alone
  and prints the slowest and largest five with time and peak RSS, a few lines of output.
- `footprint.py diff --base` could default to the merge base with main, or warn when
  main has commits the branch lacks ("base main is N commits past your merge base;
  `--base $(git merge-base HEAD main)` measures your change alone").
- Proposed: `tools/grep_drains.py POOL_EXPR`. It lists loops that call `try_acquire()`
  until empty on a given pool expression, for use before turning a fixed pool into a
  growing one. A grep did it here, but the rule needs saying (see Recommendations).

## Instructions

- The worker file says "Measure an image that links the changed code" and "Before
  changing what a library outputs ... grep the compositions' tests". It says nothing
  about changing a pool from fixed to growing: a test that drains a pool until empty
  then runs forever. The 12g small-pools self-review already raised "grep twins before
  changing pool counts". This is the same lesson from another side.
- "footprint.py diff --symbols ... against main" (several places) is wrong once main has
  moved. The base should be the merge base.
- The brief's "Replace the Pi composition's Pages template parameter ... if the (f) design
  note asks for that" pointed at a note that does not exist. Checking (f) and (h) for it
  took a few minutes. It cost little, but a brief should cite the exact line.

## Recommendations

- rule (tests.md or compositions.md): before changing a pool from fixed to growing, grep
  for loops that drain it until empty; over a growing pool they never end.
- script (`footprint.py`): default `--base` to `git merge-base HEAD main`, or warn when
  main is ahead.
- script (`check.py test`): report OOM kills and per-test peak RSS; add a per-case
  time and RSS runner.
- code (simulation): an arena-hook adapter for `faulty_allocator` when a second twin
  refuses arenas.
- code (web-app twins): put the boards' sim pools over the host's `faulty_allocator` and
  run the shortage scenario as refusals (the open (h) sub-item).
- prompt: cite the exact plan line when a brief makes work conditional on a note.
