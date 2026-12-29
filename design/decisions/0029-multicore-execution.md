# 0029: Multicore execution, shared state, locality and heap topology

- Status: accepted (by the owner, 2026-12-08); item 11's remote return amended, for the
  general heap only, by [0205](0205-general-heap.md); its library for items 11 and 12
  removed on 2026-12-24 ([0040](0040-allocator-family-and-frame-allocation.md), second
  amendment); items 1, 9 and 10 amended by [0289](0289-a-program-on-every-core.md), for
  the hosted programs of `net::run_on_every_core`
- Date: 2026-12-08
- Phase: 7
- Governs: `examples/multicore-http/`, `examples/multiqueue-http/`,
  `hal/linux/topology-linux/`, `hal/linux/uring/`, `hal/windows/iocp/`,
  `libraries/core/allocators/`, `libraries/core/sync/`, `libraries/core/telemetry/`,
  `libraries/io/executor/`, `libraries/net/netstack/`

## Context
Phase 7 (M2) adds one executor per core with bounded cross-core queues and targeted
wakeups, core-local allocator caches with batched remote frees, topology discovery, and
multicore stress tests and model checking. Its "decisions to close" list four that depend
on each other: multicore scheduling, shared-state and reclamation policy, locality policy
(first cut), heap topology. One record settles them together.

Constraints already fixed elsewhere:
- Single core first, multicore additive (CLAUDE.md, decision 0016): the single-core
  profile carries no cross-core queues and no atomics beyond the interrupt handoff.
- Pay-for-use (decision 0009): an unselected feature adds nothing.
- The architecture draft (sections 7.1 to 7.4) proposes one pinned executor per selected
  core with core-local state, bounded batched cross-core messaging, opt-in task movement,
  and remote-return queues for cross-core frees; it rejects mandatory work stealing.
- No hardware before phase 14: everything is tested hosted (threads pinned to CPUs) and
  under QEMU with `-smp`.

## Alternatives
- A. Shared-nothing per-core executors (thread-per-core): each core runs its own
  `exec::executor` with its own timers, I/O backend, pools and heap cache; cores talk only
  through bounded queues; a task never moves. Load balance comes from distributing
  connections at accept time (kernel `SO_REUSEPORT`, or device RSS on native).
- B. A, plus opt-in work stealing of tasks marked movable. Needs atomics on every ready
  queue, frames allocatable on one core and freed on another, and timers that follow a
  task: cost on the hot path of every task in a stealing executor.
- C. One shared ready queue (global scheduler). Simple balance, contention on every
  scheduling decision; rejected by the architecture's locality requirement.

## Decision
A for phase 7; B stays out until a measured imbalance needs it (recorded under Revisit).

Scheduling:
- **1.** `exec::executor` is unchanged and stays single-threaded. A multicore composition owns N
  of them, one per selected logical CPU, each on its own pinned thread (hosted) or its own
  core (native, started by the platform's application-processor bring-up).
- **2.** Cross-core messages go through `sync::spsc_ring<T, N>` (one per ordered pair that
  talks) or `sync::mpsc_ring<T, N>` (many producers into one core), both bounded, with a
  `try_push` that fails when full (the caller decides: drop, retry later, or backpressure)
  and batched `drain`. A message is a value (`T` trivially relocatable) or an owned lease;
  never a reference into another core's state.
- **3.** Targeted wakeup: each executor's idle source gains a doorbell. Hosted: an `eventfd`
  (or an io_uring `MSG_RING`) per executor; native: an IPI to that core's APIC. The
  producer rings only when the consumer has published that it is about to sleep (a
  sequence-checked flag: no lost wakeup, no doorbell per message).
- **4.** Tasks and coroutine frames are core-affine: created, resumed and destroyed on one core.

Shared state and reclamation:
- **5.** Default is ownership transfer: data crosses cores by moving it through a queue.
- **6.** Read-mostly configuration is published as an immutable snapshot with an epoch per core
  (each core advances its epoch at its loop's quiescent point; a snapshot is freed when
  every core has passed the epoch it was replaced in). No reference count on reads.
- **7.** Shared mutable state needs a record of its own in the library that adds it, stating
  linearization points, memory ordering (for AArch64 too), progress and reclamation.
- **8.** Buffers: `lease` stays core-local; a lease sent to another core is returned to its
  pool through that pool's remote-return queue (below), never freed in place.

Locality (first cut):
- **9.** Placement is explicit in the composition: which CPUs run executors, which device queue
  or listening socket each one owns. `topology` reports CPUs, SMT siblings, caches and
  NUMA nodes (hosted from sysfs; native from ACPI MADT and SRAT; simulated for tests) and
  offers a default: one executor per physical core of one node, SMT siblings unused.
- **10.** Connections stay on the core that accepted them. Hosted: one `SO_REUSEPORT` listener per
  executor. Native: one virtio-net queue pair per executor with RSS where the device
  offers it, else software steering by flow hash on core 0 (measured, recorded).

Heap topology:
- **11.** A backing memory provider per NUMA node; per core, a size-class cache over that node's
  heap (frames, pools and general allocation). Allocation and local free touch only the
  core's cache (no atomics). A free of memory owned by another core goes into a per-core
  batch and is sent, when the batch fills or the loop goes idle, through an MPSC
  remote-return queue to the owner, which frees it locally.
- **12.** Teardown order is fixed: stop producers, drain every remote-return queue, then free the
  caches; an executor that has stopped is never the destination of a free.

Single-core profile:
- **13.** None of the above is linked unless a composition selects more than one executor: the
  queues, doorbells, epochs and remote-return paths are separate targets or
  `if constexpr` branches; footprint tooling checks that the M1 images and the
  single-core `sizeof` of hot types do not change (phase 7 exit criterion).

## Consequences
- Easier: per-core code is today's single-core code; most libraries need no change;
  correctness arguments stay local, with the shared parts few and named.
- Harder: imbalance between cores is not corrected (one busy connection loads one core);
  a device with fewer queues than cores needs software steering; every cross-core path
  needs a bounded queue and a full-queue policy.
- Pay-for-use: zero for single-core compositions (checked); multicore compositions pay
  queues, one doorbell per executor and per-core epochs.
- Revisit (B) if the stress and benchmark runs show sustained imbalance that accept-time
  distribution cannot fix; revisit the remote-return batching if its latency holds memory
  too long under the soak.

## Evidence
- `design/architecture.md` sections 7.1 to 7.4 (draft).
- Decision 0016 (single-core scheduling) and CLAUDE.md's "single core first" rule.
