# allocators

Status: preview (0.4.0). Decisions 0014, 0040, 0113.

Names: target `vtr::allocators`, include `<vtr/allocators/...>`, namespace `vtr::alloc`.

Memory for code with no process-wide heap: providers hand out large regions, and the
allocator family serves objects and coroutine frames from them. Every allocator of the
family meets one concept and is passed by type, so a caller pays only for the one it
picks. Header-only and freestanding.
[USAGE.md](USAGE.md) shows it in use.

- Backing-memory providers over caller-given spans, with a shared contract suite.
- Independent heaps (a first-fit free list) over a block of memory.
- Lock-free page runs over chunks taken from the system as they are needed and given back
  when wholly free.
- Bucketed pools with per-CPU state, the default for coroutine frames.
- A single-instance pool for a coroutine called in a loop.
- Adapters to and from standard and pmr allocators.
- Two allocators as one, the second for what the first has no room for.
- An allocator with a limit, for what strangers make a program allocate.
- For tests, an allocator that counts.

API: `vtr/allocators/allocator.hpp` (the concept, `create`, `destroy`),
`vtr/allocators/pool.hpp` (`default_pool`), `vtr/allocators/std_adapter.hpp`,
`vtr/allocators/first_of.hpp`, `vtr/allocators/limited.hpp`, `vtr/allocators/heap.hpp`,
`vtr/allocators/pages.hpp`, `vtr/allocators/provider.hpp`,
`vtr/allocators/single_instance.hpp`,
`vtr/allocators/testing/counting.hpp`. Each header's comments are the reference.

Examples: `examples/allocators_example.cpp` (sounds in fast memory while there is room),
`examples/allocators_upload.cpp` (a limit for what strangers send),
`examples/allocators_playlist.cpp` (a class that takes its memory from anywhere),
`examples/allocators_jobs.cpp` (a list in the pool, and what the pool counts),
`examples/allocators_speed.cpp` (the pool beside `malloc`) and
`examples/allocators_playlist_test.cpp` (a test that counts).

Coroutine frames take any allocator of the family (`coro`), the default pool by default.
`held_allocator<A>` keeps one in a class (a pointer, or nothing for a stateless A), and
`single_instance_over<A>` is a single-instance pool over a stateless A held as itself or a
stateful one by reference (`allocator_ref`). The standard and pmr adapters store their A
by value: pass a stateful allocator to them as `allocator_ref<A>`.

The per-request arena, a bump allocator freed wholesale, is not here: it is
`alloc::arena`, the `arena` component (decision 0114). It has no `deallocate`, so it is
not an allocator of this family, and no coroutine frame's or container's.

The system's pages come from the platform: in an image from the platform's own provider, in
a hosted program from the archive `vtr::system-pages` (`allocators-hosted`'s, on Windows
`allocators-windows`'s), which `vtr::allocators` links. A program that takes no pages has
nothing of it. `simulation` has a provider and an allocator that fail on request
(`faulty_provider`, `faulty_allocator`).

A hosted program replaces the page source by defining `take_system_chunks`,
`give_system_chunks` and `cool_system_pages` in one of its own source files. Where the
definitions are in a library, set the property `VTR_OWN_SYSTEM_PAGES` on the program,
which leaves `vtr::system-pages` out: without it the linker takes whichever library comes
first, and says nothing (`tests/consumer/own_pages/`).

Untrusted input: none.
Footprint gate: `allocators_footprint`.

## Files

Each header opens with its contract; these lines say only what lives where.

- `include/vtr/allocators/provider.hpp`: backing-memory providers (decision 0014):
  `memory_provider`, `span_provider`, `region_provider<N>`, and `answers_when_out<P>`,
  false for one over a source that ends the program.
- `include/vtr/allocators/paging.hpp`: `paging_provider` (decision 0205 item 11), a memory
  provider that also says its page sizes, takes a request for huge pages and decommits;
  `may_take_pages<P>`, false for one that says it never decommits; `page_size_set`;
  `mapped_provider<Inner, Map>`, which makes a no-OS provider one.
- `include/vtr/allocators/heap.hpp`: independent heaps, `heap` and `free_list_heap`, which
  is an allocator of the family too.
- `include/vtr/allocators/first_of.hpp`: `first_of<First, Second>`, `global<object>` and
  the concepts `knows_its_own` (`owns(p)`) and `tells_when_full` (`try_allocate`, or a
  limit).
- `include/vtr/allocators/limited.hpp`: `limited<Memory, Sync>`, at most so many bytes
  out.
- `include/vtr/allocators/allocator.hpp`: the family's concept (decision 0040),
  `allocator` and `allocation_source`, natural alignment, `create`/`destroy`,
  `allocator_ref`, `can_refuse<A>` (true for one with a limit), the `concurrent` and
  `local` sync policies.
- `include/vtr/allocators/pages.hpp`: `page_heap<Sync>` (one region), the system page
  source's functions (`take_system_chunks`, `give_system_chunks`, and when hosted
  `cool_system_pages`), `system_chunks`,
  `system_page_heap()`, the `pages` and `untracked_pages` singletons, `pages_provider`,
  and the sanitizer switch (`VTR_ALLOC_SANITIZERS_TAKE_NEW`).
