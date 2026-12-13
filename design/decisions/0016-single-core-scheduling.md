# 0016: Single-core scheduling policy and frame policy for freestanding builds

- Status: accepted (single core). The frame policy is replaced by 0040 (accepted
  2026-12-10): the platform installs a page region and frames come from the
  default pool. The timer storage is amended by [0093](0093-intrusive-timer-heap.md)
  (proposed): the heap is intrusive, `fixed_executor<N>` is gone and arming cannot fail.
- Date: 2026-12-06
- Phase: 2
- Governs: `libraries/core/sync/`, `libraries/io/executor/`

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

## Consequences
- The single-core build has no locks and one atomic word per interrupt source.
- Cancellation is explicit (tokens), so every awaitable that can block takes a token.
- Revisit for phase 7: per-core executors with bounded mailboxes; spawn-on-other-core is a
  separate type, not a mode of this one.

## Evidence
`libraries/io/executor/tests` (ordering, timers, cancellation, stalls, simulated and
threaded interrupts under TSan), `libraries/core/sync/tests` (deterministic pipeline with trace
hashes), freestanding probe compiles all headers.
