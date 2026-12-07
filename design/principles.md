# Principles

Split out of [architecture.md](architecture.md) sections 3 and 3.1. Where a decision record
refines a principle, the record is linked.

1. **Application is the machine.** A bootable application and the services it needs share one
   execution environment: no kernel/user split, no process model, no POSIX layer, no
   preemptive scheduler. Multitasking is cooperative, written with C++ coroutines.
2. **Independent libraries.** A component never depends on the integrated platform because it
   belongs to the same project. Each library builds, tests and benchmarks on its own.
3. **Completion-oriented I/O.** The in-flight operation owns its buffers. Abandoning an
   operation, requesting cancellation, observing terminal completion and reclaiming memory
   are four distinct events. See [0011](decisions/0011-native-io-api-shape.md).
4. **Strict pay-for-use.** An unselected feature adds no code, object fields, global
   initializers, allocations, atomics or recurring work. Checked by footprint tooling as a
   release gate; see [pay-for-use.md](pay-for-use.md).
5. **Ownership before synchronization.** Single-owner state, move-only handles and explicit
   transfer first. Locks and atomics only where concurrency actually exists (in M1: the
   interrupt handoff).
6. **Locality first.** Hot state is owned by one core; layout and placement are design inputs.
7. **Bounded resources.** Every queue, pool, table and budget has an explicit capacity and a
   documented exhaustion behavior.
8. **Deterministic core logic.** Protocol state machines take time and input as arguments and
   produce output as data, so they run under simulation unchanged.
9. **Capability-based hardware.** Optional device and backend features are discovered and
   exposed as capabilities, never assumed.
10. **Observable by design.** Counters and diagnostics are composable and reachable without
    the subsystem being diagnosed (the serial console does not need the network stack).
11. **Evidence-driven.** Claims about other projects, hardware and standards are research
    records checked against primary sources before they become requirements.
12. **From scratch.** No third-party code in the runtime, networking or protocol cores. Tools
    may use third-party code under a decision record.
