# Self-review: freed frames that the sanitizer sees, and a function nobody needed (12m)

- **Date:** 2026-12-26
- **Task:** the second batch on `coro`: `start_in`, which was built and taken out again;
  repairs of `task` and `callback`; the default pool's free blocks poisoned under
  AddressSanitizer; a keyboard and a hub that know that somebody waits inside.
- **Plan item:** 12m, "Batch 1, core", `coro`; one item of 13j.
- **Branch:** `worktree-agent-a430398f3f7d4a019`, 5fc055ee1 to 0b64bb94b; merged as
  14154bbf6.
- **The lead's notes:** conflicts in `PLAN.md` only. The check round ran when this was
  written.

## Two questions of the lead

### How the abandoned receive got past batch 1's gate

I had read the program that broke. Before I wrote the contract's case I searched for its
users, and `platforms/aarch64-kernel/demo/gem_demo.cpp` was in the list; the next command
printed ten lines of it. Then I made the list of tests by hand from the names in `hal/`
and `libraries/`, for linux-gcc. An image has no test of that preset, so it fell out there
without a word, and the gate's two calls named components by the same list: `cadence`, for
`--only lint,release`, and never `aarch64-kernel`.

There was a second sign. The case's first form failed for `virtio`, `cadence` and `e1000`,
since a driver with a ring keeps a buffer. I loosened its bound by one, until the tests
that I ran passed, and did not ask who else may hold a buffer at that moment. The GEM
demo's sent frame was the answer: it comes back with the next `poll()`.

The command, 2 seconds, without a build:

```sh
tools/check.py affected-tests \
  libraries/io/async-io/include/vtr/io/testing/packet_contract.hpp \
  -p qemu-aarch64-kernel --names
```

It prints `kernel_gem_demo_unwind_tables,kernel_gem_zcu102_qemu`. Without `-p` it answers
for linux-gcc, with 21 tests, and adds the line "[INCOMPLETE] linux-gcc does not compile 1
source(s) that include it: of them, qemu-aarch64-kernel 1". That line names the preset.
The test takes 0.6 s; it failed on main from the merge of batch 1 until this one.

### What in the brief led to `start_in`

- **The item began with a need as a fact:** "a started task that its owner can give up",
  and "try first: a coroutine type". The question that the brief asked was whether this is
  worth a second kind of task. I answered that one with no, and in the same message
  proposed a function in its place. Nobody had asked whether it is worth a function.
- **"Write the two programs with it and without it" was the right order, with the wrong
  "without".** My version without it was the page as the first try had written it, where
  `open()` is called from inside the page's own run. The program that does without
  *anything* (the page returns the next one, its owner loops) was not on the table. It is
  shorter than what I showed, and it came from the lead, after the second reader.
- **From then on every condition was about the how.** The third message calls the page
  that opens the next one "the everyday one, not a corner". That is true of the need, and
  we both took it for a reason to make this shape of program safe. The conditions after it
  name bytes, instructions, threads, tests and 100 lines. None says "name a program of the
  tree that wants it", though the rule "a new class needs a user" asks just that.
- **The stop at 100 lines worked, and we both read it as a number.** It said "then the
  machinery outgrows the use". I came back with 164 lines and "your call", with the
  reasons for each line and no word about the use.
- **I had the question in my hands.** In the same batch I did not build the abandoned
  receive for ECM and lan95xx, because I had looked for a program that wants it and found
  none. I did not ask it of the item beside it.
- The first design's fault was known when the second was drawn: it worked out from
  outside, by a count, whether a task may go. `start_in` counted other things. Two designs
  that fail for one cause are a reason to doubt the task, not the count.

## The question about `work.done()`

**No**, nothing of mine has that shape, by a search of both batches' changes for `done()`
and for each loop. In `coro_give_up.cpp` the page's and the lamp's loops test a local and
a member of their own, and `event_loop::run` tests its queue. My tests ask a task for
`done()` outside of loops. The nearest is `coro_lifetime_test.cpp`, "a result that is
aligned to 64 bytes", which asks before and after a `resume()`. It gets the new answer
with Clang 20 at `-O2`, on Linux and on Windows. The loops that wait for a pass
(`hid_test.cpp`, `usb_shared_bus_test.cpp`) ask the executor and the host. A small copy of
`exec::run`'s loop over a task that waits for a callback ended as it should with Clang at
`-O2`, so I have not seen the defect itself.