- `include/vtr/allocators/chunk_heap.hpp`: `chunk_page_heap<Sync, Source, ChunkBytes>`
  (decision 0113 items 3 and 4), `chunk_source`, `cooling_source`, `provider_chunks<P>`,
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
- `include/vtr/allocators/detail/free_block.hpp`: a free block's link and, under
  AddressSanitizer, its poison, no public type.
- `include/vtr/allocators/single_instance.hpp`: `single_instance_pool<Source>`.
- `include/vtr/allocators/std_adapter.hpp`: `std_allocator<T, A>`,
  `memory_resource_adapter<A>`, `from_std<Alloc>`, `from_pmr`.
- `include/vtr/allocators/new_or_crash.hpp`: a hosted program's `new` that ends it without
  memory; included once, in the file with `main`.
- `include/vtr/allocators/testing/counting.hpp`: `counting<Memory>`, which counts blocks
  and bytes.
- `include/vtr/allocators/testing/free_blocks.hpp`: `take_free_blocks`, which tells how much
  of the default pool an operation used (the examples `*_cost.cpp` of the storage libraries).
- `include/vtr/allocators/testing/provider_contract.hpp`: the contract suites for
  providers, `provider_contract` and, for a paging provider, `paging_contract`.
- `include/vtr/allocators/testing/refused_frames.hpp`: a default pool that a test can
  empty (`emptied_pool`), to see what a refused coroutine frame does.
