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
- bucketed pools with per-CPU state, the default for coroutine frames;
- a single-instance pool for a coroutine called in a loop;
- adapters to and from standard and pmr allocators.

Coroutine frames take any of these (`coro`), the allocator's type a template argument, the
default pool by default. Allocators are passed by type, never erased: the family's only
type erasure is the pmr adapter. `held_allocator<A>` keeps one in a class (a pointer, or
nothing for a stateless A), and `single_instance_over<A>` is a single-instance pool over a
stateless A held as itself or a stateful one by reference (`allocator_ref`). The standard
and pmr adapters store their A by value: pass a stateful allocator to them as
`allocator_ref<A>`.

The per-request arena, a bump allocator freed wholesale, is not here: it is
`alloc::arena`, the `arena` component (decision 0114), which takes its pages from a buffer
pool and its larger runs from this family's `default_pool`.

Examples: `examples/allocators_example.cpp`. Hosted provider: `allocators-hosted`
(`mmap_provider`). Native provider: the UEFI platforms. Simulated provider with fault
injection: `simulation` (`faulty_provider`).

Untrusted input: none
Footprint gate: `allocators_footprint`

## Files

Each header opens with its contract; these lines say only what lives where.

- `include/vtr/allocators/provider.hpp`: backing-memory providers (decision 0014):
  `memory_provider`, `span_provider`, `region_provider<N>`.
- `include/vtr/allocators/paging.hpp`: `paging_provider` (decision 0205 item 11), a memory
  provider that also says its page sizes, takes a request for huge pages and decommits;
  `page_size_set`; `mapped_provider<Inner, Map>`, which makes a no-OS provider one.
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
  `chunk_heap_stats`, `page_gauge` (`gauge()`: the chunks' pages taken, held and free,
  read on demand; `system_pages_gauge()` in `pages.hpp`); its members' bodies in
  `detail/chunk_heap_impl.hpp`.
- `include/vtr/allocators/pool.hpp`: `buckets`, `bucket_pool<Source>`, `default_pool`
  and `cpu_bump`.
- `include/vtr/allocators/detail/chunk_carver.hpp`: the default pool's chunk carver
  (`pool_detail::chunk_carver<Source, Sync>`: chunks from a source, handed out by a bump
  pointer), no public type; the family's tests and benchmark reach it directly.
- `include/vtr/allocators/detail/parked_blocks.hpp`: the free blocks the default pool has
  sorted by chunk (decision 0235), no public type.
- `include/vtr/allocators/single_instance.hpp`: `single_instance_pool<Source>`.
- `include/vtr/allocators/std_adapter.hpp`: `std_allocator<T, A>`,
  `memory_resource_adapter<A>`, `from_std<Alloc>`, `from_pmr`.
- `include/vtr/allocators/testing/provider_contract.hpp`: the contract suites for
  providers, `provider_contract` and, for a paging provider, `paging_contract`.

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
- `bucket_pool`, `single_instance_pool`, the chunk carver with `local` and the heaps have
  one owner. Per-core caches with batched remote frees and a fixed span per core are also
  `core-cache` (decision 0029).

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
  go to tracked pages. A CPU's state takes one page (never given back) and its arena
  chunks, runs of tracked pages: each chunk's header counts its blocks out, and an empty
  chunk is kept as the CPU's one spare or goes back to the pages (decisions 0113 and
  0235). A CPU whose blocks are all back holds its current chunk and at most one spare. A
  chunk's header is 1040 bytes of its 256 KiB (about 440 of 16 KiB on Cortex-M), most of
  it the lists of its parked blocks.
- No coroutines, no frames (the frames are `coro`'s).

## Known hazards
- **The free-list heap fragments.** It is first fit, so a long run of mixed sizes can
  leave a request failing with enough memory free in pieces. Request paths take no heap
  memory (phase 6c section 5 showed it); the heap is for setup and long-lived objects.
- **Single-owner types are not thread-safe**: a heap, a `bucket_pool`, a
  `single_instance_pool` or a local chunk carver used from two threads, or from an
  interrupt handler, corrupts it.
- **The default pool is not interrupt-safe.** It is thread-safe across CPUs, but each
  CPU's state is unsynchronized: an interrupt handler that allocates or frees from it
  (a coroutine frame included) while the code it interrupted is inside the pool on the
  same CPU corrupts the free lists. Nothing allocates in an interrupt handler today.
- **A pool chunk goes back only when every block in it is back.** One long-lived block
  holds its whole chunk (256 KiB by default), whatever else in it is free, and a block
  freed on another CPU counts as out until its owner merges its inbox (on allocating from
  an empty list, or `collect()`). A hosted thread's state outlives the thread (it is
  adopted by the next): blocks freed to an exited thread's state wait in its inbox until
  another thread adopts it, and in a process whose thread count shrinks and never grows
  again, they and their chunks are held to the end.
  So a burst that leaves a few blocks behind can keep all its memory: 25 blocks left of
  100,000 of 64 bytes, one to a chunk, hold all 25 chunks, 6 MiB. The free blocks are used
  again, by requests of their own size class only.
