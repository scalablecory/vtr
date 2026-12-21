# 0120: Selected source release waits

- Status: auto-accepted (decided by Codex under the active M5 delegation)
- Date: 2026-12-21
- Phase: 11b
- Governs: `libraries/core/pools/`, `libraries/io/async-io/`,
  `libraries/io/simulation/`, `libraries/net/netstack/`, `libraries/net/http/`, `hal/linux/uring/`,
  `tests/freestanding/`, `CMakeLists.txt`

## Context

[0119](0119-m5-io-contract-verdict.md) accepts optional source-bound release waiting
without choosing its source policy. Plain pools have no release subscriptions; a wrapper
cannot observe leases acquired directly from its underlying pool. Changing default
concrete types or adding generic notifier state would violate strict inactive cost.

## Decision

- **1. Selected providers.** Keep the concrete identities, fields and default constructor
  bodies of buffer_pool, fixed_buffer_pool and paged_buffer_pool. Separate
  notifying_buffer_pool, notifying_fixed_buffer_pool and notifying_paged_buffer_pool
  providers select release dispatch at construction. The existing protected pool dispatch
  supports fixed providers. Paged providers use an additional protected constructor,
  release_owner and release delegation; no ordinary release hook or callback check is
  added. Every acquisition through an alias retains the selected callback. No per-lease
  forwarding record or global allocation-policy change is introduced.
- **2. Publication.** Release restores source storage/accounting before notification.
  The notifier publishes through buffer_release_signal on the owner core. An injected
  intrusive queue supplies node_type, post and unpost; portable acquisition has no
  dependency on a concrete executor. Publication and cancellation queue observation,
  never resume another coroutine inline. Epoch checks close release-before-registration.
- **3. Acquisition.** waitable_buffer_source exposes optional acquire(headroom, token)
  alongside try_acquire and buffer_size. Valid exhausted requests suspend until release
  or explicit notify_recovery, without timed retry, spin or exhaustion refusal. Readable
  headroom at or beyond capacity throws invalid_argument. A pre-canceled request returns
  canceled. External allocator recovery must explicitly publish, including when no
  leases are live; changing an external refusal flag alone is not a notification.
- **4. Selected adapter.** source_bound_stream derives from byte_stream_as_stream,
  retaining its borrowed WRITE pump and general underlying byte-stream interface. Its
  issued READ drives acquisition then the native read, retaining native storage through
  terminal ownership. Close/abort cancels only this stream's acquire and closes/aborts B;
  it does not close the shared source. Local close maps canceled to closed, preserving
  noncancel native errors and successful native outcomes. Observation detaches stream
  and parent-token registration. Completed unawaited success releases data; pending and
  completed-but-unresumed destruction retain guards.
- **5. Lifetime and cost.** Source, publication signal and queue outlive streams,
  acquisitions and delivered leases. Operation/release/publication remain on the source
  owner core; remote callers require explicit composition marshalling. General foreign
  leases remain valid. Selected driver/acquire/starter frames use the established default
  frame allocator and its panic-on-OOM policy. Positive selected state/frame costs are
  measured in the linked report; they do not waive zero inactive cost or claim speed gains.
- **6. Adoption boundary.** This unit implements selected fixed/paged providers and the
  B-to-stream receive adapter with shared real Linux/native/sim lifecycle proof. Native
  TCP through this adapter is receive copying. Existing ordinary adapter exhaustion values,
  sim::exchange_stream timer retries and exchange buffer_pool& source erasure remain.
  Exchange-native/ring propagation and actual application/HTTP source-root migration are
  separate open M5 work; this decision does not claim them implemented.
- **7. Independent parts.** Independent mutable receive parts remain separate open M5
  work. No rejected ownership table is imported, and neither borrowed WRITE spans nor
  immutable local_slice satisfies that requirement.

## Consequences and evidence

Composition selects notification and queue lifetime explicitly. Ordinary fixed/paged
consumer captures show zero measured allocated-section/symbol deltas on GCC and Clang,
with default identities preserved. Selected stream/view/operation fields and coroutine
frames have positive recorded costs. The shared fixed/paged suite runs actual kernel
TCP, native TCP and sim::stream with executor queues; it is not HTTP/root adoption.

See [implementation and validation](../../plan/adhoc/m5-source-wait-cost.md) for exact
source/proof boundaries, layouts, frame counts, saved raw artifacts and final checks.
