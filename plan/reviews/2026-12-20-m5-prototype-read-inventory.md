# Fresh prototype functional review read inventory

Index: ids none. Subject: Supporting read inventory for the M5 prototype review.

This preserves chronological notes. Later entries supersede earlier pending-read
lists. Current bounded coverage and execution state are summarized at the end.

Base: `80b574b314eb7897791e5d756a5e2338111fad5f`, prepared branch
`codex/m5-prototype-review`. No production changes, builds or tests started.

Plan: independently read the bounded source and dependency contracts in the handoff;
record exact full-read inventory and questions here; verify final evidence identities;
request named plan/cost approval before any new execution; prove only unresolved
functional questions with focused cases; commit report and retained repro artifacts.
No unchanged broad proof replay. Cryptographic algorithm internals are outside scope.

Full reads so far: `/tmp/vtr-m5-prototype-review-brief.md`; `CLAUDE.md`;
`.claude/agents/vtr-worker.md`; `.claude/skills/adversarial-review/SKILL.md`;
`plan/phase-11b-io-model.md`; `plan/rules.md` standing quality/library/implemented
and standing-directions sections; `.claude/skills/new-library/checklist-wire.md`.
Combined rule output was truncated: individual rules must be reread before claiming
full coverage. Source inventory and source full reads are pending.

Additional full reads (all at the base above):

- `libraries/core/parse/include/vtr/parse/{kernel,seam}.hpp` and
  `testing/{check_splits,lines}.hpp`.
- `libraries/net/http/include/vtr/http/request_parser.hpp`,
  `detail/{request_builder,request_kernel}.hpp`, and `src/request_parser.cpp`.
- `libraries/net/http2/include/vtr/http2/frame_kernel.hpp` and
  `libraries/net/quic/include/vtr/quic/varint_kernel.hpp`.
- `.claude/rules/{headers,code,protocols}.md` individually (untruncated).
- `libraries/core/buffer/include/vtr/buffer/{lease,shared}.hpp`.
- `libraries/core/pools/include/vtr/pools/{buffer_pool,object_pool,paged_buffer_pool}.hpp`
  and `detail/paged_buffer_pool_impl.hpp`.
- `libraries/core/arena/include/vtr/arena/reader_growth.hpp`,
  `libraries/io/async-io/include/vtr/io/legacy.hpp`, and
  `libraries/net/netstack/include/vtr/net/detail/held_buffer.hpp`.
- `libraries/io/async-io/include/vtr/io/{stream,stream_ops,reader}.hpp` and
  `detail/reader_adjacent.hpp`.
- `libraries/security/tls-stream/include/vtr/tls_stream/records.hpp` and
  `plan/adhoc/m5-tls-record-results.md` (report claims not yet artifact-verified).
- `hal/linux/uring/include/vtr/uring/exchange.hpp` and `src/exchange.cpp`.

Questions (plausible only; no repro or confirmed finding yet):

1. `parse/seam.hpp:run_segments`: at end-of-list it returns need_more without
   invoking the kernel. Distinguish first exhausted input from completed reruns,
   check public promises and callers before classification. Direct protocol kernel
   completed calls are explicitly idempotent; wrapper behavior is not yet established.
2. `uring/src/exchange.cpp:send_front` narrows the remaining span length to uint32.
   A span whose remaining size is a multiple of 2^32 may submit zero-length sends
   repeatedly after zero completion; identify length contract/cases and practical
   focused proof before classification. No giant allocation/run authorized.
3. `buffer/lease.hpp` owned constructor has no explicit table/context lifetime
   prose. README search indicates static table contract there; inspect exact text
   and full direct-constructor caller inventory before a documentation finding.

Further full reads:

- `hal/linux/uring/include/vtr/uring/buffer_ring.hpp`, `src/buffer_ring.cpp`,
  `include/vtr/uring/{incremental_buffer_ring,incremental_stream}.hpp`, and
  `src/{incremental_buffer_ring,incremental_stream}.cpp`.
- `libraries/io/async-io/include/vtr/io/stream_adapters.hpp`,
  `detail/stream_adapters_impl.hpp`, `testing/queue_stream.hpp`;
  `tests/async_io_adapters_test.cpp` lines1-75 and469-end only.
- `libraries/core/parse/tests/parse_seam_test.cpp`.
- `libraries/net/http/include/vtr/http/{server,server_stream}.hpp` and
  `detail/server_{input,native,head,body,serve}.hpp`.
- `.claude/rules/tests.md` individually, untruncated; testing/panics.hpp.

Confirmed PRV-01 now in draft `plan/reviews/2026-12-20-m5-prototype.md` and adjacent
repro patch: shutdown adapter destroys its native awaiter before delayed close
completion. GCC focused case actual exit1, build3.0s/test0.3s. Owning session54320
was collected (not observer status). Test source restored exactly to blob
`7e107e100b6b1c88be4866d5d6f4da180b5f07f2`, matching HEAD. No job remains.

Additional plausible HTTP concern: pulling respond_awaited invokes body.drain after
handler return without clearing body.take_into_; stream_request clears it. Exact
body_reader header says early return takes nothing and target outlives handler call.
No vanished-target repro or held late-EOF probe was constructed. Lead suggests only
a separate long-lived real arena counter oracle if needed; requires named plan/cost
approval. No additional execution authorized yet.

Wrong-doc candidates to resolve: server.hpp opening restricts generic transport to
byte_stream although native stream is selected; retained/detach comments claim head
in same storage though native_one_request copies head to arena (ordinary parse_head
does too). Lease constructor lifetime is explicit in README, absent in public header.

