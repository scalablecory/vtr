# Phase 1: Core primitives and simulation

Goal: the vocabulary every I/O library shares, testable deterministically from day one.

Libraries: `buffer`, `allocators`, `pools`, `async-io` (contracts only), `time`, `simulation`.

- [x] `buffer`: exclusive owned buffers and leases, borrowed views, retained slices, local
      (non-atomic) and shared (atomic) reference counting, chains and cursors, scatter/gather
      vectors, static storage. Hooks for DMA and registered memory without implementing them.
- [x] `allocators`: backing-memory provider interface, a hosted provider, arena, and the
      interface for independent heaps. A full general-purpose heap can follow later.
- [x] `pools`: typed object pools and bounded buffer pools with move-only leases, checked
      ownership transitions and separate accounting of live, cached and reserved bytes.
- [x] `async-io`: operation lifecycle and completion contracts for stream, datagram, packet
      and block I/O; cancellation model; stale-completion protection; capability discovery.
- [x] `time`: monotonic clock abstraction, deadlines and a timer structure behind an interface
      that lets the timer design be changed later.
- [x] `simulation`: virtual clock, seeded randomness, deterministic event ordering, a
      simulated completion backend, a virtual packet network, fault injection and trace
      replay.
- [x] A minimal coroutine `Task` sufficient to drive the simulation and the cancellation
      tests. Where it lives is a phase 1 decision; it must not drag a scheduler into
      `async-io`. It lives in the new `coro` library (decision 0013).
- [x] Cancellation and lifetime test suite: inline completion, completion before, during and
      after suspension, abandoned operations, late completions, pool reuse.

Decisions to close: shared buffer model; native I/O API shape; coroutine ABI and frame policy
(first cut); allocation API; timer architecture (interface). Closed by decisions 0011 to
0015.

Exit criteria: the cancellation and lifetime suite passes under simulation and sanitizers;
buffer and pool hot types have asserted sizes; `buffer`, `pools` and `time` build
freestanding.
