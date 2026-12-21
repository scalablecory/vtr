# Adapter lifecycle repair

Scope: phase11b PRV-01 terminal shutdown ownership and PRV-04 pending read guard.
Keep main's local-token contract and borrowed write lifetime requirements.

1. Trace contracts and callers; reproduce pending unawaited read and delayed close.
2. Repair the local read guard, retaining completed-unawaited behavior; prove pending,
   readiness, cancellation and resumed controls on both compilers and ASan.
3. Propose shutdown lifetime/error state and selected/unselected cost to the lead
   before shared storage or public API changes. Implement the agreed bounded design.
4. Run named plans before selections, affected mutation proofs, component gate,
   release/lint and consumer checks; record actual costs and remaining gaps.

Initial source/size preflight passes for both adapter headers and adapter tests.
No build has run; inspect named plans for cold scope before launching.

PRV-04 progress: original pending-drop regression failed on GCC (build3.1s,
test0.9s). Local guard and completed/canceled/starved reuse control pass all77
async_io_test cases on GCC, Clang and ASan. Narrow mutation selection built3,
clean baseline1, killed3, invalid0; final actual20.5s. Initial selection exposed
a masked second-reader oracle; pre-canceled ready reads now isolate that guard.
Component gate and consumer closure remain due with the whole repair.

Lead approved PRV-01 stable owned state, constructor allocation/noexcept change,
retained references for externally issued operations and shutdown coroutine, and
preserving arbitrary native exceptions. Native coroutine-frame allocation policy
panics; only state allocation is a recoverable constructor allocation failure.
Inspect exact detached/frame APIs and static-cost targets before implementation.