Source groups still pending: server_response.hpp; bounded TCP changed paths/callers;
arena.cpp ownership path; protocol decoder contracts; remaining named tests, TLS
record public dependencies/example/tests/spec; final reports/self-reviews/artifact
identity and closure audit; full direct lease constructor caller inventory. Read
remaining prior-review relevant sections. All closeout answers remain pending.
All known negative verdict inputs and held tasks stay preserved.

Continuation after909e9add:

- Full read `detail/server_response.hpp`; all eight named HTTP integration
  headers now fully read.
- Full read `plan/adhoc/m5-native-integration-results.md` and
  `m5-tap-closing-validation.md`. Parts report read lines1-180,265-378,539-end;
  `libraries/core/pools/tests/pools_parts_test.cpp` fully read.
- Bounded TCP reads: `tcp_input.cpp`1-245 (actual validation/call chain) and
  590-end (process_data); `tcp.cpp`600-end (read tail/write/shutdown/orphan/abort).
  `stack_streams.cpp` fully read; combined output truncated stack_tcp middle,
  so stack_tcp is NOT a full read. Changed detach_conn was read; missing wake/
  writer handling and dependency declarations still need exact reads.
- Arena ownership paths sampled `arena.cpp`70-135,205-235,260-335. Need remaining
  give_back_all/release tail and public arena lifetime contract.
- Read-only SHA audit: final-handoff-manifest14179 entries compared to current
  tree: exactly five differences, all instruction/docs paths (worker brief,
  measure/upkeep skills, plan/tools, plan/upkeep), zero runtime/test/CMake changes.
  Final ledger has337 unique(spec,index) rows:72current kills,255retained kills,
  one current expected,eight retained expected,one NOT RUN. Artifact/closure audit
  still needs full identity verification, not only ledger state counts.

HTTP take_into_ concern DISMISSED: pulling handlers see body_stream, whose only
operation is read, and cannot set the hidden concrete body_reader.take_into_.
request::take_arena immediately adopts. Only streaming handlers see the concrete
body_reader; stream_request clears its pending target before drain. No additional
oracle or execution needed. Exact trace reported to lead.

Further continuation:

- Full reads: TLS record public header (contract/integration review only, no
  cryptographic algorithm analysis), records example and652-line records test,
  record-mutations25, TLS self-review; HTTP native_adapter_listener and449-line
  native_adapter_test; TCP/native orphan tests; stream_exchange_contract and its
  full detail/stream_exchange_cases; QUIC varint.hpp. HTTP2 frame.hpp1-140 contains
  consumed decoder. Native stack header90-250 and stack.cpp70-135 trace waiter
  registration/unregister/wake; stack_tcp450-490,550-590 trace writer/reader handoff.
- Native regression test netstack_test300-510 read, including local pending close,
  blocked writer and queued direct delivery. No broad netstack rereview.
- Arena give_back_all/release tail read237-267,325-365; arena.hpp1-120 lifetime
  contract read. Raw terminal callback extraction keeps context alive through
  block return, whose next pointer is read before release.
- Selected final adjacent integration report fully read; earlier ownership report
 129-end and adjacent/parts self-reviews fully read. Parts report's measured
  historical sections remain sampled as previously recorded.
- Read-only artifact checks: all20frozenELFs and both helpers match final manifest;
 431external hashes match. Closing337 rows unique;14direct log refs all exist.
 26closure records inspected for fields. Four changed/unknown-source oracles are
  uring_exchange, incremental_stream, simulation_exchange, native_adapter; these
  are the conservatively affected reproof group, NOT retained zero-change oracles.
 SHLD-3 row queried; names actual orphan/process_data/detach_conn mechanisms.
- Direct source operations inventory: buffer tracker and BCM fixture use static
 constexpr tables; buffer benchmark uses namespace constexpr; pool/ring/growth
 tables already fully read. BCM context `released` stays alive through settle.
 Legacy/ring reconstruct full operations; shared/object/arena/held_buffer retain
 only terminal function in their existing records. No short-lived operations
 table found in current callers.

Final possible contract issue pending lead cost approval: adapter read destructor
only checks suspended_, allowing issued await_ready-false read dropped before
awaiting; shared panic oracle only covers suspended coroutine destruction. Named
case proposed: pending read dropped before awaiting panics; same GCC target3steps,
~3s warm build+<1s. No new edit/build started. Existing scripted await_ready returns
false; its not-submitted destructor safely returns lease. This is a guard-only case.

Execution: PRV-01 focused GCC only, failed as above. Pending generated PLAN: none.
Changed phase files: none. No production source changes.

## Current handoff coverage

All handoff-listed parser/reader/parts/uring/incremental/HTTP/record runtime files
were read fully, with the explicitly bounded native TCP changed paths and their
validation/waiter dependencies read as recorded. The handoff intentionally excludes
unrelated TCP/TLS/allocator internals; no full review of those components is claimed.
All final parts/adjacent reports are now fully read, including the formerly missing
parts181-264/379-538 and adjacent1-128, and adjacent-costs.md. TLS/native/TAP final
reports and listed self-reviews were read as recorded. Historical prior review
lookups identify context, not fresh proof.

Tests read fully: parse_seam_test, pools_parts_test, TLS records test/spec,
HTTP native adapter test, TCP/native orphan tests, HTTP2/QUIC kernel test files,
shared exchange contract and detail cases. Other test/dependency reads are bounded
ranges listed above. No claim that every component test or prior causal log was
independently reread. Prior proof reuse is identity/closure based; four affected
shared-contract oracle closures are specifically excluded from blanket reuse.

No runtime jobs remain. PRV-01 is confirmed by the one approved focused GCC run.
PRV-02/04 remain plausible without new execution; PRV-03 and wrong-doc rows are
textual contract/documentation observations. No new guard-only test edit/build
was started. The final report gives proposed M5 homes for lead disposition.
Only report/inventory/repro-patch artifacts remain changed; source is restored.
