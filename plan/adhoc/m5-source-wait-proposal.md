# Source release-wait implementation proposal

Historical proposal against ab360818, resolved by the lead's static-policy/cycle1
decision and concrete decision0120. Names below describe the proposal, not the final
built API; current implementation/validation is m5-source-wait-cost.md. Cycle2 remains
open. This retained proposal is not a pending approval request.

## Source policy alternatives

Prefer a statically selected release policy on pool implementation types. Preserve
buffer_pool as the empty-policy alias and existing fixed/paged defaults. A selected
pool's release policy points to an owner-core acquisition service. Every selected
fixed release and paged slab release publishes after restoring accounting/free lists.
Empty policy disappears through no_unique_address and compile-time selection; no
runtime notifier check exists in ordinary sources. Selected paged allocation refusal
also requires explicit root recovery publication when its external allocator recovers.
Changing an allocator's refusal flag alone cannot observably wake anything.

Alternative: a privately owning wrapper retains original leases in selected records
and returns forwarding leases. It must forbid mutable underlying-pool access and
handle record exhaustion, adding an allocation/storage budget per delivered lease.
It avoids a common-header template refactor but has greater selected retention cost.
An ordinary nonowning wrapper over buffer_pool is insufficient: bypass releases escape.

## Public API shape

Keep buffer_source's try_acquire(headroom) and buffer_size(), general byte_stream lease
operations and current local-token stream read/write signatures. Introduce optional
waitable source acquire(headroom, token), returning an inline-or-suspended operation
whose terminal result owns a lease or canceled. Invalid headroom is invalid_argument,
not an exhaustion wait. Selected source construction binds a queue/executor policy;
notify_recovery() publishes allocator recovery on that owner's core. Close of a
stream cancels its acquisition via stream-owned local cancellation, then closes native
I/O; it does not close the shared source. Selected adapters preserve source type in
buffers(). Ordinary adapters retain current exhaustion behavior and state layout.

No coroutine is resumed from release/cancel. Publication schedules an intrusive service
event once; its executor drain retries registered waiters and schedules their terminal
observation. Immediate acquire can complete without suspension. Executor enqueue must
be allocation-free and have a stable owner-core lifetime; choose its concrete adapter
after inventorying existing executor/sim/uring queue entry APIs.

## Operation states

| State/event | Ownership and transition |
|---|---|
| Issue, invalid geometry | Terminal invalid_argument; no native read issued |
| Issue, pre-canceled | Terminal canceled; no storage |
| Issue, buffer available | Operation owns lease; start native read |
| Issue, exhausted | Register waiter, recheck acquisition/epoch; remain suspended |
| Release before registration | Recheck catches newly available storage; no lost wake |
| Publication before await | Terminal can be observed by await_ready; no inline resume |
| Waiting, cancel/close | Unlink acquisition; queue terminal canceled/closed |
| Waiting, release/recovery | Owner queue retries once per publication; failed retry waits |
| Delivery racing cancel | Delivered lease remains owned through native terminal result |
| Native read pending, cancel | Delegate local token; retain native awaiter and lease |
| Terminal successful unawaited drop | Release delivered storage; reader slot reusable |
| Completed but coroutine unresumed | Existing abandonment guard remains |
| Final source destruction | Assert no waiters, queued events or outstanding leases |

All operations and publications occur on source owner core. Cross-core callers marshal
release through an explicit root policy; a source does not silently gain atomics or
claim direct foreign-core release support. Foreign leases remain accepted by general
byte-stream operations, including leases from other owner-core sources.

## Source/backend/caller matrix

| Path | Current mechanism | Proposed proof/adoption boundary |
|---|---|---|
| buffer_pool / fixed_buffer_pool | Concrete source, release_thunk, no observer | Selected policy observes every release; ordinary defaults unchanged |
| paged_buffer_pool<A> | Slab-context release, refusing A | Selected slab release plus explicit allocator recovery, including zero-live refusal |
| byte_stream_as_stream<B,P> | P retained; claim returns no_buffer_space | Optional acquire branch with selected state only |
| uring tcp_stream / tcp6_stream | General lease reads | Real socket through B-to-stream adapter, receive copying path named |
| native tcp_stream / tcp6_stream | General/owned/gather | Same adapter over actual native TCP fixture; no zero-copy claim |
| sim::stream | General lease reads | Same adapter over actual deterministic stream fixture |
| sim::exchange_stream | buffer_pool*; timer retry | Separate coherent unit: selected source type must survive erased end storage |
| uring::buffer_ring / tcp_exchange_stream | buffer_pool&; ring epochs/waiter | Separate unit: preserve ring notifications and add underlying source release recovery |
| HTTP serve / connection | Explicit conn_pool/resp_pool references | Separate root/caller adoption unit, keeping protocol generic |
| HTTP exchange examples | stream_as_byte_stream over ring | Actual registration/source lifetime proof in ring/root unit |

Concrete current adapter callers: simulation_exchange_test's adapted_fixture uses
byte_stream_as_stream<sim::stream,buffer_pool>; async_io_adapters_test uses scripted
sources. Current uring_exchange_test binds buffer_ring directly and runs the exchange
suite, so it is not evidence for a new B-to-stream acquire path. HTTP's actual exchange
interop uses stream_as_byte_stream, the opposite adapter direction. Broader call-site
inventory must precede changing those roots, not inferred from a shared header include.

## Coherent implementation cycles and cost plan

1. Selected fixed/paged source policy, acquire service, selected B-to-stream integration;
   deterministic shared lifecycle proofs on real Linux/native/sim byte streams; successful
   completed-read drop regression; source/operation layout and frame counts. No claim
   that exchange-native or application roots are migrated.
2. Exchange-native sim/ring policy propagation, release/recovery proof and real example
   roots/HTTP twins. Retain exact shared lifecycle suite and foreign leases. Decide
   source type preservation before changing either exchange_buffers accessor.

First implementation build names both GCC14 and Clang20 affected targets and 32-bit
freestanding probe for common headers. Capture strict unselected footprint on actual
consumer still constructing a plain pool, plus selected source/acquire consumer. Record
object layouts at both widths, selected policy/waiter fields, coroutine frame allocations
and symbols. Compare to baseline ab360818, not a frozen experiment. ASan/UBSan checks
storage lifetime. Mutations cover lost release, retry spin, cancel unlink and terminal
lease retention. No timing performance batch is proposed. Lead must approve this
bounded first cycle before public source/API changes; all later gaps remain open M5.