- `include/vtr/allocators/testing/refuse_nth.hpp`: `refuse_nth`, which refuses exactly the
  n-th request to the default pool, so that a test gives each frame of an operation its
  turn (`vtr_test`'s `REFUSES_NTH`).
- `include/vtr/allocators/testing/refusing_pages.hpp`: a system page source that a test
  can close (`no_more_pages`), to see what a program does when the machine has no memory
  left.
- `examples/playlist.hpp`: the class that two of the examples share.

## Ownership, cancellation, allocation

Providers and heaps never track ownership beyond their own bookkeeping; freeing memory the
heap did not allocate, or freeing twice, panics (block tags). Allocators of the family
take back what they handed out, with its size: a foreign pointer or a wrong size is
undefined (the page heap asserts its range). Nothing waits, so nothing can be cancelled.

Under AddressSanitizer `default_pool` poisons a block from its free until it is taken
again, so a read or a write of a coroutine's frame that is gone, or a second free, is
reported (`use-after-poison`). The block freed last is the next one given out, and once it
is, an old pointer to it is not found. Other builds have no code for it.

### Errors

**Without memory the program ends** (decision 0295). Each source says it where it has
none, with its name and the bytes asked for (`vtr::out_of_memory`), so an allocator's
answer needs no look: `page heap` (the default pool's memory comes from there too),
`free-list heap`, `pool chunks` and `std_allocator` (a size past `max_request`),
`from_std` and `from_pmr` (whatever the allocator or resource under them throws). An
alignment that is no power of two is a fault of the caller and panics.

Two things answer instead. A provider lies below the sources and returns `alloc_error` as
a value; `pages_provider` and what maps it lie above one and end the program
(`answers_when_out`). And an allocator with a limit refuses past it: `limited`, and what
passes its answer on, has `can_refuse` and returns `nullptr`. Over such a one
`std_allocator` and `memory_resource_adapter` throw `out_of_space` (`no_space`), and the
container is as it was. `try_allocate`, of `free_list_heap` and `first_of`, is for who has
another heap to ask. Nothing else here throws.

### Concurrency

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
  one owner.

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
  fixed at the first chunk: chunks within 8 TiB of the first are served, and one that is
  farther away counts as no memory.
  It holds its current chunk and at most one wholly free spare; 64-bit targets only.
- When hosted, at most 79 free runs of a size from 16 to 64 KiB keep their memory, 39 of
  128 KiB, and 4 of 1 MiB (`warm_runs`, and a quarter more before any goes back); the
  others have none until somebody takes them. A load that stays within that asks the
  system for nothing. One that swings over it pays a system call for about a run, and a
  page fault for each page that is used again: 2,000 secure connections of `web-server`
  that are busy for a second and quiet for two, again and again, some 590 calls and 1,800
  more faults a second, which is about 4 ms of a processor by the prices in
  `allocators-hosted`'s README.
- The default pool's buckets end at 32 KiB, or below half the per-CPU chunk
  (`VTR_ALLOC_CPU_CHUNK_BYTES`, 256 KiB by default, 16 KiB on Cortex-M); larger requests
  go to tracked pages. A CPU's state takes one page (never given back) and its arena
  chunks, runs of tracked pages: each chunk's header counts its blocks out, and an empty
  chunk is kept as the CPU's one spare or goes back to the pages (decisions 0113 and
  0235). A CPU whose blocks are all back holds a few chunks, however large the burst was
  (Known hazards). A chunk's header is 1040 bytes of its 256 KiB (416 of 16 KiB on
  Cortex-M), most of it the lists of its parked blocks.
