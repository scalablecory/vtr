# sync

Status: preview (0.4.0). Decisions 0016, 0029, 0252.

Names: target `vtr::sync`, include `<vtr/sync/...>`, namespace `vtr::sync`.

How coroutines on one executor wait for each other, and how cores hand messages to one
another. The first never blocks a thread and has no atomics; the second is a header of its
own, which only a program with several cores or threads includes. Header-only and
freestanding; it allocates nothing.
[USAGE.md](USAGE.md) shows it in use.

- `event`, `semaphore`, `mutex` (which may be held across `co_await`) and a bounded
  `channel<T, N>`, each first come, first served. A `semaphore::turn` and a `mutex::guard`
  give back what was taken, and every wait can be called off.
- `spsc_ring<T, N>` and `mpsc_ring<T, N>`: bounded rings from one core, or from several,
  to one. `try_push` fails when full and `drain` takes a batch; values are moved through,
  a lease included. `mpsc_ring::try_push_with` writes a large value straight into its
  cell.
- `bell<Signal>`: `ring.wait(bell)` sleeps until a message is there, or the bell is closed
  and the ring empty. Below it `wake_flag`, for a consumer that is no thread: it goes to
  sleep without missing a message, and is rung once for each sleep.

API: `vtr/sync/sync.hpp`, `vtr/sync/rings.hpp`. Each header's comments are the reference;
the second states the order of the memory operations and the progress of each ring.

Examples: `examples/sync_example.cpp` (two downloads at a time),
`examples/sync_scanner.cpp` (a scanner and a slower disk), `examples/sync_printer.cpp`
(one document at a time), `examples/sync_phone.cpp` (someone stops waiting),
`examples/sync_levels.cpp` (two threads) and `examples/sync_printer_test.cpp` (a test over
a thousand seeds).

Untrusted input: none.
Footprint gate: `sync_footprint`.

## Files

- `include/vtr/sync/sync.hpp`: the single-core primitives.
- `include/vtr/sync/rings.hpp`: the cross-core rings, the wake flag and the bell.
- `include/vtr/sync/mailbox.hpp`: `mailbox`, values from other threads for a task.
- `include/vtr/sync/workers.hpp`: `workers`, a call on another thread and its answer.
- `include/vtr/sync/detail/mail.hpp`: the block that a box shares with its senders.
- `include/vtr/sync/detail/jobs.hpp`: what a job may be, take and give, and how it is
  asked to stop.
- `include/vtr/sync/detail/listener.hpp`: the coroutine that hears a loop's doorbell.
- `include/vtr/sync/detail/threads.hpp`, `src/threads.cpp`: the threads of a box and of a
  crew, their end, and the line that says why an end waits.
- `examples/printer.hpp`: the shared printer of two of the examples.

## Ownership, cancellation, allocation

Waiters are intrusive nodes in the awaiting frames; destroying a waiting coroutine removes
its node, from the wait list or, if it was already woken, from the executor's ready
queue. A semaphore unit handed to such a waiter goes to the next waiter. A channel value
handed to it goes to the next receiver or back to the front of the channel; if the channel
has filled since, it is destroyed and `lost()` counts it. A channel owns queued values;
destroying it destroys them. Nothing allocates: a channel's slots are inline.

A primitive may be destroyed once it has let its waiters go, before they run: `set()` and
then destroying an event is safe. A unit or value handed to a waiter stays the waiter's;
if that waiter is then destroyed before it runs, what it was handed goes with it. A task
that was handed a mutex or a turn of a semaphore which is gone when it runs gets an empty
guard or turn, which is `false`. The executor must outlive them all.

Every wait takes an `io::cancel_token`. A canceled semaphore wait acquires nothing, and a
canceled `take` or `lock` gives a turn or guard that is `false`. What comes first counts:
a wait that was granted and then canceled succeeds, and one canceled first says
`canceled`, also if an event is set before it runs.

### Errors

Nothing throws. A wait that was called off returns `error::canceled`, and so does a send;
a send to a closed channel returns `error::closed`. `try_send` returns `sent`, `full` or
`closed`. Both move from the value only when it was sent: `send(v)` of a variable leaves
it there, and the value of `send(T(...))` goes with the statement. A receive returns
`nullopt` when canceled, and when the channel is closed and empty. A channel's values have
a `noexcept` move, or it does not compile: a value is moved after its receiver was chosen.
Destroying a primitive that a task waits on panics, and so does destroying a locked mutex.

### Concurrency

`sync.hpp` is for a single core and has no atomics. Wakeups are posted to the executor in
FIFO order; signaling is safe from any callback on the owning core, never from interrupt
context (use `exec::interrupt_source`). Semaphore units and channel values are handed to
the woken waiter before it runs, so a later caller (`try_acquire`, `try_send`,
`try_receive` or a new awaiter) cannot take them: a woken waiter always gets what it was
woken for, and waiters are served in arrival order.

## Limits and frames

A `channel<T, N>` holds N values, and a ring N, a power of two. Waiters have no limit.
There are no coroutines: waits are awaiters, which lie in the frame that awaits them: 88
bytes for `acquire`, 96 for `take`, 104 for `lock`, and for a `channel<int, 2>` 120 for
`send` and 104 for `receive`, on 64-bit Linux.

## Known hazards

- **Single core only (sync.hpp).** No primitive in sync.hpp is safe across cores or from
  an interrupt handler; they rely on the executor running one task at a time. Across
  cores use the rings.
