# Selected exchange source inventory and proposal

Checkpoint: ordinary APIs inspected at e425f567; no implementation or validation
claim. Scratch plan commit: 2941e247. Production HTTP roots remain outside this unit.

## Actual dispatch

`buffer_ring` retains `buffer_pool*`; `grow()` acquires with no headroom then
`publish()` offsets the kernel pointer by cfg.headroom. Its constructor allocates
the mapped kernel ring and chunk-pointer array, registers the group, then demands
all cfg.spare leases synchronously. It unwinds and throws on any failed growth.
Each entry saves the original source release/context/capacity. `take()` hands a
reader a replacement release callback targeting that entry. Reader release either
publishes that SAME backing into the kernel ring (no original source release or
source notification), or returns it through the saved source callback. Consequently
source release publication and ring recycling are distinct events.

`wait_for_buffer` checks ring publication epoch, attempts growth, then registers the
stream's intrusive waiter. Recycling pops one waiter. Its retry submits RECV or a
NOP; it does not resume a coroutine. With no SQE/operation slot it re-registers.
`wait_for_release` also supports terminal local cancellation when a kick cannot be
submitted. `tcp_exchange_stream` retains its native state through the final kernel
operation; `buffers()` erases the pool via detail::exchange_buffers.

Simulation stores a backend-owned `exchange_end` with `buffer_pool*`, receive deque,
reader pointer and issued-write list. `transmit()` receives into the peer source;
source exhaustion arms another latency event. Queue exhaustion instead waits for
the next peer read. Initial delivery latency and write ordering are legitimate model
behavior; only recurring source-exhaustion retries need replacement. Backend-owned
state outlives handle close and scheduled delivery callbacks.

## Proposed signatures, pending lead choice

Keep ordinary concrete types, state and bodies. Add selected-only headers/types:

- `waitable_buffer_source::release_epoch()` and `released(epoch, token)` forward to
  the existing queued publication signal without adding state.
- `buffer_ring::configure_selected_spare(uint32_t)` and `recover_source()` are
  nonvirtual selected-only entry points. They add no state/default calls and must be
  absent from ordinary allocated consumer code. The former sets validated refill
  geometry after a spare=0 construction; the latter grows on source recovery and
  uses existing waiter retry callbacks.
- `selected_buffer_ring<Source>(ring&, Source&, buffer_pool&, config)` owns a plain
  ring and an owned release-monitor task. Source identity and pool alias refer to
  the same notifying provider; an API avoiding independently supplied mismatched
  arguments is preferred (source exposes its concrete provider by reference).
- `source_tcp_exchange_stream<Source>(tcp_stream&&, selected_buffer_ring<Source>&)`
  retains the ordinary native handle implementation and returns `Source& buffers()`.
- `selected_exchange_stream<Source>` and a selected pair factory retain typed
  sources and use a separate selected delivery policy/state. Ordinary simulator
  state has no hook pointer, runtime branch or added event.

Names are provisional until first builds. No template-alias rename of defaults.
The permanent selected ring monitor waits on publication rather than polling; its
state/frame and each selected publication observation are positive selected costs.

## Operation and lifetime table

| Event | Selected Linux ring | Selected simulated exchange |
|---|---|---|
| Invalid geometry | throw before acquiring/registering | throw before publishing ends |
| Constructor source exhaustion | register empty/partial ring, retain requested spare | construct ends without acquiring |
| Read/write source exhaustion | ENOBUFS enters ring waiter list | delivery waits on peer release signal |
| Original source alias release | queued monitor attempts growth, retries ring waiter | queued delivery retries acquisition |
| Reader lease recycled | existing ring publication wakes waiter, no source release | lease release restores source then publishes |
| Zero-live allocator recovery | explicit source notify queues monitor | explicit source notify queues delivery |
| Several waiters | publish bounded available ring buffers, retry fairly | source release wakes selected waits; writes remain ordered |
| Cancel before/after publication | local stream terminal behavior remains ordinary | cancel removes local write, queued work checks current state |
| Close while acquiring | close ends local operation, never closes shared source | cancel local source wait, fail local operations |
| Close with native ownership | existing native state survives terminal CQE | scheduled callbacks retain backend-owned end |
| Terminal before observation | successful unawaited data may release | same lease_read/lent_write guards |
| Completed coroutine not resumed | abandonment guard remains | abandonment guard remains |
| Move | selected handle transfers native state and source reference | handle transfers stable backend-owned end |
| Destroy | monitor destroyed/unposted before ring/source; ring still guards reader leases | close cancels wait; backend owns event state until drained |

Source/signal/queue outlive waits, endpoints and delivered leases on one owner core.
Publication/cancel only queue observation. Foreign caller-kept immutable WRITE spans
remain valid through terminal completion and do not depend on the receive source.

## First proof and cost boundary

Required actual endpoints: Linux selected ring over loopback TCP and selected sim
exchange, EACH with notifying fixed and refusing/recovering paged providers. Run
source exhaustion through supported aliases; bound acquire attempts/events; prove
release/recovery progress without inline resumption, local cancel races, close,
several waiters, successful unawaited data drop/reuse and full storage return.
Existing selected native-TCP copy adapter is a retained control, not native zero-copy.

Unchanged constructing witnesses: simulation_bench constructs default exchange in
two benchmark bodies; http_uring_bench names default tcp_exchange_stream through its
adapter. Confirm allocated symbols and exact build-selected branches with nm before
capture. uring_bench alone is insufficient. Compare both compilers against exact base;
measure selected state/frame allocations and 32-bit portable policy layout separately.

New standalone selected tests avoid adding selected template instantiations to these
default witnesses. Old mutation targets touching unchanged functions need closure
assessment after actual implementation; no old full-spec replay estimate is asserted.
No jobs/builds/mutations/performance runs have started at this inventory checkpoint.