- No coroutines, no frames (the frames are `coro`'s).

## Known hazards
- **The free-list heap fragments.** It is first fit, so a long run of mixed sizes can
  end the program with enough memory free in pieces. It is for setup and
  long-lived objects; no request path in the tree takes memory from it.
- **What a stranger can make large ends the program** when nothing bounds it: give it a
  limit (`limited`), or refuse the size before asking for memory.
- **A container over a limit may throw `out_of_space`** from any call that makes it
  larger. In a function that is `noexcept` that ends the program.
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
  again, they and their chunks are held to the end. So a burst that leaves a few blocks
  behind can keep all its memory: 25 blocks left of 100,000 of 64 bytes, one to a chunk,
  hold all 25 chunks, 6 MiB. The free blocks are used again, by requests of their own size
  class only.
- **A burst's give-back is paid by the frees of the burst** (decision 0235): freeing n
  blocks looks at about n more, in any order (2n at most), and one free looks at 1024 at
  most (`default_pool::max_free_steps`). Blocks freed in a scattered order cost a cache
  miss each. A load that comes and goes by up to about 4000 small blocks looks at none.
  What stays when all are back does not grow with the burst: 2 or 3 chunks after a burst
  of 7000 blocks or more, and up to 7 (1.75 MiB) after a smaller one of blocks of 256
  bytes or less. The bound on one free does not cover merging an inbox (one allocation or
  `collect()` takes in all that waits there) nor a chunk's return to the page heap: about
  once in seven chunks a 2 MiB page chunk is given back too, a system call when hosted and
  a walk of the page heap's free runs. That walk grows with the free runs, so freeing a
  great many single pages in a scattered order is quadratic in the pages: 5 ms for 100 MB,
  1.3 s for 800 MB.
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
- **`mapped_provider` believes its `Map`**: it reports the page sizes it is given, not
  what the page tables hold. A platform's `mapped_page_sizes` is checked against the
  tables on QEMU (`paging_qemu` and its AArch64 counterparts).
- **A concurrent chunk carver's install race can retire a chunk** with its tail unused
  (counted in `retired()`).
- **A single-instance pool held while its block is live** hands the same block out again:
  one live allocation at a time (a child awaited in a loop, its frame gone before the next
  call). Recursion, `when_all` children sharing one pool, or a task kept past its
  iteration overlap their frames. Its free does nothing, by design, so nothing can tell.
- **A shared library can have a page heap of its own.** The heap is a variable that every
  file which uses it defines, and the dynamic linker makes them one. Where the library
  hides its symbols (`-fvisibility=hidden`) it cannot, and the program and the library then
  have two heaps (Linux, GCC 14 and Clang 20). Free memory on the side that took it.
- **`cpu_bump` never frees**: memory taken from it in a loop grows without bound.
- **Natural alignment pads**: with no alignment given, 65 to 128 bytes take the 128-byte
  class (and below 256 a request skips the classes not 64-aligned). Pass `alignof(T)`
  where the type is known.

## Not supported
- Returning part of a pool chunk to pages, coalescing page runs within a chunk.
- A system page heap that grows on a build with no MMU (decision 0113 item 6): there it is
  one region.
- Growth of a heap beyond its region.
- Decommit with no operating system: `mapped_provider::decommit` keeps the pages and says
  so.

## Verification
- `allocators_test` (28 cases): the providers against the shared contract, the heap under
  a random load of sizes and alignments, `first_of`, `limited` (four threads at once too),
  the counting allocator, and a container at its limit.
- `allocator_family_test`: every allocator of the family at sizes 1 to 40000 and
  alignments up to 64 KiB, four threads, and the adapters.
- `allocators_chunk_heap_test` (13 cases, 12 under the sanitizers): the page heap's
  growth, give-back and races.
- In the three above, each source without memory ends a child process with its message.
- `allocators_cold_runs_test` (13 cases): which free runs give their memory back and when,
  that nobody has one meanwhile, and random loads against a list of what is held.
- `allocators_giveback_test` (9 cases): the default pool's chunks given back.
- `allocators_burst_test` (13 cases): what giving a burst back costs, in blocks looked at,
  in all and in one free, in four orders; what stays after it; none for a level load.
- `allocators_poison_test` (4 cases): under linux-asan, a freed block is hidden until it
  is taken again, on every way through the pool; elsewhere nothing is.
- The six tests above also run under linux-tsan, and the pool's under linux-asan.
- `allocators_new_or_crash_test` (5 cases; not under the sanitizers, whose `new` stays):
  each form of `new` without memory, and ordinary use.
- The examples' output, compared line for line, but for the times of `allocators_speed`.
- Mutations: `tests/mutations.json`.

What each covers is in `tests/README.md`.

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

The default pool, 2026-12-24, AMD Ryzen 9 5950X under WSL2, not pinned, clang 20, fastest
of 3 runs at a load of 1.4 to 1.2, before decision 0235 and with it:

| Benchmark | before, ns/op | now, ns/op |
|---|---|---|
| default_pool allocate+free 256 B (own thread) | 1.93 | 1.93 |
| default_pool allocate<256>+free (bucket at compile time) | 1.93 | 1.92 |
| default_pool free on another thread, merged and reused, per block | 17.7 | 17.8 |
| default_pool burst of 100,000 x 64 B freed in order, per block | 11.4 | 12.1 |
| default_pool burst of 100,000 x 64 B freed shuffled, per block | 158 | 16.2 |

Decision 0235 has the merge by batch size, beside glibc's `malloc`: 3.1 to 3.5 ns a block
for 256 to 8192 blocks, `malloc` 5.7 to 6.1.

Beside other heaps, 2026-12-24, the same machine, not pinned. The first two rows are
`allocators_speed` with clang 20 (linux-clang), the quickest of five, at a load of 1.2;
the others are from a shared machine (load 3 to 5), `gheap`'s column from 2026-12-23. A
dash is not measured:

| Work | default_pool | glibc 2.39 `malloc` | `gheap` |
|---|---|---|---|
| a list of 100, a million times one out and one in | 5.3 ms | 12.5 ms | - |
| a map of 100,000 random numbers built and destroyed | 14.0 ms | 15.9 ms | - |
| the same map destroyed (GCC 14, `-O2`, as the rows below) | 1.4 ms | 1.6 ms | 1.4 ms |
| a map of 400,000 destroyed | 13 ms | 22 ms | 10 ms |
| a map of 1,600,000 destroyed | 0.09 s | 0.13 s | 0.10 s |