- **An mpsc producer preempted mid-push delays the consumer** at that cell (lock-free,
  not wait-free; later values wait behind it, in order).
- **The model checker is bounded**: up to 3 preemptions, sequentially consistent, with a
  scheduling point before and after each atomic operation (so a publication made before
  the value is written is caught: a mutant of each ring that does so fails it). The
  rings' acquire and release orderings are checked by the threaded tests under TSan, and
  the threaded tests also run on linux-aarch64 (qemu-user). That run is not
  proof of AArch64's weaker ordering: qemu-user on an x86 host executes with the host's
  stronger order, so Arm hardware is the first real check.
  `wake_flag`'s fences are proved by the model's TSO mode (a store delayed until the
  next fence: without either fence a wakeup is lost) and exercised by a threaded
  lost-wakeup test, which alone would not catch a missing fence (on this machine a
  fence-less flag lost no wakeup in 2 million rounds).
- **No deadlock detection.** A `mutex` may be held across suspension, so two tasks that
  take two mutexes in opposite orders, or a holder that waits on a task waiting for its
  mutex, wait forever; nothing reports it. Take mutexes in one order.
- **A lock without a name ends at once.** `co_await m.lock();` drops its guard in the same
  statement, and `co_await s.take();` its turn. GCC and Clang warn (`sync_dropped_1` to
  `_3`). They do not about `auto&& mine = co_await m.lock();`, whose reference dangles:
  the guard lies in the awaiter, which is what makes GCC warn about the other.
- **A semaphore must outlive the units taken from it.** A turn that ends, or a
  `release()`, after the semaphore was destroyed writes to freed memory; nothing notices.

- **A thread that blocks for good holds the program at its end.** A box waits for the
  threads that it started, and a crew for its jobs. Nothing can end a call that hangs in
  somebody's library, a read from a sensor that says nothing among them; after three
  seconds a line on the standard error names the box or the crew. Give the call a time
  limit of its own, where the library has one.
- **A `try_send` that never rests keeps a `send` waiting.** A `send` waits for room, and
  whoever calls when a value is taken gets the place: beside a thread that calls `try_send`
  in a loop, one in `send` got 3,491 values into a box of four in a second and the other
  12.8 million.

## Not supported

- A task that awaits room in another loop's box: `send` waits on a thread, and panics on
  the thread of the box's own loop. In an image, where there are no threads, a task awaits
  nothing from another core: its rings are polled and drained by their consumer. Nor is
  there synchronization with interrupt handlers (`exec::interrupt_source` hands off).
- Ending a thread or a job from outside: it can only be asked.
- Reader-writer locks, condition variables, channels that are unbounded or whose size is
  known only at run time.

## Verification

- `sync_test`: the single-core primitives under simulation, deterministic for a seed:
  a channel pipeline with timers, mutex exclusion across suspensions, cancellation of
  each wait before and after its grant, handoff against barging senders and receivers,
  close, a value that was not sent still with its sender, and each primitive destroyed
  after it woke its waiters, under ASan.
- `sync_take_test` (8 cases): turns and guards, however their task ends, limits around
  them, and what `try_send` leaves with its caller.
- `sync_dropped_0` to `_4`: a dropped lock, turn or send is a warning with both compilers,
  and a channel's value whose move may throw does not compile.
- `sync_rings_test` (three shards): the real ring, wake-flag and bell code under the model
  checker (every schedule with up to 3 preemptions, and the wake flag under TSO), then
  real threads, and under TSan on linux-tsan.
- `sync_model_test` (6 cases): the checker itself finds a lost update and a deadlock, its
  search ends when threads wait in a loop, and it refuses a scenario it cannot replay.
- The examples' output, compared line for line.

Per-test evidence is in `tests/README.md`; the mutation specs, each killed, are in
`tests/mutations.json`.

## Benchmarks

2026-12-09, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), clang 20
optimized (linux-clang), median of 5 per run, fastest of 3 runs, under the machine lock
at a 1-minute load average of 1.0 to 1.2. Reproduce with
`tools/bench/collect.py sync_bench`.

| Benchmark | ns/op |
|---|---|
| channel try_send and try_receive | 4.5 |
| semaphore try_acquire and release | 2.6 |
| spsc push and drain, one thread, batches of 32 (per message) | 3.2 |
| mpsc push and drain, one thread, batches of 32 (per message) | 16.2 |
| spsc between two threads, per message | 6.9 |
| mpsc, two producer threads and one consumer, per message (packed cells) | 81.3 to 81.5 |
| the same, cells padded to a line (`cell_layout::padded`) | 68.3 to 70.4 |

Cell padding (`mpsc_ring<T, N, A, cell_layout::padded>`): a cell takes a cache line
instead of 16 bytes (a 1024-cell ring of 8-byte values: 64 KiB instead of 16 KiB), which
saves 15% of a message when two producers contend for neighbouring cells and nothing on
one thread (16.2 ns either way); packed stays the default. Measured the same day:
the caches of two cores, adjacent in one array, each written by its own thread at every
allocation, took 43.6 ns an operation, and 12.1 once each had a line of its own (in
`core-cache`, a library since removed: decision 0040); the multicore example's
per-core counters next to the fields other cores write measured no difference (other
cores write those only when they send a message), so they are not padded.

The 2026-12-07 numbers (5.2 and 2.7, load 4.2 to 6.6) were within noise of these.
