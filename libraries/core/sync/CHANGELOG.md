# Changelog: sync

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- New: `mpsc_ring::has_room(values)`: whether a producer's next pushes find room. With other
  producers they may have taken it by then.
Usage guide unchanged: its programs push, and look at the answer.
- New: `sync::mailbox<T, N>` (`mailbox.hpp`): a task awaits what other threads send, and
  what one of them threw. `start` begins a thread that sends, and `make_sender` serves one
  that somebody else made (decision 0283).
- New: `sync::workers` (`workers.hpp`): `co_await crew.run([&] { ... })` runs a call on
  another thread and brings its answer, or what it threw, back to the task. A stop takes a
  job out of the line, and `run_with_copies` lets a time limit leave a running one behind.
- New: `sync::guarded<T>` (`guarded.hpp`): an object that several threads use, one at a
  time, through `with(f)` (decision 0289).
Usage guide unchanged: the object is for programs that run on every core, which the web
server's guide will show.
- `sync::guarded` in an image without an operating system, for its cores: who finds it
  taken looks again until it is free.
Usage guide unchanged: a program uses it there as it does on threads.
- Known hazard (README): Whoever is long in `guarded::with` stops the loops of all who
  want the object.
- The library has a source now, `src/threads.cpp`, which hosted programs link and images do
  not; `sync.hpp` and `rings.hpp` need no source, as before.
- `mpsc_ring::full`, `pushed` and `taken`.
- Known hazard (README): A thread that blocks for good holds the program at its end.
- Known hazard (README): A `try_send` that never rests keeps a `send` waiting.
- Known hazard (README): A job without a stop can wait in `send` for ever.
- Known hazard (README): A sender that stays in a task keeps its box open.
- Known hazard (README): A signal can interrupt a call on one of our threads.
- Fixed: with `VTR_ASYNC_FRAMES` a dropped `co_await m.lock()`, `s.take()` or `c.send(v)`
  warned no more: the promise's wrapper around the awaiter (coro's `async_frame.hpp`) lost
  the attribute. The three awaiters declare `warns_dropped_result`, and the wrapper carries
  it.
  Usage guide unchanged: what a user writes is the same.
- Breaking: `co_await c.send(v)` of a variable moves from `v`, and only when it is sent:
  canceled or closed, `v` is as it was. It copied before, so a type that cannot be copied
  needed `std::move`, and lost the value. To keep `v`, send a copy: `c.send(T(v))`.
- `bell<std::binary_semaphore>` and `ring.wait(bell)`: a thread that takes from a ring
  sleeps while there is nothing, in one call. `bell::close()` ends its loop.
  `wake_flag::call_off()`, in place of `awake()` for a consumer that did not sleep.
- `const auto turn = co_await site.take(stop);` takes a unit of a `semaphore` that goes back
  when `turn` ends (decision 0252). `acquire` and `release` stay.
- `mutex::lock(stop)` can be called off, and a `guard` is `false` when it holds nothing.
  `io::within` goes around either.
- `co_await m.lock();`, `co_await s.take();` and `co_await c.send(v);`, whose answer is
  dropped, are warnings with GCC as with Clang. Where the answer of a send does not matter:
  `std::ignore = co_await c.send(v);`.
- Breaking: `channel::try_send` returns `send_outcome::sent`, `full` or `closed` in place of
  a `bool`, and takes the value by reference: it is moved from only when it was sent. An
  old `if (c.try_send(v))` does not compile.
- Breaking: a `channel` of values whose move may throw does not compile. Such a throw ended
  the program.
- Fix: a primitive destroyed after it woke a task and before that task ran was used after
  it was freed. It may now be destroyed as soon as nobody waits. A unit or value that was
  handed to a task stays with it, and goes with it if the task never runs; a task handed a
  mutex that is gone gets an empty guard. A `semaphore`, `mutex` and `channel` are two
  pointers larger for it; an `event` and the waiters are not.
- Changed behaviour: an event wait that was canceled says `canceled` also when the event
  is set before the waiting task runs. It said success, for which it read the event, which
  may be gone. `is_set()` answers for who wants to know.
- Changed behaviour: destroying a `mutex` while a guard holds it panics. The guard wrote to
  the freed mutex.
- `channel::lost()` counts the values that were handed to a receiver which was destroyed
  before it ran, and found the channel full. They vanished without a sign.
- `waiter::owner` is now `waiter::ex`, the executor.
- A usage guide (`USAGE.md`) and six examples whose output is tested, on a simulated clock
  but for the one with threads. The old `sync_example` only exercised what `sync_test`
  covers.
- Known hazards, now in the README:
  "A lock without a name ends at once."
  "A semaphore must outlive the units taken from it."
- The model checker moved from `tests/` to the test harness, `vtr/testing/model.hpp`, for
  every component's tests, in namespace `vtr::testing::model`. New: `spin_pause()` for a
  loop that waits, so a spin lock can be under test, and threads that wait on each other
  are a violation; `fetch_add`, `fetch_sub` and the two-order `compare_exchange_weak`.
- `wait_list::waiter_type`, so code that may not name `sync` (the `http` pipelined client,
  decision 0052) can be generic over it.
- `mpsc_ring::try_push_with(fill)`: a producer default-initializes the value in the cell
  it claimed and fills it there (review P9D-13: the multiqueue example copied each
  1,514-byte frame cell twice).
- `mpsc_ring` takes a cell layout: `cell_layout::padded` gives each cell a cache line
  (15% less per message with two contending producers; README); `packed`, the default,
  is the layout as before. `wake_flag`'s fences are proved by the model's TSO mode, and
  the threaded tests run on linux-aarch64.
- `spsc_ring` of pointers passes clang-tidy (two comments in `rings.hpp`, no code).
  Usage guide unchanged: nothing that a caller sees is different.

## 0.4.0 (2026-12-09, milestone M2)

- Preview: meets the [M2 definition](../../../plan/milestones.md#m2-definition); the M1c definition still holds.
- Known hazards (README): single core only (sync.hpp); an mpsc producer preempted mid-push delays the consumer; the model checker is bounded (and `wake_flag`'s fences are untested); no deadlock detection.

- `vtr/sync/rings.hpp` (decision 0029): `spsc_ring`, `mpsc_ring` and `wake_flag` for cross-core messages and targeted wakeups, with an atomics policy; a model checker in the tests, a preemption-bounded interleaving checker run over the real code.

## 0.3.0 (2026-12-08, milestone M1c)

- Preview: meets the [M1c definition](../../../plan/milestones.md#m1c-definition) (M1, hardened).

- Fix: `channel::send` lost values. A new sender could take the slot a woken sender was woken for, which then failed with `no_buffer_space` and dropped its value; receivers had the same race (a woken receiver got `nullopt`). Waiters are now served by handoff in FIFO order; `send` fails only with `closed` or `canceled`. `wait_list::wake_one` returns the woken waiter.
- Fix: a waiter destroyed after it was woken and before it ran left its node in the executor's ready queue. A semaphore unit or a channel value handed to it was also lost. Its node is now taken back. The unit passes to the next waiter or back to the count. The value goes to the next receiver or back to the front of the channel; if the channel has filled since, the value is dropped.

## 0.2.0 (2026-12-07, milestone M1b)

- Preview: meets the M1b release criteria ([milestones](../../../plan/milestones.md#m1b-definition)): standalone build, tests on GCC, Clang and ASan, example, benchmark, README, footprint gate.

## 0.1.0 (2026-12-06, milestone M1)

- First version, on the M1 path.
