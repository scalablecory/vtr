# M5 ordinary SEND and adapter chunks: worker self-review

Date: 2026-12-20. Task: phase11b current-main PRV-02 boundaries.
Branch: `codex/m5-exchange-bounds`; final report commit `49760646`.
Main merge: `56085a56593c70c27302fcc0635d1bd3363eb650`.
Lead merge notes: no conflicts or runtime fixes. Postmerge deps actual0/109s,
1243 tool tests86.754s,120 libraries/0 errors,162 specs5559 entries valid,
source2038; push passed. I fast-forwarded to checked main before this review.
No prototype source adoption; the conditional carry-over remains open.

## Process

I would map each changed implementation to its actual selected consumer before the
first capture. The HTTP exchange executable selects the ordinary exchange and the
opposite adapter. It therefore measured the SEND repair, not the changed borrowed
write pump. The lead caught that distinction before any false cost claim. The actual
simulation exchange executable supplied the selected pump capture and functional
consumer coverage. Both comparisons now name the instantiation they establish.

The private noncoroutine cursor was a useful bounded seam. It owns logical offset,
remaining count and final-option selection; the coroutine drives those transitions
with fresh representable borrowed regions. Small-cap tests cover multi-chunk state
without inventing a huge span or adding a public test policy. Actual default-cap
coroutine tests separately establish partial/error/cancel/shutdown behavior.

## Inefficiency

Several early warm commands used a one-second initial wait, yielding just before a
two-to-eight-second job finished. The lead then performed a process observation and
resumed me solely to collect the owning exit. Using the permitted longer initial
wait for these known small selections eliminated that unnecessary orchestration.
Long mutation/gate jobs still needed explicit handoffs and actual owning exits.

The coarse selector estimated167 entries at2.6h. The lead correctly rejected that
as an instruction to execute everything. Current adapter33 and ordinary28 entries
needed fresh evidence;74 pure async entries had an exact unchanged closure. The
remaining32 uring entries were cheap enough to replay rather than reconstruct a
historical linked closure. Their actual253.33s was still material and recorded.
The estimator's six image entries were six TAP namespace wrappers, not QEMU boots.

Historical metadata never became a hold. The retained record had summary objects,
not raw mutation objects; my first equality query used the wrong shape. Direct
comparison to checked26b and all50 captured input hashes/four normalized commands
resolved it. The original historical preset/argv/raw-log limitation remains explicit.

## Rework

The first length mutant replaced the clamp expression with remaining, making its
maximum constant unused under warnings-as-errors. It was invalid, not a kill.
Preserving use of that constant while restoring the unbounded result produced a
valid mutant which the numeric oracle killed. Initial invalid and corrected runs
remain separate; the final fixture refresh compiled/killed all three new entries.

Release preflight found an unlisted private header and a wrongly named new test
source. Renaming/listing fixed both; the failed release step was rerun, then the
whole combined gate passed. A git-add command also named the already moved path,
so only the previously staged rename entered that commit. I inspected status and
committed the remaining CMake/README changes immediately; no change was lost.

The lead caught a fixture lifetime bug: a test-local callback context could unwind
before fixture cleanup drained the real operation. Moving the context into the
fixture made it survive cleanup on assertion failure. Three new proofs were
refreshed; the unchanged old25 ordinary proofs were not replayed unnecessarily.

The lead also caught a guarded aggregate's potentially narrowing 2^32 initializer
on32bit: non-template if-constexpr does not make every discarded construct valid.
An explicit conversion fixed the test without a new runtime/cross-build campaign.

## The work product

The ordinary state moved unchanged into a private header; the extracted completion
body remains under the existing event lifetime wrapper. Tests use real small socket
and ring resources, including a real posted remainder whose result alone is scripted.
Their terminal and send-count assertions do not rely on a cleanup crash.

The correction has real selected cost. Existing sim pump frame records grew
GCC440->472 and Clang248->264 bytes. The number/policy of allocation call sites did
not change; that is distinct from physical frame allocation size. Selected simulation
text grew192/336 bytes, while unselected ordinary HTTP ELFs stayed byte-identical.
No further refactor is warranted solely to hide this measured correctness cost.

The full combined gate passed235.80s, including deps106.9s and Tidy25 units13.6s.
The current uring60 ledger is57 kills/3 expected; async107 is mixed historical/current
104 kills/3 expected. Those labels and the retained metadata caveat belong beside
the counts, not only in session history.

## Scripts and tools

The existing mutation selection estimator should classify oracle commands by their
actual execution path: a named CTest wrapper is not automatically an image. Its
six TAP entries distorted the scope impression before the commands were inspected.
Extend the estimator's existing output rather than adding a separate scope command.

The existing frames.py supplied actual selected frame records quickly once the
correct consumer was identified. My initial GDB type query found no frame types;
using the established tool first would have avoided that dead end. Frame member
output was broader than necessary; a tighter pump regex should precede large reads.

## Instructions

The brief's requirement to prove numeric helpers on the actual production path was
valuable. A separate arithmetic function alone would not establish zero progress
ending current/queued writes, nor the adapter's final-option transition. The lead's
clarification, "cursor seam ... owns ALL chunk/partial/final-option transitions",
kept the tests and implementation aligned without a test-only public size knob.

The rule "a continuation brief carries one compact current inventory" worked: exact
owning sessions, selected entries, log paths and source identity made each resumption
concrete. A longer initial wait for small warm commands would make it cheaper.

## Recommendations

- [brief] Map each adapter direction to an actual instantiated consumer before
  authorizing selected cost captures; two opposite adapters need different witnesses.
- [tests] Any callback context referenced during cleanup must be owned beyond that
  cleanup, including timeout/assertion unwind paths; test-local declaration order
  can invalidate an otherwise legitimate real-resource fixture.
- [tool] Refine mutation estimator classification for named CTest namespace wrappers;
  report TAP execution separately from emulator/image boots.
- [process] Use the supported longer initial wait for verified warm small jobs;
  retain explicit live-job handoffs for jobs that genuinely remain running.

Recommendations only. No additional runtime, rules, tools or scope changes here;
no jobs, push, artifact cleanup or worktree removal.
