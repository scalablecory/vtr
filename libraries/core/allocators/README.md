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
- lock-free page runs, the first level of the family;
- arenas: bump allocation, freed wholesale;
- bucketed pools with per-CPU state, the default for coroutine frames;
- a single-instance pool for a coroutine called in a loop;
- adapters to and from standard and pmr allocators.

Coroutine frames take any of these (`coro`), the allocator's type a template argument,
the default pool by default. Allocators are passed by type, never erased: the family's
only type erasure is the pmr adapter. `held_allocator<A>` keeps one in a class (a pointer,
or nothing for a stateless A), and `single_instance_over<A>` is a single-instance pool
over a stateless A held as itself or a stateful one by reference (`allocator_ref`). The
standard and pmr adapters store their A by value: pass a stateful allocator to them as
`allocator_ref<A>`.

Examples: `examples/allocators_example.cpp`. Hosted provider: `allocators-hosted`
(`mmap_provider`). Native provider: the UEFI platforms. Simulated provider with fault
injection: `simulation` (`faulty_provider`).

Untrusted input: none
Footprint gate: `allocators_footprint`

## Files

Providers, heaps and arenas over caller-given memory (decision 0014):
- `include/vtr/allocators/provider.hpp`: `memory_provider` concept, `alloc_error`,
  `span_provider` (regions from one fixed span), `region_provider<N>` (from up to N spans,
  first fit in the order added; nothing spans two).
- `include/vtr/allocators/arena.hpp`: `span_arena`, a bump arena over one span with mark/rewind
  (formerly `arena`).
- `include/vtr/allocators/heap.hpp`: `heap` interface for independent heaps; `free_list_heap`.
- `include/vtr/allocators/testing/provider_contract.hpp`: contract suite for providers.

The allocator family (decision 0040), all sharing one concept, `void* allocate(size,
align)` and `void deallocate(p, size, align)` with the size and alignment given to
allocate, and nullptr for out of memory. `align` defaults to `natural`: the size rounded
up to a power of two from 16 to 64 bytes, so a block under a cache line never crosses
one and a larger block starts on one (coroutine frames, which know no type, get this);
a caller that knows its type passes `alignof(T)` and gets at least 16. Every type also
has `allocate<Size, Align>()` and `deallocate<Size, Align>(p)`, with the rounding,
bucket choice and alignment arithmetic done at compile time; `alloc::allocate<S, A>(a)`,
`create<T>(a, args...)` and `destroy(a, p)` use them.
- `include/vtr/allocators/allocator.hpp`: the `allocator` and `allocation_source` concepts,
  `natural_alignment`, `create`/`destroy`, `deallocate_is_noop`, `allocator_ref`, the
  `concurrent` and `local` sync policies.
- `include/vtr/allocators/pages.hpp`: `page_heap<Sync>` (lock-free page runs over one region:
  tracked runs of power-of-two pages aligned to their size, on per-order Treiber stacks
  with tagged heads, the pages skipped for alignment pushed on the smaller orders'
  stacks; untracked aligned pages by compare-and-swap bump), and the singletons `pages`
  (tracked: deallocate returns the memory) and `untracked_pages` (no deallocation; for
  the per-CPU allocators). Hosted, they are aligned `::operator new`; freestanding,
  `system_page_heap()`, which the platform fills at start (`install_system_pages`).
- `include/vtr/allocators/arena.hpp` (continued): `arena<Source, Sync>`, chunks from a source handed out by
  a bump pointer, deallocate a no-op, every chunk returned by the destructor; lock-free
  with `concurrent` (the default), no atomic instructions with `local`.
- `include/vtr/allocators/pool.hpp`: `buckets` (40 classes, 16 B to 32 KiB, each block aligned
  to the largest power of two dividing its class up to 64, constexpr `index(n, align)`;
  alignments above 64 go to pages), `bucket_pool<Source>` (one owner), `default_pool`
  (the thread-safe singleton:
  a state per CPU, or per thread hosted, over that CPU's arena, with a lock-free inbox for
  blocks freed on other CPUs; `allocate<N>()` picks the bucket at compile time), and
  `cpu_arena` (the per-CPU arena as an allocator).
- `include/vtr/allocators/single_instance.hpp`: `single_instance_pool<Source>`, one block reused
  by every allocation (for a coroutine called in a loop): allocate is one compare and the
  block's address, deallocate does nothing (`deallocate_is_noop`), the destructor returns
  the block if one was taken. The block is aligned naturally for its size (more only if a
  request asked for more), so every smaller natural request fits it; a larger or more
  aligned request replaces it.
- `include/vtr/allocators/std_adapter.hpp`: `std_allocator<T, A>` and `memory_resource_adapter<A>`
  (the family as standard and pmr allocators), `from_std<Alloc>` and `from_pmr` (the
  other way).

