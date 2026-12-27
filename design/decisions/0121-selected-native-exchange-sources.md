# 0121: Selected native exchange sources

- Status: auto-accepted (decided by Codex under the active M5 delegation); its waits
  and capacity recovery superseded by 0124
- Date: 2026-12-21
- Phase: 11b
- Governs: `hal/linux/uring/`, `libraries/io/simulation/`,
  `libraries/io/async-io/`, `libraries/net/http/`, `plan/done/phase-11b-io-model.md`,
  `plan/adhoc/m5-exchange-source-cost.md`

## Context

Decision 0120's selected source view preserves release capability through copying
byte-stream adaptation. Ordinary provided-buffer rings and simulated exchange ends
erase the source to buffer_pool. Ring recycling is distinct from returning storage
to that original source; simulator source exhaustion instead schedules timed retries.
Adding runtime hooks to those ordinary paths would violate strict inactive cost.

## Decision

- **1. Typed binding.** waitable_buffer_source adds provider(), release_epoch() and
  released(epoch, token) without new state. selected_buffer_ring obtains the actual
  concrete provider from that view, never from an independent argument.
  source_tcp_exchange_stream keeps the existing native TCP operation engine and
  returns the binding's typed source from buffers(). Ordinary concrete identities,
  fields, constructor bodies and operation calls remain.
- **2. Kernel registration.** The selected binding validates requested geometry,
  constructs an ordinary ring with spare=0, sets the requested spare and starts one
  owned source-observer task. Its first recovery attempts bounded initial refill;
  exhaustion leaves an empty/partial native ring, not a constructor error. Native
  registration/mapping/allocation errors retain the ordinary throwing policy.
- **3. Two release domains.** Native reader recycling retains existing ring leases
  and native waiter callbacks. Original source release/recovery queues the selected
  observer. recover_source retries a bounded snapshot, including terminal waiters
  starved of native operation slots; callbacks may re-register without spinning.
  Observation snapshots the source epoch before recovery, which acquires but never
  returns source storage. Binding destruction destroys/unposts its owned observer
  before unregistering native resources. A kernel-ready lease can remain held until
  registration destruction; it is accounted separately from reader-held storage.
  The binding is the composition's blocking event source: poll/wait forward to its
  native ring, then inspect a bounded waiter snapshot against usable slots and SQEs.
  Before blocking, wait also inspects capacity so known eligible work cannot sleep.
  This observation submits native operations; terminal CQEs retain continuation
  delivery. Inspection acquires no source storage. An active read requires a published
  buffer; canceled/closed waiters require no buffer for a terminal NOP. Unknown native
  waiters retain their original release callback and are not cast as exchange state.
  No ordinary ring fields, poll work or source retry timer are added. Initial read
  admission failure retains no_buffer_space; recovery covers already buffer-starved
  operations, including slot release after its CQE was already observed.
- **4. Simulator selection.** selected_exchange_stream and
  make_selected_exchange_pair retain typed backend-owned ends. Their separate
  delivery implementation preserves link latency, flow control and issued WRITE
  order; source exhaustion arms no recurring timer. An owned source observer retries
  peer delivery only from queued publication. An active-observer guard prevents close
  from destroying its currently executing frame. Close removes suspended observers;
  an active one returns before another wait. Mirrored ordinary/selected mechanics
  are named in both source comments and receive joint contract coverage.
- **5. Asynchronous failures.** Delivery allocation failures end the first still
  pending write with io_failure and queued followers with connection_aborted. Output
  becomes unusable. Accepted peer bytes remain queued and drain before reset; prior
  successful/canceled terminals retain precedence. Queued failure drains allocate no
  completion events. Close/cancel terminal admission schedules before unlinking or
  ending an operation. A canceled read retains its reader pointer and a terminal
  reservation until the queued event ends it once; delivery is suppressed while
  reserved, another read is refused, and overlapping close preserves its cancellation.
  A hosted allocation failure admitting those noexcept terminal
  events takes an explicit panic: neither inline resumption nor a hidden exception
  may substitute for an event. Delayed close/reset processing catches delivery
  failures and maps them to explicit endpoint failure.
- **6. Selected registration.** io_backend::make_selected guards a new object before
  registering ownership, deleting it if owner-vector growth throws. Ordinary make
  is unchanged; its unguarded registration weakness is not claimed repaired here.
- **7. Lifetime and boundary.** Source/signal/queue and native registration outlive
  endpoints, native operations and delivered leases on the owner core. Close is local;
  it never closes the shared source. General foreign leases and caller-kept immutable
  borrowed WRITE storage retain the accepted contract. Production HTTP/application
  source-root migration, independent mutable parts and reader growth remain open.

## Evidence

Actual fixed/paged endpoint matrices pass GCC, Clang and ASan;
strict default constructing consumer captures have zero allocated/symbol delta on both
compilers. Fourteen new focused mutations and one existing bounded publication oracle
are current compiled/baseline-clean kills; all three component gates pass. Selected
binding/handle state and observer frames have positive costs. Production HTTP/application
source roots remain open. Selected native capacity observation is supplied by the
binding's blocking-source composition above; continuation evidence is in
[native capacity progress](../../plan/adhoc/m5-native-capacity-cost.md).
See the [inventory](../../plan/adhoc/m5-exchange-source-inventory.md) and
[implementation report](../../plan/adhoc/m5-exchange-source-cost.md) for the evidence.
