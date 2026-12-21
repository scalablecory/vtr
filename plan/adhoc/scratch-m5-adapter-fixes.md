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
Initial checkpoint: no build had run; named plans were due before launching.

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

PRV-01 implemented with stable reference-counted state, external awaiter references,
internal detached shutdown and consume-once native exception preservation. Close/abort,
moves, destruction, synchronous completion, delayed completion, native error/EOF
precedence, retained read bytes and closed-operation precedence have ordinary controls.
Current async_io_test88 passes GCC/Clang. First affected15 proof had14 kills/one
survivor (runtime not recorded); its external-handle oracle was strengthened.
Final affected19: all built,12 clean oracles,19 killed,0 invalid; actual117.31s.
The new isolated allocation test passes2 cases on GCC/Clang/ASan; state refusal/retry,
one state allocation, two shutdown frames and last-reference release are verified.
Its3 new mutants all built/killed,2 clean oracles,0 invalid; actual13.33s.

Remaining: final ASan/consumer closures, release/lint/deps, full component gate,
final cost capture/report, then remove this scratch file. Named gate scope inspected:
hosted6 tests/12 build steps per preset; five cold link-probe selections total656
steps (133/133/134/128/128). Standalone is due because component CMake changed.
