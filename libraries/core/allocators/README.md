# allocators

Status: preview (0.4.0). The allocator family is unreleased (its changes are under
"Unreleased" in the CHANGELOG).
Freestanding, header-only. Decisions 0014 and 0040 (the allocator family).

Memory for code with no process-wide heap: providers hand out large regions, and the
allocator family serves objects and coroutine frames from them. Every allocator of the
family meets one concept and is passed by type, never erased, so a caller pays only for
the allocator it picks.

- backing-memory providers over caller-given spans, with a shared contract suite;
- independent heaps (a first-fit free list);
- lock-free page runs, the first level of the family, over chunks taken from the system
  as they are needed and given back when wholly free (decision 0113);
- arenas: bump allocation, freed wholesale; arena sources that lend one per request;
- bucketed pools with per-CPU state, the default for coroutine frames;
- a single-instance pool for a coroutine called in a loop;
- adapters to and from standard and pmr allocators.

Coroutine frames take any of these (`coro`), the allocator's type a template argument, the
default pool by default. Allocators are passed by type, never erased: the family's only
type erasures are the pmr adapter and the arena handles below. `held_allocator<A>` keeps
one in a class (a pointer, or nothing for a stateless A), and `single_instance_over<A>` is
a single-instance pool over a stateless A held as itself or a stateful one by reference
(`allocator_ref`). The standard and pmr adapters store their A by value: pass a stateful
allocator to them as `allocator_ref<A>`.

Arenas for a request or a response, which its caller supplies and whose lifetime the
caller controls (`http` and `http2` take them): any type with `allocate(n, align)` is an
`arena_allocator`; `arena_ref` refers to one, type-erased, for code that is not a
template; an `arena_source` lends arenas (`acquire`, `release`), and `owned_arena` holds
one lent arena and gives it back when destroyed or released; `block_arenas<A>` is a
source whose arenas are span arenas over blocks of allocator `A`; `arena_handle` is an
arena as an object that is neither copied nor moved, for code that binds it by reference
(decision 0100). Every handle makes typed objects (`make<T>`, `make_array<T>`, `copy`),
of trivially destructible types only, since an arena runs no destructor (a compile error
otherwise), and marks and rewinds (`mark`, `rewind`): an arena with no `mark` and
`rewind` of its own gives marks that rewind nothing, and `rewind` says so by returning
false.

Examples: `examples/allocators_example.cpp`. Hosted provider: `allocators-hosted`
(`mmap_provider`). Native provider: the UEFI platforms. Simulated provider with fault
injection: `simulation` (`faulty_provider`).

Untrusted input: none
Footprint gate: `allocators_footprint`

## Files

Each header opens with its contract; these lines say only what lives where.

- `include/vtr/allocators/provider.hpp`: backing-memory providers (decision 0014):
  `memory_provider`, `span_provider`, `region_provider<N>`.
- `include/vtr/allocators/heap.hpp`: independent heaps, `heap` and `free_list_heap`.
- `include/vtr/allocators/allocator.hpp`: the family's concept (decision 0040),
  `allocator` and `allocation_source`, natural alignment, `create`/`destroy`,
  `allocator_ref`, the `concurrent` and `local` sync policies.
- `include/vtr/allocators/pages.hpp`: `page_heap<Sync>` (one region), the system page
  source's two functions (`take_system_chunks`, `give_system_chunks`), `system_chunks`,
  `system_page_heap()`, the `pages` and `untracked_pages` singletons, `pages_provider`,
  and the sanitizer switch (`VTR_ALLOC_SANITIZERS_TAKE_NEW`).
- `include/vtr/allocators/chunk_heap.hpp`: `chunk_page_heap<Sync, Source, ChunkBytes>`
  (decision 0113 items 3 and 4), `chunk_source`, `provider_chunks<P>`,
  `chunk_heap_stats`; its members' bodies in `detail/chunk_heap_impl.hpp`.