## Ownership
Providers and heaps never track ownership beyond their own bookkeeping; freeing memory the
heap did not allocate, or freeing twice, panics (block tags). Allocators of the family
take back what they handed out, with its size: a foreign pointer or a wrong size is
undefined (the page heap asserts its range).

## Concurrency
- `pages`, `untracked_pages`, `page_heap<concurrent>`, `arena<S, concurrent>` and
  `default_pool` are thread-safe and lock-free. The memory orderings are stated in each
  header (release on every publication, acquire before every read of what was
  published); the stacks are push by compare-and-swap with take-all by exchange (no
  ABA), or tagged heads (the page heap).
- `default_pool`: each CPU's state is touched only by that CPU except its inbox. A
  freestanding image builds with `VTR_ALLOC_MAX_CPUS` (the toolchain sets it; with 1, the
  default, the pool's states have no inbox and the system page heap is unsynchronized:
  no atomic instruction) and defines `vtr_cpu_index()` when it is above 1. The value is
  per build, not per image: compiled libraries include the pool, so a UEFI image that
  starts no core still carries the multi-CPU path; the single-core x86 profile is a
  build of its own, the `kvm-x86_64-1core` preset (review CA-4). `VTR_ALLOC_MAX_CPUS`
  and `VTR_ALLOC_CPU_CHUNK_BYTES` are integer literals, the same in every translation
  unit: the per-CPU state is in an inline namespace named after them, and the platform
  runtime defines the configuration's symbol with `VTR_ALLOC_DEFINE_CONFIG`, so a
  translation unit built with other values fails to link (review CA-3). Hosted, a thread's state is abandoned at its exit and adopted by
  the next thread, with whatever was freed to it meanwhile.
- `bucket_pool`, `single_instance_pool`, `span_arena`, `arena<S, local>` and the heaps
  have one owner. Per-core caches with batched remote frees and a fixed span per core are
  also `core-cache` (decision 0029).

## Limits and frames
- Fixed limits: a `region_provider<N>` holds up to N spans (an allocation never spans
  two); the heap's blocks are multiples of 16 bytes (`granule`) with a tag header.
- The page heap tracks runs of up to 2^31 pages (2^19 on 32-bit targets) in a side
  table of 4 bytes a page at the start of its region; a run freed at one order serves
  only that order.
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
- **Page runs are never split or merged**, and untracked pages are never freed: a
  workload that frees many runs of one size and then asks for another grows the heap.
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
- Returning pool memory to pages, coalescing page runs.
- Growth of a `span_arena` or a heap beyond its region.

## Verification
- `tests/allocators_test.cpp`: the span provider against the provider contract
  (`vtr/allocators/testing/provider_contract.hpp`, also run by `allocators-hosted` and
  the simulated faulty provider), span arena mark and rewind, a randomized heap workload
  that must coalesce back to one block, over-aligned requests refused.
- `tests/family_test.cpp` (`allocator_family_test`, also under linux-asan and
  linux-tsan): every size's bucket; the page heap's orders, reuse, alignment, exhaustion,
  and four threads allocating and freeing runs (no page handed out twice); arenas'
  chunks, lone chunks, out of memory, aligned chunks naming their owner, and four
  threads allocating at once (no byte handed out twice, every chunk returned); bucket
  pools; the default pool's reuse at both bucket paths, a block freed on another thread
  merged by allocation and by `collect()`, a thread's state adopted with its inbox by
  the next thread, allocation in a thread-local destructor after the pool's exit hook,
  and four threads trading blocks; the single-instance pool's reuse (run-time and
  compile-time sizes), growth, failure and recovery, natural block alignment (a block
  taken for a small explicit alignment still natural for its size) and realignment,
  one block at a time through the alignment sweep; the standard and pmr adapters,
  over-aligned types included;
  every allocator against sizes 1 to 40000 at alignments natural, 1 to 64 KiB (each block
  aligned, none overlapping, each freed with its size and alignment, which a recording
  source checks); natural alignment keeping small blocks inside one cache line; the
  compile-time and run-time forms picking the same bucket; `create`/`destroy`; the page
  heap's aligned runs and recycled gaps.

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
| arena (local) allocate 64 B | 6.4 |
| arena (concurrent, one thread) allocate 64 B | 13.4 |
| single_instance_pool allocate+free | 1.0 |
| page_heap allocate+free one page | 26.5 |

With the single-instance pool's free a no-op (the same day, load 1.7 to 2.0): 0.5 ns
for its allocate and free (the loop's own cost included); the other rows unchanged within
0.3 ns.

The compile-time bucket costs the same as the run-time one here: the size is a constant
either way once inlined. The cross-thread figure includes a thread's start and exit
amortized over 4096 blocks, so it bounds the inbox's cost from above.
