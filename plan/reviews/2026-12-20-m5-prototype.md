# Fresh prototype functional review

Index: ids `PRV-`. Subject: M5 I/O prototype functional correctness.

Source baseline: `80b574b314eb7897791e5d756a5e2338111fad5f`.
Read inventory: [durable source/case inventory](2026-12-20-m5-prototype-read-inventory.md).
Reviewer handoff: `23ac977f`. Lead dispositions are recorded in phase11b; they do
not close the prototype verdict or M5. The proposed homes below are the reviewer's
handoff recommendations, with current status owned by the phase plan.

## PRV-01 — confirmed: shutdown adapter reclaims before terminal completion

`libraries/io/async-io/include/vtr/io/detail/stream_adapters_impl.hpp`,
`stream_as_byte_stream::shutdown_write` and `close`: shutdown stores an issued
native write; close calls the inner close and immediately destroys that awaiter.
The stream contract requires awaiting pending operations through terminal completion.
For an implementation whose close requests completion from a later event, the
adapter trips the existing outstanding-operation guard.

Repro: adjacent `.patch`, case `async-io stream_as_byte_stream: shutdown waits for
terminal close`. It uses actual queue_stream write awaiters and stream_ops guards;
its only selected behavior is delaying close completion to complete_write/poll.
The handler performs no invalid memory access. The normal-completion assertion runs
in holds_in_child; the child aborts at the existing operation guard before the
fixture performs its later completion. Unlike the existing synchronous-close queue
case, this checks cancellation/close separately from reclamation.

This is a valid generic stream behavior: stream.hpp says close ends outstanding
operations, each still to be awaited; exchange.hpp explicitly promises operations
pending at close end from a completion or kick. exchange.cpp close_exchange cancels
kernel operations and leaves pending sends until on_send. incremental_stream.cpp
close_incremental likewise leaves sending intact until its completion. The fixture
does not claim that an isolated empty shutdown always waits in those concrete
backends; their shutdown can instead queue behind an earlier pending write.

Evidence: GCC14 `python3 -u tools/check.py test async_io_test 'shutdown waits for
terminal close' -p linux-gcc`; inspected plan 3 steps, actual build 3.0 s;
focused test 0.3 s, 1 case/1 failure, actual owning process exit 1.
Durable log: `/tmp/vtr-m5-prototype-review-scratch/shutdown-delayed-close-gcc.log`.
Original test log: `build/logs/linux-gcc-test-async_io_test.failed-20261220-200940.log`.
No production fix or unchanged broad-proof replay performed.

Proposed disposition/home: M5 phase11b contract/verdict blocker, adapter shutdown
ownership fix unit with this failing regression. Lead disposition pending; this
finding may not be closed only in this report.

## PRV-02 — plausible: ordinary exchange truncates a size_t write length

`hal/linux/uring/src/exchange.cpp:134` directly casts remaining bytes to uint32;
on_send at247 only advances positive results and pumps again on zero. The public
stream span contract states no UINT32 length ceiling. At a remaining length of
2^32 this constructs a zero-length SQE, leaving progress unchanged after a zero
CQE. The separately selected incremental stream clamps each submission and fails
zero progress; its bounded helper proofs do not cover this ordinary path.

No valid bounded submission oracle for the ordinary private function was found.
No giant allocation, fabricated invalid span or network run was performed. This
remains plausible static reasoning, not a confirmed runtime defect. Proposed home:
M5 phase11b contract/verdict fix unit; expose a bounded submission-size/progress
seam used by the actual ordinary path and test UINT32 boundaries there.

## PRV-03 — documentation: ownership-table lifetime missing from public header

`libraries/core/buffer/include/vtr/buffer/lease.hpp:33` retains table and context
without stating their lifetime at its owned constructor. README correctly says
the static table and source outlive every part, including detached/reconstructed
ownership. Header callers should not have to discover that obligation elsewhere.
This is a textual contract gap, not an observed lifetime failure. Current direct
callers use static/namespace constexpr tables, and traced contexts cover release.
Proposed home: same M5 documentation fix unit; add the full lifetime contract to
the constructor/raw ownership documentation. No runtime repro is claimed.

## PRV-04 — plausible: pending read can be dropped before awaiting

`detail/stream_adapters_impl.hpp:42` checks only suspended_ on read destruction.
An issued read marked outstanding by mark_reading can be await_ready-false yet
dropped before await_suspend without the promised panic. The shared abandoned_read
case destroys a coroutine only after suspension. No new repro was executed; the
safe guard-only case cost request remains unapproved at this handoff. Proposed home:
same M5 adapter fix unit, with a separate issued-but-unawaited pending-read case.
Do not count this as a confirmed failure or combine it with the completed-read
drop question already recorded in phase11b.

## Closeout answers and claim boundaries

