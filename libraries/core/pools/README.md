# pools

Status: preview (0.4.0). Freestanding, header-only.

- `vtr/pools/buffer_pool.hpp`: `buffer_pool` over caller memory (or `fixed_buffer_pool<Size,
  Count>` with inline storage). `try_acquire(headroom)` returns a lease or an empty lease
  when exhausted. Statistics: reserved, live, cached bytes, high water, failures.
- `vtr/pools/paged_buffer_pool.hpp`: `paged_buffer_pool<A = alloc::pages>`, a
  `buffer_pool` that takes nothing until used, grows by slabs from an allocator of the
  family and gives empty slabs back with one spare (decision 0113 item 7). Code that takes
  `buffer_pool&` (the stack, the drivers, `alloc::arena_memory::pages`) takes it unchanged.
  Its constructor is `constexpr`, so a pool with static storage needs no initializer;
  `source()` reaches a stateful allocator (a twin makes one refuse).
- `vtr/pools/object_pool.hpp`: `object_pool<T, A = alloc::pages>`, objects built in place
  in the slots of a `paged_buffer_pool<A>` (no count: it grows by slabs and gives empty
  ones back with one spare, decision 0113 item 9), each owned by a move-only `pool_ptr<T>`;
  `acquire(args...)` gives an empty handle when `A` refuses.
- Example: `examples/pools_example.cpp`.

Optional (decision 0120) `notifying_buffer_pool<Notifier>`, `notifying_fixed_buffer_pool<Size, Count,
Notifier>` and `notifying_paged_buffer_pool<Notifier, A>` publish releases after restoring
source accounting. Notifier queues owner-core observation without resuming a coroutine
inline. The selected callback survives acquisition through `buffer_pool&`. External
allocator recovery is published explicitly with `notify_recovery()`; ordinary sources
carry no notifier. These providers publish availability; asynchronous acquire is a
separate integration requirement.

Untrusted input: none
Footprint gate: `pools_footprint`

## Files
- `include/vtr/pools/notifying_buffer_pool.hpp`: selected release publication providers.
- `include/vtr/pools/buffer_pool.hpp`: `buffer_pool` (the acquire fast path, the release
  over caller memory, the growth hooks a derived pool sets), `pool_stats`,
  `fixed_buffer_pool`.
- `include/vtr/pools/paged_buffer_pool.hpp`: `paged_buffer_pool<A>` and `slab_stats`.
- `include/vtr/pools/detail/paged_buffer_pool_impl.hpp`: its members: growth, release,
  slabs and records taken and given back.
- `include/vtr/pools/object_pool.hpp`: `object_pool<T, A>`, `pool_ptr<T>`.

## Ownership
A lease or `pool_ptr` returns its slot on destruction. Releasing a buffer that is not
leased, or a pointer the pool does not own, panics (checked ownership transitions). The
pool must outlive every lease it issued (asserted on destruction).

A paged pool's lease carries its buffer's slab, so a release checks the pointer against
that slab's buffers (a pointer that is not one of them panics) and the buffer's state byte
(a second release panics). A paged pool's allocator outlives it; the pool's destructor
gives every slab back.

## Locality and concurrency
Single core, no synchronization. Per-core caches with remote frees are a separate
component, `core-cache` (`libraries/core/core-cache`).

## Allocation
`buffer_pool` and `fixed_buffer_pool`: none after construction; capacity is fixed.
Exhaustion is reported, never fatal.

`object_pool<T, A>`: a `paged_buffer_pool<A>` of `sizeof(T)`-byte buffers, so what follows
holds for it: nothing at construction, a slot of `sizeof(T)` rounded to 64 bytes, slabs
taken on `acquire` and given back with one spare. A refusal is an empty handle with
nothing constructed; a constructor that throws gives its slot back first.

