# 0016: Single-core scheduling policy and frame policy for freestanding builds

- Status: accepted (single core). The frame policy is replaced by 0040 (accepted
  2026-12-10): the platform installs a page region and frames come from the
  default pool. The timer storage is amended by [0093](0093-intrusive-timer-heap.md)
  (proposed): the heap is intrusive, `fixed_executor<N>` is gone and arming cannot fail.
  When the loop sleeps is amended below (2026-12-31).
- Date: 2026-12-06
- Phase: 2
- Governs: `libraries/core/sync/`, `libraries/io/executor/`, `libraries/io/simulation/`

## Context
Phase 2 needs a cooperative scheduler that runs the same way on Linux (over io_uring),
under simulation and freestanding (REQ-P1, REQ-S2). Multicore (phase 7) must be additive.
Decision 0013 settled the task type and frame resources.

## Alternatives
- Work-stealing or thread-pool scheduler now: atomics and cross-core queues in every build,
  violating pay-for-use for the single-core profile.
- Executor owning I/O backends (a "runtime" object): couples `executor` to `uring`, which
  the dependency rules forbid.
- Executor that polls typed sources supplied by the caller (chosen).

## Decision
- One `exec::executor` per core, non-thread-safe. FIFO intrusive ready queue of
  `schedule_node`s embedded in awaiting frames (no allocation to schedule). Timers are
  `time::timer_node`s in a fixed-capacity heap supplied by the caller (`fixed_executor<N>`).
- `exec::run(ex, task, blocking, polled...)` is the loop: run up to 64 ready tasks, fire due
  timers, poll every source; only after a full pass with no progress does it call
  `blocking.wait(next_timer)`. Exactly one source may block; the others are polled.
  Sources are template parameters: no virtual dispatch, no registration.
- Wakeups from callbacks (timers, cancellation, primitives in `sync`) always post; nothing
  resumes a coroutine inside a callback. I/O completions resume inline from the backend's
  poll, which runs on the loop.
- Structured concurrency: `task_scope` (spawn, cancel, join), `when_all` (in `coro`),
  `exec::when_any` (separate header). Detached tasks are counted (`live_tasks`).
- Interrupt handoff: `exec::interrupt_source` holds one `std::atomic<uint64_t>` of raised
  lines; handlers only `raise()`. The loop polls it to post waiters. Raises coalesce.
  This is the only atomic in the single-core profile. Idle: the platform checks
  `pending()` with interrupts disabled before `sti; hlt`.
- Stall detection: optional threshold (clock read around each resumption only when set),
  counted in stats with an optional hook.
- Frame policy for freestanding builds: frames come from `vtr_frame_allocate` (platform
  hook) unless a coroutine passes `std::allocator_arg, resource`; the M1 image backs the
  hook with a free-list heap over the UEFI memory provider. Allocation failure panics;
  bounded frame pools remain available per coroutine (decision 0013). The no-heap profile
  (phase 8) will make bounded storage mandatory.

## Amendment (2026-12-31): the loop sleeps after a pass in which its sources had nothing
Status: proposed. It replaces "only after a full pass with no progress" above.

The loop fires the timers, runs the ready tasks, then polls every source. It goes round
again when a source had something or a task is ready, and else sleeps. Before, a timer
that fired or a task that ran counted too, so each sleep had a second pass before it that
found nothing.

**Reason.** That pass costs a look at every source for each sleep. And it took io_uring's
new operations to the kernel in a call of its own, just before the call that sleeps, so
the two could not be one (`plan/adhoc/phase-16-enters.md`).

**Why it is not needed.** Timers and tasks come before the polls of the same pass:

| What happens in a pass | Where it is seen |
| --- | --- |
| a timer fired, a task ran and gave work to a source | that source's poll, later in the pass |
| either made a task ready, or the pass ended with its budget | `has_ready()`, before the sleep |
| either armed a timer | the deadline, read last; one in the past ends the wait at once |
| a source had something (and may have resumed a task that gave work to another) | its `poll()` returned true: another pass |
| a source posted a task | `has_ready()`, whatever its `poll()` returned |
| a source put work off | its `next_deadline()`, read before the sleep |
| another core's message, after the source was polled | the blocking source's own look in `wait()` |
| an interrupt or a completion, after the last poll | the same: interrupts off, the ring, the port |
| `done()` became true | asked again before the sleep |

So a source keeps one rule: `poll()` returns true when it did anything that another source
could see. And `done()` only asks: it is called up to twice in a pass, and what it did
would not be looked at before the sleep. Each source in the tree was read for the rule:

| Sources | What `poll()` says, and what it puts off |
| --- | --- |
| `uring` | completions; new operations stay for `wait()`, which submits them, or for the next `poll()`; a descriptor that is closed submits them first (repaired) |
| IOCP, RIO, I/O rings | completions; `wait()` passes its sources once more itself |
| `netstack` | packets, timers, tasks resumed; what is left of a turn makes `next_deadline()` due at once |
| `net-config`, `on_core`, `exec::program` | messages and doorbells; `wait()` asks each card and seat itself |
| virtio (network, disk, card) | used buffers; asks for the interrupt, then looks at the ring again |
| NVMe, e1000, the BCM2835's SD host | completions, and buffers written back; time-outs in `next_deadline()` |
| SDHCI, GEM | the same; they also wait for a busy card, and for a transmitter that stops, which no interrupt tells: now in `next_deadline()` (repaired) |
| xHCI, DWC2 and what is on USB | events, transfers begun and ended |
| Hyper-V: VMBus, NetVSC and its lanes, StorVSC, the clock | packets and messages; `before_sleep()` opens the channels and looks again |
| bus and sound controllers (SPI, I2C, I2S, DMA, PWM, ADC) | what ended, each by an interrupt. Most name their time limits `next_due()`, which the loop does not ask for (`plan/phase-13f-peripheral-drivers.md`) |
| `interrupt_source` | lines raised; the platform checks `pending()` with interrupts off |
| `sim::world` | events that were due; `wait()` runs the next |

Three had leaned on a pass more than they were promised. A frame for a TAP that was given
in the last pass before the program closed it was lost. SDHCI and the GEM waited for a
register, returned false and named no time: the second pass, which came at once, hid that
for a short wait only. A loop of one's own takes the rule from `exec::turn`. TLS, HTTP and
the file systems are no sources: they run in tasks. As a trial, the loops over
`sim::world` and the tests' own polled once more before every sleep that followed a task
and stopped the program if that found anything. What it found was in the simulated Hyper-V
machines: an interrupt that came between the poll and the sleep did not end the sleep, as
it does on the real one. They ask the model for it now. A second trial, over `uring`, IOCP
and RIO, found no sleep that lasted although there was work
(`plan/adhoc/phase-16-enters.md`, "Row 1, built").

**Alternative.** `uring` could have asked to be polled last, or told the loop that it
holds operations. Either would have been a second thing for a source to say, for one
source.

## Consequences
- The single-core build has no locks and one atomic word per interrupt source.
- Cancellation is explicit (tokens), so every awaitable that can block takes a token.
- Revisit for phase 7: per-core executors with bounded mailboxes; spawn-on-other-core is a
  separate type, not a mode of this one.

## Evidence
When the loop sleeps: `libraries/io/executor/tests/executor_idle_test.cpp`, a case for
each row of the amendment's first table, and random tasks beside a loop that looks twice.
`libraries/io/executor/tests` (ordering, timers, cancellation, stalls, simulated and
threaded interrupts under TSan), `libraries/core/sync/tests` (deterministic pipeline with
trace hashes), freestanding probe compiles all headers.
