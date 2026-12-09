# Phase 2: Executor, synchronization and io_uring

Goal: a single-core cooperative scheduler and the first real I/O backend. The executor must
run identically on Linux over io_uring, on the host under simulation, and later freestanding
on QEMU.

Libraries: `executor`, `sync`, `uring`.

- [x] `uring`: native io_uring implementation (no liburing dependency) with safe operation
      APIs over the phase 1 contracts: ring setup, submission and completion, cancellation,
      timeouts, and TCP stream, UDP datagram and plain file-descriptor read/write operations.
      Feature probing with fallbacks from the start; multishot, provided buffers and
      registered buffers are added in phase 7 behind the same capability model.
- [x] Contract test suites for stream and datagram I/O, run against both `uring` and the
      simulated backend. The same suites are reused for native TCP and UDP in phase 4.
- [x] `executor`: lazy move-only tasks, structured scopes with cancel and join, execution
      budgets, bounded polling of I/O sources, race-free idle transitions, frame allocation
      hooks and fixed-capacity frame storage.
- [x] `sync`: async mutex, semaphore, notification and bounded channels.
- [x] `when_all`, `when_any`, task groups, timers and `yield()` as separately selectable
      facilities.
- [x] An interrupt-safe completion handoff interface, exercised on the host by a simulated
      interrupt source.
- [x] Stall detection and basic task diagnostics.
- [x] Freestanding build of both libraries.

Multicore scheduling, cross-core queues and topology are deferred to phase 7 and must be
additive: the single-core profile stays free of them.

Decisions to close: runtime scheduling policy (single core); coroutine frame policy for
freestanding builds.

Exit criteria: several concurrent tasks with timers, channels and cancellation run
deterministically under simulation; a TCP echo server and a UDP echo server run on Linux
over io_uring and pass the contract suites; `uring` is usable without `executor` and the
reverse; the single-core profile contains no atomics or locks beyond the interrupt handoff.
