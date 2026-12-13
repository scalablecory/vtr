# sync

Status: preview (0.4.0).

Asynchronous synchronization for one core: `event`, `semaphore`, `mutex` (may be held across
`co_await`) and bounded `channel<T, N>`, in `vtr/sync/sync.hpp`.

Across cores (decision 0029), in `vtr/sync/rings.hpp`, which only multicore compositions
include: `spsc_ring<T, N>` and `mpsc_ring<T, N>` (bounded, `try_push` failing when full,
batched `drain`; values moved through, a lease included; `mpsc_ring::try_push_with`
writes a value in its cell, so a large one is not built and then copied) and `wake_flag` (the consumer
says it is about to sleep, a producer that sees it rings the consumer's doorbell: no lost
wakeup, one doorbell per sleep). The header states each linearization point, memory
ordering and progress guarantee; the atomics are a policy so the model checker can run
the real code.

Example: `examples/sync_example.cpp` (a producer and a consumer over a bounded channel).

Untrusted input: none
Footprint gate: `sync_footprint`

## Targets and profiles
Header-only, portable; depends only on `executor`. Freestanding-clean.

## Ownership and lifetime
Waiters are intrusive nodes in the awaiting frames; destroying a waiting coroutine removes
its node, from the wait list or, if it was already woken, from the executor's ready
queue. A semaphore unit handed to such a waiter goes to the next waiter. A channel value
handed to it goes to the next receiver or back to the front of the channel. A channel owns
queued values; destroying it destroys them.

## Cancellation
Every wait takes an `io::cancel_token`. A canceled semaphore wait acquires nothing; a
canceled channel receive returns `nullopt`, a canceled send returns `error::canceled`.

## Locality and concurrency
Single core, no atomics. Wakeups are posted to the executor in FIFO order; signaling is
safe from any callback on the owning core, never from interrupt context (use
`exec::interrupt_source`). Semaphore units and channel values are handed to the woken
waiter before it runs, so a later caller (`try_acquire`, `try_send`, `try_receive` or a
new awaiter) cannot take them: a woken waiter always gets what it was woken for, and
waiters are served in arrival order.

## Allocation
None. Channel storage is inline (`N` slots).

Fixed limits: a `channel<T, N>` holds N values; waiters are intrusive (no limit, no
storage). No coroutines: waits are awaiters and take no frames.

## Known hazards
- **Single core only (sync.hpp).** No primitive in sync.hpp is safe across cores or from
  an interrupt handler; they rely on the executor running one task at a time. Across
  cores use the rings.
- **An mpsc producer preempted mid-push delays the consumer** at that cell (lock-free,
  not wait-free; later values wait behind it, in order).
- **The model checker is bounded**: up to 3 preemptions, sequentially consistent, with a
  scheduling point before and after each atomic operation (so a publication made before
  the value is written is caught: the phase 7 review's mutant of both rings fails it). The
  rings' acquire and release orderings are checked by the threaded tests under TSan, and
  the threaded tests also run on linux-aarch64 (qemu-user, 2026-12-09). That run is not
  proof of AArch64's weaker ordering: qemu-user on an x86 host executes with the host's
  stronger order, so Arm hardware (phase 14's hosts) is the first real check.
  `wake_flag`'s fences are proved by the model's TSO mode (a store delayed until the
  next fence: without either fence a wakeup is lost) and exercised by a threaded
  lost-wakeup test, which alone would not catch a missing fence (on this machine a
  fence-less flag lost no wakeup in 2 million rounds).
- **No deadlock detection.** A `mutex` may be held across suspension, so two tasks that
  take two mutexes in opposite orders, or a holder that waits on a task waiting for its
  mutex, wait forever; nothing reports it. Take mutexes in one order.

## Pay-for-use
Header-only; unused primitives cost nothing.

## Not supported

- Awaiting across cores (the rings are polled and drained by their consumer; an awaitable
  cross-core channel is not provided), and synchronization with interrupt handlers
  (interrupts hand off through `exec::interrupt_source`).
- Reader-writer locks, condition variables, unbounded channels.

## Verification
`tests/sync_test.cpp`: a multi-producer channel pipeline with timers run deterministically
under simulation (identical trace hashes for a seed), mutex exclusion across suspensions,
cancellation of event and semaphore waits, channel handoff against a barging sender and a
barging receiver, and queued senders failing on cancel and close.

`tests/rings_test.cpp` (`sync_rings_test`, run as three shards, `sync_rings_test_1` to
`_3`): the real ring and wake-flag code under the
model checker in `tests/model.hpp` (every schedule with up to 3 preemptions: spsc three
values into two cells, 1450 schedules; mpsc two producers racing for two cells, 29776;
the wake flag with two producers and a consumer going to sleep, 85150, and under TSO with
one producer, 1196; each checks order, conservation and no lost wakeup). Each was shown
able to fail: without the spsc full check, with the mpsc claim as a load and a store
instead of a CAS (a value lost), with a wake flag that never rings (a lost wakeup),
without either of the wake flag's fences (TSO), and with either ring publishing before it
writes the value (all seven killed again on 2026-12-12, after the checker moved to
fibers). The model threads are fibers on one OS thread, so the run is CPU-bound and does
not slow down with the machine's load: 7 s on linux-gcc and 15 s on linux-asan at load
7 (2026-12-12; 126 s on linux-gcc at load 20 when each step was a handoff between OS
threads). Then real threads: a million values through
an spsc ring and four producers through an mpsc ring, in order, none lost; under TSan
(linux-tsan), where a relaxed instead of release publication is reported as a race.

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
core-cache's per-core caches, adjacent in one array, ran 3.6 times slower from two threads
than from one until each was given a line (core-cache README); the multicore example's
per-core counters next to the fields other cores write measured no difference (other
cores write those only when they send a message), so they are not padded.

The 2026-12-07 numbers (5.2 and 2.7, load 4.2 to 6.6) were within noise of these.
