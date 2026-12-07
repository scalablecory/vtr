# executor

Status: not started (single core in Phase 2; multicore in Phase 7).

Cooperative coroutine execution: one executor per core, lazy move-only tasks, structured
scopes with cancel and join, execution budgets, bounded I/O polling, race-free idle
transitions, and policy-selectable frame allocation including fixed-capacity storage for
no-heap builds.

Cross-core scheduling and shared tasks are opt-in. No hidden threads, no mandatory type
erasure.