Others with a loop over a handle's `done()`, for whoever repairs it: `run.hpp` lines 127,
138 and 150 and `launch.hpp` line 129 in `executor`, `run.hpp` line 112 in `network`.
`hyperv_test.cpp` line 260 has the loop too, over a task that the loop itself resumes.

## Process

The most useful part, the poisoned blocks, came last and from the lead. It should have
been the first act of batch 1: a defect whose sign is a jump through freed memory, in a
tree whose sanitizer cannot see freed frames. I wrote tests that count frames instead.
With the poison, the old headers and eight lines of program give the defect's name and
place.

Right: each of the reader's findings was first tried on main with a plain task. That way
two defects showed that had nothing to do with `start_in` (a callback's awaiter in a
variable; a static task at exit).

## Inefficiency

- **About an hour for `start_in`** (18:01 to 19:03 UTC, b and c in the same hour), a
  reader's run, and the 16 minutes of dependents that ran with it in the tree.
- **The gate took 24 min 05 s, over the tier again**, with four components. Batch 1's
  review proposed that a gate refuses such a price. Its own estimate said about 11
  minutes, and "never timed here" for the image preset, which took 5 min 55 s. `deps` took
  3 min 11 s in it, though it had passed before the last merge.
- **A gate that ended after 1.8 minutes for a missing line** in `usb`'s CHANGELOG.
  `gate usb --only release` had been possible since the commit of 18:34.
- **17 minutes of waiting in the foreground**, in calls of 98 seconds, for a job that
  would have reported by itself. The rule says to end the turn.

## Rework

| What | Cause |
|---|---|
| `coro_cost_runs` failed on linux-gcc after the commit | the rule names linux-clang; GCC's debug build has numbers of its own, which the guide shows |
| The poison's header included `<sanitizer/asan_interface.h>` | `ci.sh deps` refuses it outside `hal/`; found at the commit, not at the first build |
| `allocators_burst_test` read free blocks | the test's own walk; found by the poison at its first run |
| A mutant of the over-aligned result survived | the test looked at locals, not at each object that is constructed |

## The work product

- `free_block.hpp` keeps the poison in one place, and `pool.hpp` says only hide and show.
  A slot taken again at once is live again. Keeping freed blocks back for a while under
  ASan would find that kind too (it was the reader's first finding against `start_in`). It
  changes which blocks the pool gives out, so the tests that count them would need a
  switch.
- `bucket_pool` over other sources and `fixed_frames` do not poison. The helpers would do
  for both; nobody has met a defect there.
- `page.handle().resume()` in the guide's two programs is the one line that a reader stops
  at. `task::start()` is a line of code, and needs the lead's word on the name.

## Scripts and tools

- **`check.py affected-tests HEADER -p all`**, one line for each preset that has one. The
  answer for linux-gcc looks whole, and its `[INCOMPLETE]` line is easy to lose in a
  script.
- **`check.py gate` could ask `affected-tests` itself** for the changed headers under
  `include/`, and name the tests of other components that no step of it runs.
- `check.py test --dependents`, asked for in the last review: a third script by hand
  (`dependents3.sh`, 36 components) came to the first two.

## Instructions

- `vtr-worker.md`, "Limits that always hold": "A component in which only `testing/`
  changed: `--only lint,release`, and its tests on one compiler." This is what I followed
  for batch 1. It is wrong for a header under `include/.../testing/`, which other
  components and images are built from.
- `vtr-worker.md`, "Early checks": "every `*_frames` and `*_cost_runs` test on
  linux-clang" lacks linux-gcc for `*_cost_runs`.

## Recommendations

1. **agent (`vtr-worker.md`):** a change to a header under `testing/` runs
   `affected-tests` for linux-gcc and for each preset that its `[INCOMPLETE]` line names,
   and those tests; the exception for `testing/` holds only for files that no other
   component includes.
2. **tool:** `affected-tests -p all`, and its use by the gate.
3. **prompt:** a brief for a new function names the program that wants it, and its first
   step is that program written with what is there *in another shape*, not only the same
   shape without the function.
4. **rule (`plan/rules.md` or the `merge-worker` skill):** when a second design fails for
   the cause of the first, the next question is whether the task is needed.
5. **prompt:** a limit on lines says what is asked when it is passed: "show me the program
   again", not the count.
6. **agent (`vtr-worker.md`):** `*_cost_runs` on linux-gcc too.
7. **code:** hold freed blocks back under ASan, as an open item with its price for the
   tests that count blocks.
