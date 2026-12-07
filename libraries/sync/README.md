# sync

Status: not started (async primitives in Phase 2; cross-core queues in Phase 7).

Async mutex, semaphore, notification and bounded channels, plus bounded SPSC and MPSC queues
for cross-core messaging. Every shared structure documents its linearization points,
memory-ordering requirements, wakeup races, cancellation behavior and fairness.
