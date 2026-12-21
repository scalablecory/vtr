# M5 contract verdict proposal

2026-12-20; inventory against checked main 41e44212. Proposal for lead decision,
before source adoption or decision-status edits. The lead subsequently decided this
proposal in decision 0119; that record and phase11b are the current disposition.
No new measurements or runtime builds supported this proposal.

| Requirement | Evidence | Proposed disposition |
|---|---|---|
| 0054 joint request/idle/syscall criteria | Preserved m5-http-comparison-results.md: kernel tiny main8278.898 instructions versus carry8930.645, append8903.652, adjacent9067.801; calls2 versus2/2/2.008. TAP tiny13091.676 versus14438.418; calls2.005 versus2.009 | Reject tokenless whole-stream replacement; idle reductions do not waive failures |
| Local read cancellation preserves usability | Preserved m5-holes-results.md: full legacy bridge fails cancel_pending_read on both compilers; compatible cases and whole-stream tests are separate | Keep local tokens; no tokenless bridge migration |
| Caller-kept immutable WRITE spans, arbitrary ordered outstanding writes, issue-on-call, terminal reuse | Main stream.hpp, stream_ops.hpp, exchange_stream and tcp_exchange_stream already supply these; byte_stream_as_stream supplies borrowed writes over native byte streams | Retain as binding public behavior; do not remove with rejected READ proposal |
| 0053 source exhaustion waits for release without refusal/spin | Main buffer_source only try_acquire/buffer_size; byte_stream_as_stream returns no_buffer_space | Remains implementation work; add waitable source capability and shared exhaustion/cancel/recovery proof |
| Composition binding; general lease forms; foreign memory | Main byte-stream APIs retained; HTTP serve takes pools; exchange example listener binds buffer ring; native stack TCP has its own TCP pools | Preserve general forms; introduce source-bound read capability at composition roots, no protocol pool-type coupling |
| Source lifetime/release affinity | 0053 requires source outlive leases/streams, owning-core release | Preserve explicitly; do not imply cancellation reclaims storage |
| Independent receive slicing | Preserved m5-parts-results.md: default pools require opt-in, ring/arena-growth lack retain; strict inactive-cost failures | Reject tested representation; keep windows/views/basic_slice; independent parts goal needs explicit lead disposition, never conflate with WRITE span slicing |
| Parser kernels | Preserved m5-parser-results.md: split regressions, protocol kernels above matched existing decoders | Retain existing parser choice; no new parser adoption |
| Whole-field output/slop | Preserved m5-value-constrained-results.md: whole consumer ~1655 instructions versus two-view1701–1737, descriptors16 versus32; bounded safe slop separate | Whole fields remain default; no general overread permission or parser speed claim |
| Adjacent receive | Preserved adjacent/closing reports: selected progress/ownership proofs but request/call criteria fail; universal support and exhaustive faults unproved | No adjacent source adoption |
| TLS record endpoint | Preserved m5-tls-record-results.md: record endpoint functional evidence, not full plaintext stream; whole-stream cancellation boundary | No endpoint import required for retained contract; existing TLS byte adapter stays |
| Native correctness | Main m5-native-integration-results.md, runtime190d1540, independent main graph | Retain corrections; no prototype graph substitution |
| PRV01/04 and PRV02 | Main adapter-repair/exchange-bounds reports, complete gates/proofs | Retain current repaired implementation. Conditional off-main repairs become inapplicable if no source imported |
| Completed unawaited read | Main stream.hpp permits terminal operation drop; pending/unresumed operations guarded | Propose retain explicit completed-drop policy, documenting discarded data; do not silently claim strict all-issued-await rule |
| Other holes | Preserved m5-holes-results.md explicitly names unsupported migration/multiple producers/file transfer/structured encoding | Answered experiment questions, not implemented mechanisms; lead must settle scope |

## Resulting public contract proposed

Keep byte_stream's general lease read/write/owned/gather forms, token-local cancellation
and terminal ownership. Keep the current local-token stream's borrowed WRITE semantics
and helper API; no tokenless operations/cancel_link import. Add source-bound buffered
read as an optional statically selected capability, with waitable exhaustion and local
cancellation, while keeping foreign leases valid for general operations. Source and
registration lifetime and release core remain explicit. A canceled acquisition owns no
buffer; a raced delivered lease survives cancellation until terminal observation/release.
No source/feature field or code is added to unselected consumers.

Main already has stream implementations in sim::exchange_stream and
uring::tcp_exchange_stream. Native net::tcp_stream/tcp6_stream implement byte_stream,
owned_write_stream and gather_write_stream; the local-token byte_stream_as_stream can
provide the borrowed-write API, but this is a receive-copy adapter, not native zero-copy
receive. The actual HTTP exchange application selects stream_as_byte_stream, while
simulation exchange tests select the changed byte_stream_as_stream chunk cursor.
HTTP's ordinary server and TLS/HTTP2/QUIC remain byte-stream consumers. No blanket
rewrite is justified by a negative tokenless verdict.

## Suggested bounded units following the verdict record

1. Record explicit decisions/evidence and lead-approved scope, without claiming missing
   source waits/native receive/counting are implemented. Current unit can complete this
   documents-only verdict, leaving exact phase11b adoption children open.
2. Implement waitable source acquisition and source-bound optional read contract across
   Linux/native/sim, including no-buffer release notification, cancellation races,
   source lifetime, foreign-memory/release affinity, and shared functional/mutation
   coverage. Inventory pool release notifications before selecting API shape.
3. Convert only actual source-bound callers required by that accepted capability;
   preserve borrowed WRITE interface and repaired adapters. Gate changed components,
   demonstrate zero unselected cost, and prove actual application/twin behavior.

Independent counted receive parts requires either a different strictly selected
representation with universal required-source support, or an explicit delegated scope
decision. This proposal does not implement or defer that requirement itself. No new
performance batch is requested: canonical negative evidence suffices for rejection.

## Source notification inventory

Current fixed sources are buffer_pool and fixed_buffer_pool<Size,Count>; growing sources
are paged_buffer_pool<A>, including alloc::pages and injected refusing allocators.
Their public surface has no release subscription. Fixed release_thunk and paged
slab-context release cannot be observed by a wrapper for leases taken directly from the
underlying pool. A universal notifier field/check would itself add inactive cost.

uring::buffer_ring already supplies buffer_waiter, wait_for_buffer, wait_for_release
and stop_waiting. The published epoch closes the ENOBUFS/release race; recycle invokes
one retry callback, which must not resume a coroutine inline. This tracks ring-held
leases, not releases of arbitrary leases from the underlying source. Both current
exchange backends expose buffer_pool&, which erases a statically selected future source
policy. Simulation's transmit retries failed source acquisition by scheduling another
transmit after latency; it does not wait on release. HTTP connection stores explicit
conn_pool/resp_pool pointers and serve takes buffer_pool references.

A wait-capability implementation therefore needs selected source preservation through
composition and stream APIs, release notification reaching every supported acquisition
path, cancellation unlinking before waiter destruction, and event-queued resumption.
Source/pool and executor must outlive pending acquires, streams and delivered leases.
Immediate successful acquisition may complete inline without resuming another coroutine;
release/cancel callbacks only schedule observation. Prove release-before-registration,
cancel-before/after-release, close and exhausted-forever without timed retry or spin.
No new shape is selected until lead agrees this boundary.

Existing local_slice uses local_count and an in-headroom shared_control without a
separate allocation. It offers immutable retained subviews with non-atomic reference
updates, not independent mutable ordinary leases. It does not satisfy item9's complete
independent-part goal merely because it avoids std::shared_ptr allocation.