`paged_buffer_pool<A>`: nothing at construction. A slab is a run from `A` holding buffers
and nothing else, sized to the stride (the buffer's size rounded to 64 bytes): a stride of
at most `large_stride` (8 KiB) shares the smallest power-of-two run of pages that holds
`slab_buffers` (4) of them, a page at least (`slab_count`: 32 buffers of 128 bytes in a
page, 12 of 320 bytes, 4 of 2 KiB in 8 KiB, 4 of 4 KiB in 16 KiB, 4 of 8 KiB in 32 KiB).
A larger buffer is a slab of its own, a run of exactly its stride (a 128 KiB buffer costs
128 KiB of the page heap). Every slab's header (48 bytes on a 64-bit target) and its state
bytes, one a buffer, are a record of `detail::slab_record_bytes` (112 on a 64-bit target)
from `alloc::default_pool`, the program's bucketed pool, shared with everything else that
allocates there; a record freed on another CPU goes back through that pool's cross-CPU
inbox. An empty pool takes a slab on `try_acquire`; the default pool refusing the record or
`A` refusing the run is an empty lease, counted in `acquire_failures` and
`slab_stats::refusals`. A slab with no buffer leased goes back to `A` once the pool's other
free buffers fill a slab; otherwise it is kept as the one spare, which a later release
gives back under the same rule. An idle pool holds its current slab, at most that spare,
and their records: a used pool of 128-byte buffers keeps a page, one of 2 KiB buffers
8 KiB.

Fixed limits: the count and buffer size given at construction (`fixed_buffer_pool<Size,
Count>`); a paged pool and an object pool have no count, only their buffer size; blocks
aligned to 64 bytes, so an object pool refuses (at compile time) a type aligned beyond 64.
No coroutines, no frames.

## Known hazards
- **A second release after the slab went back.** A paged pool checks a release against
  the slab its lease names. A second release of a buffer whose slab was given back in
  between reads memory the pool no longer holds: it is detected only while the slab is
  held (a pool over caller memory detects it always).
- **A paged pool's count and owns.** Its `count()` changes as it grows and gives slabs
  back, and `owns()` through a `buffer_pool&` is false for its buffers
  (`paged_buffer_pool::owns` walks its slabs).

Exhaustion is reported (an empty lease, a null pointer), and misuse panics: releasing what
was not leased, or destroying a pool with leases outstanding.

## Not supported

- Per-core caches and remote frees: use `core-cache`.
- Variable-sized buffers within one pool (use pools of different sizes).
- Taking an object out of its handle (`create`/`destroy` by raw pointer): a slot's release
  needs its slab, which only the handle carries.

## Verification

- `tests/pools_notifying_test.cpp` (2 cases): selected fixed and paged release,
  accounting, base-reference acquisition and explicit external recovery publication.

- `tests/pools_test.cpp` (12 cases): exhaustion, reuse and accounting; leases moving
  without double release; double, foreign and misaligned releases panic.
- `tests/pools_object_test.cpp` (8 cases): the object pool constant-initialized, built with
  its arguments, growing past a slab and giving slabs back with one spare, slots aligned,
  a refusing allocator (an empty handle, then served), handles destroying and moving, a
  throwing constructor's slot given back, and a pool destroyed with objects live panics.
- `tests/pools_paged_test.cpp` (25 cases): a pool with static storage constant-initialized;
  growth past the first slab and give-back with one spare (a spare taken again as the
  current slab, a spare the destructor gives back) over the hosted pages, a span provider
  and a counting allocator; each stride's slab size, a run holding exactly its buffers, and
  records that do not overlap; the web host's small pools used and emptied keep one slab;
  large buffers as slabs of their own; a record given back on another thread; a refusing
  allocator (slab, large run) and recovery; leases through `buffer_pool&` detached and
  released as the arena does; double, foreign, misaligned and out-of-range releases panic.
- Mutations: `tests/mutations.json`. One entry survives by design: a refused record (the
  default pool refuses only when the page heap is out of pages, which no hosted test
  arranges).
- The web app's exhaustion test (`m1_sim_exhaustion`) empties pools under load and checks
  recovery.

## Benchmarks

2026-12-07, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), clang 20
optimized (linux-clang), fastest of 5 runs at a 1-minute load average of 4.2 to 6.6 (the
machine is shared). Reproduce with `tools/bench/collect.py pools_bench`.

| Benchmark | ns/op |
|---|---|
| buffer acquire+release | 16.5 |

Replaced 2026-12-08 by what callers pay for (pinned to CPU 2, median of 5 runs, load
about 2; `pools_bench --cpu 2`):

| Benchmark | ns/op |
|---|---|
| acquire, fill 1460 B, prepend 54 B of headers, release | 38.3 |
| acquire, move through 4 layers, release | 37.0 |
| try_acquire on an exhausted pool | 2.5 |

Each move of a lease through a call costs about 5 ns (the moved-from lease is destroyed
too).

Instructions per operation (2026-12-16, `tools/perf/insn.py`, callgrind, linux-clang; a
count the load does not change):

| Benchmark | instructions |
|---|---|
| acquire, fill 1460 B, prepend 54 B of headers, release | 172.2 (223.2 before the free nodes carried their state byte) |
| acquire and release, `fixed_buffer_pool` | 61.1 (acquire 25, release 36) |
| acquire and release, `paged_buffer_pool` (the current slab has room) | 65.7 (2026-12-17) |
| `paged_buffer_pool` takes a slab and gives one back (5 acquires and releases of 2 KiB, 2026-12-17) | 932.9 |
| `object_pool` acquire and release of a 16-byte object (the current slab has room, 2026-12-17) | 65.8 (release 40, the rest inlined) |

A slab's own cost (taking it with its record, threading its buffers, giving both back) is
about 290 instructions in the slab benchmark's profile; at 2 KiB a slab holds four
buffers, so a loop that takes and gives back a slab per slab's worth pays 186.6
instructions a buffer, against 132.4 when a slab held 32 (4,367.9 for 33 acquires and
releases).

The acquire is the same inline code for both pools; a paged release checks the pointer
against its slab and decides on the spare.