1. Unwritten contracts: PRV-03 is the header omission; source geometry and raw
   reconstruction/release-only distinctions are otherwise explicit. The HTTP
   handler-watch target is cleared before its source dies and outstanding watch
   is joined during native_finish; flags sampled inside a handler alone would not
   prove this. No lifetime proof is inferred from HTTP138/139 survivors.
2. Contracts without cases: existing shutdown case covers synchronous close;
   PRV-01 supplies the missing delayed-terminal-close case. Ordinary exchange
   size_t-to-SQE length and zero-progress boundaries lack a bounded real-path case
   (PRV-02). Universal split support, unsupported sources, exhaustive mmap/state/
   unregister refusal and adjacent-record coverage remain explicitly unproved
   acceptance boundaries in the canonical reports. Shared WRITE ownership/order/
   terminal-reuse/slicing requirements remain intact; a negative READ verdict
   does not remove them. Pending-read drop-before-await guard analysis is still
   being dispositioned separately; do not infer it from suspended-read cases.
3. Old beliefs/callers: stream_as_byte_stream callers include ordinary bridges
   and HTTP examples; the adapter's own header/implementation and synchronous
   queue shutdown case need the PRV-01 correction together. No caller conversion
   or production repair is included here. The public lease README is already
   correct. HTTP detach prose listed below is stale on both input paths.
4. Dispatcher rows: SHLD-3 names orphan/process_data/detach_conn, the actual
   conditional loss handling. Its orphan test cases assert wire RST and half-close,
   duplicate, out-of-window, ACK/FIN controls; no status downgrade is proposed for
   this bounded correction. Shared stream contract dispatcher names were followed
   to their detail cases. No additional misleading matrix dispatcher was found
   in the inspected rows; this is not a whole-matrix audit.
5. Wrong comments/documents are listed below. No broad documentation audit is claimed.

| Path:line | Says | Code does / disposition |
|---|---|---|
| async-io/include/vtr/io/stream_adapters.hpp:16 | Shutdown completes on its own; its failure is the next operation's | Stores a never-consumed awaiter; close destroys it immediately. PRV-01 fix must define terminal reclamation and error observation. |
| http/include/vtr/http/server.hpp:1 | Generic over byte_stream | server_stream also selects native stream. Same M5 docs fix home. |
| http/include/vtr/http/server.hpp:327 | detach keeps body and head in the same storage | Both parse_head and native_one_request copy the head into arena; detach keeps body storage, take_arena keeps metadata. Same M5 docs fix home. |

Checked correct: record delivery retains input through close/cancel and returns
pipelined remainder; protection installation preserves queued bytes and output
order; parts backing_capacity queries return usable root capacity without retaining
even at255; incremental source unlink/ID return and orphan-part lifetimes match
their public descriptions. No cryptographic algorithm analysis was performed.

Dismissed questions: run_segments returns need_more at end-of-list without calling
the kernel; completed-run idempotence is expressly a direct kernel contract, and
supported incremental wrapper callers stop at done. No defect is claimed from a
post-done wrapper invocation. Pulling handlers receive body_stream and cannot set
the concrete body_reader pending take target; streaming callers can set it and
stream_request clears it before drain. No vanished-target/held late-EOF probe ran.

## Reused evidence and acceptance limits

The final TAP handoff pins code33eeafbf/report77c1051a separately from measurements
5d9042a8/main-control1b7757d7 and value/slop931f9f53. The current source baseline
preserves every runtime/test/CMake manifest hash: of14179 tracked snapshot inputs,
only five instruction/docs paths differ after checked-main refresh. All20 frozen
ELFs and both helper hashes match; all431 external input hashes match.

The ledger has337 unique(spec,index) rows:327 kills,nine expected,HTTP54 NOT RUN.
All14 direct current-log references exist.26 closure records separate the four
changed shared-contract oracles from retained zero-change graphs; those four belong
to affected reproofs, not blanket reuse. Main native190d evidence remains separate
from prototype graph evidence. These are identity/accounting checks, not fresh
execution of337/407/169/459 selections or independent recreation of every prior
causal log. The one new focused runtime failure is PRV-01 above.

Full bridge local-cancel failure, strict unselected parts cost, opt-in/universal
support gap, HTTP copied head, selected adjacent per-fd mapping/warm-root costs,
unchanged ring operations and parser cost regressions remain verdict inputs.
The record endpoint has caller-installed protection and caller-triggered final
alert/termination duties; no native handshake/byte-stream implementation is inferred.
The held individual tasks remain NOT RUN. No adoption or M5 closure is authorized.

Report-artifact checks: `git diff --check` passed and
`python3 tools/check-deps/docs_check.py` passed all four checks with zero problems.
Concrete lead dispositions are pending. Full read
inventory remains in the linked durable inventory; sampled dependencies and tests
are explicitly distinguished. No production fix, phase tick, PLAN regeneration,
push, outer/last-line run or cleanup was performed.