- `include/vtr/allocators/arena.hpp`: `arena_operations` (typed allocation) and
  `span_arena` (one span, mark and rewind).
- `include/vtr/allocators/arena_ref.hpp` (included by arena.hpp): the arenas lent per
  request: `arena_allocator`, `arena_mark`, `arena_ref`, `arena_source`, `owned_arena`,
  `arena_handle`, `block_arenas<A>`.
- `include/vtr/allocators/pool.hpp`: `buckets`, `bucket_pool<Source>`, `default_pool`
  and `cpu_arena`.
- `include/vtr/allocators/detail/chunk_carver.hpp`: the default pool's chunk carver
  (`pool_detail::chunk_carver<Source, Sync>`: chunks from a source, handed out by a bump
  pointer), no public type; the family's tests and benchmark reach it directly.
- `include/vtr/allocators/single_instance.hpp`: `single_instance_pool<Source>`.
- `include/vtr/allocators/std_adapter.hpp`: `std_allocator<T, A>`,
  `memory_resource_adapter<A>`, `from_std<Alloc>`, `from_pmr`.
- `include/vtr/allocators/testing/provider_contract.hpp`: the contract suite for
  providers.
- `include/vtr/allocators/testing/arenas.hpp`: `failing_arena` (its k-th allocation
  fails) and `test_arenas` (a counting, poisoning arena source failing the k-th
  allocation of each loan), for tests of code that takes a caller's arena (`http`,
  `http2`).

## Ownership
Providers and heaps never track ownership beyond their own bookkeeping; freeing memory the
heap did not allocate, or freeing twice, panics (block tags). Allocators of the family
take back what they handed out, with its size: a foreign pointer or a wrong size is
undefined (the page heap asserts its range).

## Concurrency
- `pages`, `untracked_pages`, `page_heap<concurrent>`, the chunk carver with `concurrent`
  and `default_pool` are thread-safe and lock-free. The memory orderings are stated in
  each header (release on every publication, acquire before every read of what was
  published); the stacks are push by compare-and-swap with take-all by exchange (no ABA),
  or tagged heads (the page heaps). `chunk_page_heap<concurrent, ...>` is lock-free on its
  runs, its stacks and its current chunk's bump; a spin lock serializes only its source's
  calls (a chunk taken or given back, a run above half a chunk) and a give-back's walk of
  the stacks. With `local` the lock is nothing.
- The system page heap is synchronized when hosted or `VTR_ALLOC_MAX_CPUS` is above 1.
  Its chunk, `VTR_ALLOC_PAGE_CHUNK_BYTES` (2 MiB by default, 0 on Cortex-M and RV32: one
  region the platform installs, which never grows), is a third configuration value like
  the two below.
- `default_pool`: each CPU's state is touched only by that CPU except its inbox. A
  freestanding image builds with `VTR_ALLOC_MAX_CPUS` (the toolchain sets it; with 1, the
  default, the pool's states have no inbox and the system page heap is unsynchronized: no
  atomic instruction) and defines `vtr_cpu_index()` when it is above 1. The value is per
  build, not per image: compiled libraries include the pool, so a UEFI image that starts
  no core still carries the multi-CPU path; the single-core x86 profile is a build of its
  own, the `kvm-x86_64-1core` preset. `VTR_ALLOC_MAX_CPUS` and `VTR_ALLOC_CPU_CHUNK_BYTES`
  are integer literals, the same in every translation unit: the per-CPU state is in an
  inline namespace named after them, and the platform runtime defines the configuration's
  symbol with `VTR_ALLOC_DEFINE_CONFIG`, so a translation unit built with other values
  fails to link. Hosted, a thread's state is abandoned at its exit and adopted by the next
  thread, with whatever was freed to it meanwhile.
- `bucket_pool`, `single_instance_pool`, `span_arena`, the chunk carver with `local` and
  the heaps have one owner. Per-core caches with batched remote frees and a fixed span per
  core are also `core-cache` (decision 0029).