- **A burst's give-back is paid by the frees of the burst** (decision 0235): freeing n
  blocks looks at about n more, in any order, and one free looks at 1024 at most
  (`default_pool::max_free_steps`). Blocks freed in a scattered order cost a cache miss
  each. That bound does not cover merging an inbox (one allocation or `collect()` takes in
  all that waits there) nor a chunk's return to the page heap: about once in seven chunks
  a 2 MiB page chunk is given back too, a system call when hosted and a walk of the page
  heap's free runs. That walk grows with the free runs, so freeing a great many single
  pages in a scattered order is quadratic in the pages: 5 ms for 100 MB, 1.3 s for 800 MB.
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
- **A huge run goes back whole.** `allocate_huge`'s run is not returned in pieces: over
  the system pages, a run above half a chunk is the source's own and a piece of it would
  leak.
- **`mapped_provider` believes its `Map`**: it reports the page sizes it is given, not what
  the page tables hold. A platform's `mapped_page_sizes` is checked against the tables on
  QEMU (`paging_qemu` and its AArch64 counterparts).
- **A concurrent chunk carver's install race can retire a chunk** with its tail unused
  (counted in `retired()`).
- **A single-instance pool held while its block is live** hands the same block out
  again: one live allocation at a time (a child awaited in a loop, its frame gone before
  the next call). Recursion, `when_all` children sharing one pool, or a task kept past
  its iteration overlap their frames. Its free does nothing, by design, so nothing can
  tell.
- **`cpu_bump` never frees**: memory taken from it in a loop grows without bound.
- **Natural alignment pads**: with no alignment given, 65 to 128 bytes take the 128-byte
  class (and below 256 a request skips the classes not 64-aligned). Pass `alignof(T)`
  where the type is known.

## Not supported
- Returning part of a pool chunk to pages, coalescing page runs within a chunk.
- A system page heap that grows on a build with no MMU (decision 0113 item 6): there it is
  one region.
- Growth of a heap beyond its region.
- Decommit with no operating system: `mapped_provider::decommit` keeps the pages and says so.

## Verification
- `allocators_test` (17 cases): the span and region providers against the provider contract
  (`vtr/allocators/testing/provider_contract.hpp`, also run by `allocators-hosted`, the
  simulated faulty provider and the no-OS platforms' `paging_demo`), `mapped_provider`
  against it and the paging contract, their free list, bump and trimming, a randomized
  heap workload, over-aligned requests refused. Mutations: `tests/mutations.json`.
- `allocator_family_test` (also under linux-asan and linux-tsan): every member of the
  family, its buckets, exhaustion and failure, four-thread runs (no block handed out
  twice), cross-thread frees and thread exit, the adapters, and every allocator against
  sizes 1 to 40000 at every alignment up to 64 KiB.
- `allocators_chunk_heap_test` (13 cases, 12 under the sanitizers; also under
  linux-tsan): the chunk page heap's growth, give-back with one spare (a spare used again
  is replaced, a current chunk wholly free when it retires goes back), a chunk given back
  and taken again, runs above half a chunk from the source, a refusing source, chunks
  below the first and outside the index window, a pop racing a give-back (deterministic,
  and under four threads), and the gauge (its own heap's and the system pages').
- `allocators_giveback_test` (9 cases; also under linux-asan and linux-tsan): the default
  pool's chunks given back: the counted carver's spare and give-back, the current chunk
  never empty until the bump moves on, a pool grown, emptied and given back (with the
  system pages' gauge), a chunk freed on another thread held until its owner merges, two
  threads trading blocks while chunks go back, and the carved and largest-carved counts.
- `allocators_burst_test` (9 cases; also under linux-asan and linux-tsan): what giving a
  burst back costs, in blocks looked at: in all and in one free, in four orders, for
  small, mixed and large blocks and for blocks freed on another thread; none for a level
  load.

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