## Limits and frames
- Fixed limits: a `region_provider<N>` holds up to N spans (an allocation never spans
  two); the heap's blocks are multiples of 16 bytes (`granule`) with a tag header.
- A `span_provider` (and each region of a `region_provider`) hands out whole chunks (its
  chunk size, the page by default), trims its span to chunk boundaries, and keeps its
  free list in the freed chunks themselves: no table, 48 bytes a region on a 64-bit
  target (its span, page and chunk sizes, the bump and the list's head).
- The page heap tracks runs of up to 2^31 pages (2^19 on 32-bit targets) in a side
  table of 4 bytes a page at the start of its region; a run freed at one order serves
  only that order.
- The chunk page heap: each chunk's first page is its header (a held-page count and the
  side table, 4 bytes a page), 1/512 of a 2 MiB chunk; runs of up to half a chunk come
  from chunks, larger ones from the source for themselves. Pages are indexed from a base
  fixed at the first chunk: chunks within 8 TiB of the first are served, others refused.
  It holds its current chunk and at most one wholly free spare; 64-bit targets only.
- The default pool's buckets end at 32 KiB, or below half the per-CPU chunk
  (`VTR_ALLOC_CPU_CHUNK_BYTES`, 256 KiB by default, 16 KiB on Cortex-M); larger requests
  go to tracked pages. A CPU's state takes one page and its arena chunks.
- No coroutines, no frames (the frames are `coro`'s).

## Known hazards
- **The free-list heap fragments.** It is first fit, so a long run of mixed sizes can
  leave a request failing with enough memory free in pieces. Request paths take no heap
  memory (phase 6c section 5 showed it); the heap is for setup and long-lived objects.
- **Single-owner types are not thread-safe**: a heap, a `bucket_pool`, a
  `single_instance_pool` or a local arena used from two threads, or from an interrupt
  handler, corrupts it.
- **The default pool is not interrupt-safe.** It is thread-safe across CPUs, but each
  CPU's state is unsynchronized: an interrupt handler that allocates or frees from it
  (a coroutine frame included) while the code it interrupted is inside the pool on the
  same CPU corrupts the free lists. Nothing allocates in an interrupt handler today.
- **Pool memory is never returned to pages.** A CPU's free lists keep what they held at
  their peak, and a hosted thread's state outlives the thread (it is adopted by the
  next). Blocks freed to an exited thread's state after it exited wait in its inbox until
  another thread adopts it: in a process whose thread count shrinks and never grows
  again, they are held to the end. Bound the peak, or use an arena whose destructor
  returns everything.
- **A provider's multi-chunk run goes back as single chunks** (decision 0113 item 2): a
  `span_provider`'s free list serves only requests of one chunk, so a later run takes a
  fresh bump, and many runs freed and asked for again can exhaust a span whose free
  chunks are scattered. Freeing at the bump lowers it over the chunks just below, which
  frees in order of address give back whole. A double free is not detected.
- **Page runs are never split or merged**, and untracked pages are never freed: a
  workload that frees many runs of one size and then asks for another grows the heap. In
  the chunk page heap a chunk whose runs all come back goes back whole, so that growth
  is given back; a chunk holding untracked pages never goes back.
- **A pop racing a give-back** finds the stacks empty while the give-back holds them and
  takes fresh pages or a chunk (a transient overdraw), and may read a link in a chunk
  already given back before its compare-and-swap fails: the source must leave a chunk it
  took back readable (the hosted source releases its pages but keeps it mapped; a no-OS
  platform's memory is always mapped).
- **`platform::memory()` and the system page heap share the platform's provider**, which
  is not synchronized: once other cores run, only the heap (under its lock) may call it.
- **A concurrent arena's install race can retire a chunk** with its tail unused
  (counted in `retired()`).
- **A single-instance pool held while its block is live** hands the same block out
  again: one live allocation at a time (a child awaited in a loop, its frame gone before
  the next call). Recursion, `when_all` children sharing one pool, or a task kept past
  its iteration overlap their frames. Its free does nothing, by design, so nothing can
  tell.
- **`cpu_arena` never frees**: memory taken from it in a loop grows without bound.
- **Natural alignment pads**: with no alignment given, 65 to 128 bytes take the 128-byte
  class (and below 256 a request skips the classes not 64-aligned). Pass `alignof(T)`
  where the type is known.

## Not supported
- Returning pool memory to pages, coalescing page runs within a chunk.
- A system page heap that grows on a build with no MMU (decision 0113 item 6): there it is
  one region.
- Growth of a `span_arena` or a heap beyond its region.

## Verification
- `allocators_test`: the span and region providers against the provider contract
  (`vtr/allocators/testing/provider_contract.hpp`, also run by `allocators-hosted` and the
  simulated faulty provider; it frees out of order and returns a run chunk by chunk),
  their free list, bump and trimming, span arenas, the arena handles and block arenas (an
  arena given back once, on destroy, release or assignment), a randomized heap workload,
  over-aligned requests refused. Mutations: `tests/mutations.json`.
- `allocators_arena_test`: typed allocation through every handle (alignment, a full
  arena, an overflowing count, empty text), mark and rewind through `arena_ref`,
  `owned_arena` and `arena_handle`, an arena that cannot rewind, and the testing arenas.
  `allocators_make_refused_1` and `_2`: `make` and `make_array` of a type with a
  destructor fail to compile with make's diagnostic (`_0`, a trivial type, compiles).
- `allocator_family_test` (also under linux-asan and linux-tsan): every member of the
  family, its buckets, exhaustion and failure, four-thread runs (no block handed out
  twice), cross-thread frees and thread exit, the adapters, and every allocator against
  sizes 1 to 40000 at every alignment up to 64 KiB.
- `allocators_chunk_heap_test` (11 cases; also under linux-tsan): the chunk page heap's
  growth, give-back with one spare (a spare used again is replaced, a current chunk wholly
  free when it retires goes back), a chunk given back and taken again, runs above half a
  chunk from the source, a refusing source, chunks below the first and outside the index
  window, and a pop racing a give-back (deterministic, and under four threads).

Per-test evidence is in `tests/README.md`.

## Benchmarks

2026-12-07, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), clang 20
optimized (linux-clang), fastest of 5 runs at a 1-minute load average of 4.2 to 6.6 (the
machine is shared). Reproduce with `tools/bench/collect.py allocators_bench`.

| Benchmark | ns/op |
|---|---|
| free_list_heap alloc+free 256 B (8 live) | 7.3 |
| free_list_heap alloc+free 256 B behind 512 small holes (2026-12-08, load about 2) | 4935 |

First fit and address-ordered free both walk the free list: about 10 ns per free block
passed. The heap is kept off request paths rather than made O(1).

The allocator family, 2026-12-09, same machine and method, load 1.5 to 2.2:

| Benchmark | ns/op |
|---|---|
| default_pool allocate+free 256 B (own thread) | 5.0 |
| default_pool allocate<256>+free (bucket at compile time) | 5.0 |
| default_pool free on another thread, merged and reused, per block | 34.5 |
| chunk carver (local) allocate 64 B | 6.4 |
| chunk carver (concurrent, one thread) allocate 64 B | 13.4 |
| single_instance_pool allocate+free | 1.0 |
| page_heap allocate+free one page | 26.5 |

With the single-instance pool's free a no-op (the same day, load 1.7 to 2.0): 0.5 ns
for its allocate and free (the loop's own cost included); the other rows unchanged within
0.3 ns.

The compile-time bucket costs the same as the run-time one here: the size is a constant
either way once inlined. The cross-thread figure includes a thread's start and exit
amortized over 4096 blocks, so it bounds the inbox's cost from above.
