# 0040: The allocator family and coroutine frame allocation

- Status: accepted (2026-12-10, by the owner; proposed on the `coro-alloc` branch under
  the owner's delegation for ad-hoc sessions, 2026-12-09)
- Date: 2026-12-09
- Phase: ad-hoc (`plan/adhoc/coro-alloc.md`); extends 0013 and 0014
- Governs: `cmake/`, `libraries/`, `platforms/`

## Context
The owner's research note "Task Pools" (quoted in the branch plan) asks for a family of
allocators sharing one concept, `allocate(size)` and `deallocate(p, size)` (the owner
added an alignment to both during the session: alternative 9): page
allocators (tracked and untracked singletons), thread-safe arenas with a per-CPU
instance, a bucketed pool singleton with a per-CPU instance over the per-CPU arena and a
compile-time bucket for constant sizes, a single-instance pool for coroutines called in a
loop, adapters to the standard allocator models, lock-free algorithms (on bare metal, a
CPU-local unsynchronized structure plus a lock-free buffer other CPUs post to, emptied in
one operation), and coroutine frames from any of them, the bucketed pool by default.

Before this record, frames came from `frame_resource` objects (fixed pools, pool sets) or
the profile default (`::operator new` hosted, the platform's `vtr_frame_allocate`
freestanding), with an 8-byte trailer naming the resource; the only thread-safe
allocation was the hosted heap's; `core-cache` (decision 0029) has per-core caches with
batched remote frees over fixed spans.

The owner, during the session (2026-12-09): "i would not expect a type-erased allocator
to be used except through a PMR adapter. coroutines need to take their allocator as a
template argument." Alternative 3 records the change.

## Alternatives
1. **Where the family lives.** (a) In `allocators` (portable, header-only); (b) a new
   library. `coro` must default to the pool, so either way `coro` depends on it. (a):
   `allocators` already holds the provider concept and arenas; atomics come from
   `<atomic>`, freestanding, with no `sync` dependency.
2. **Frame trailer.** The promise's `operator delete` is given only the address and size,
   so the frame must say how to free it, whatever the caller passed. (a) Always two words
   (allocator object and operations): 8 more bytes on every frame, and existing pool
   sizes measured with one word would overflow; (b) a tagged word: 0 for the default
   pool, else a pointer to a per-type constant holding the allocator type's deallocate
   function, with a low bit saying whether the allocator object follows. Two words only
   for allocators whose deallocate needs their object.
3. **Allocator passing.** (a) Every coroutine takes its allocator as a template argument
   (`std::allocator_arg, A&`), and every class with member coroutines takes the
   allocator type as a template parameter (the default pool by default), keeping the
   object in an `alloc::held_allocator<A>` (a pointer, or nothing when stateless); (b)
   one type-erased handle (`frame_allocator`, two words) in library configs and
   parameters, with typed `std::allocator_arg, A&` for callers who want it. (b) was
   built first (fewer template parameters, no API change for callers who pass none); the
   owner rejected it: a type-erased allocator belongs only behind the pmr adapter. (a)
   costs an instantiation per allocator type, which a composition chooses once, and
   gains inlined allocation (no indirect call) and no erased state in configs.
4. **Per-CPU identity.** Hosted: (a) `thread_local` state destroyed at thread exit (a
   block freed later would reach freed state); (b) state that outlives its thread,
   abandoned at exit and adopted by the next new thread. Freestanding: a platform hook
   `vtr_cpu_index()` (the HAL's `this_core()`), only when more than one CPU is built for.
5. **Remote frees.** (a) `core-cache`'s bounded rings with batches and explicit
   flush/collect; (b) the research note's design: an unbounded lock-free stack per owner
   (push by compare-and-swap, the owner takes everything with one exchange), merged when
   a free list runs dry. (b) needs no bound, no flush and has no ABA (push-only plus
   take-all).
6. **Owner lookup.** (a) A header per block (16 bytes, as `core-cache`); (b) the
   per-CPU arena's chunks aligned to their size, the owner in the chunk header, found by
   masking. (b) costs nothing per block.
7. **Freestanding pages.** (a) Each platform implements page hooks; (b) a portable
   lock-free `page_heap` in the library, given its memory by the platform at start.
8. **Single-instance pool misuse** (a second allocation while its block is live): (a)
   panic; (b) serve it from the source and count it; (c) nothing: deallocate never does
   anything, so nothing knows the block is live. (b) was built first: it needs an in-use
   flag set by allocate and cleared by deallocate, which makes the free a call (a frame's
   trailer then names the pool and `operator delete` calls through it): 11.0 ns per frame
   against 9.3 from the default pool. The owner (2026-12-09): "a frame from the
   single-instance pool should cost reading a pointer to allocate ... the free literally
   does nothing. there's no way a thread-safe default allocator is faster than it", and
   "the single-instance frame is intended to have free() never do anything, but the
   destructor return it if it was allocated. additionally, it should use the default
   alignment rather than making it 64-byte aligned." (c): allocate is one compare and a
   load, the frame's trailer is the constant "nothing to free", 6.1 ns per frame (the
   rest is the coroutine itself); misuse is a documented hazard. The block is aligned
   naturally for its size, raised only by an explicit request: natural alignment grows
   with size, so the fast path compares sizes only.
9. **Alignment** (the owner, 2026-12-09: "the allocator should take an alignment value
   ... overloads for when the alignment and size is a constexpr value ... coroutines
   should align to a power of 2 up to a max of 64 bytes ... the default alignment of the
   allocator when alignment is not specified"). (a) A fixed 16 bytes, larger alignments
   by over-allocation in adapters; (b) `allocate(size, align)` and
   `deallocate(p, size, align)` in the concept, `align` defaulting to `natural`: the size
   rounded up to a power of two, clamped to 16..64, so a block under a cache line never
   crosses one and a larger one starts on one. Type-aware callers pass `alignof(T)` and
   get only the padding it needs. Compile-time `allocate<Size, Align>()` where both are
   constants. Coroutine frames, whose operator new is given only the size, use the
   natural alignment.
10. **Alignment in the pool**: (a) a separate set of buckets per alignment; (b) one set,
   each bucket's blocks aligned to the largest power of two dividing its size (capped at
   64), a request taking the first bucket large and aligned enough. (b) keeps 40 free
   lists and one inbox; above 256 bytes every class is 64-aligned, below it a 64-aligned
   request skips a class or two (65 to 128 bytes take the 128 bucket). Alignments above
   64 go to pages.
11. **Alignment in the page heap**: (a) align fresh runs and lose the skipped pages; (b)
   every tracked run aligned to its own size, the skipped pages cut into aligned runs
   and pushed on the smaller orders' stacks. (b) loses nothing and makes a run of order
   o serve any alignment up to 2^o pages.

## Decision
1a, 2b (with a constant tag, 1, for allocators whose free does nothing), 3a, 4b and the
hook, 5b, 6b, 7b, 8c, 9b, 10b, 11b. In `allocators`:
- **1.** `allocator`/`allocation_source` concepts with size and alignment (`natural` by
  default; at least 16 bytes always), compile-time `allocate<Size, Align>()` members and
  the free `allocate<Size, Align>(a)`, `create<T>`/`destroy`, `deallocate_is_noop`,
  `allocator_ref`, sync policies `concurrent` and `local` (one algorithm, no atomic
  instructions when local).
- **2.** `page_heap<Sync>`: lock-free tracked runs (power-of-two page counts, a Treiber stack
  per order with a version tag in the head and links in a side table) and untracked
  aligned pages (bump by compare-and-swap). `pages` (tracked) and `untracked_pages`
  singletons: hosted, aligned `::operator new` and delete (the hosted profile names no
  OS API, and the sanitizers see every page); freestanding, `system_page_heap()`, which
  the platform fills with `install_system_pages(region)` at start.
- **3.** `arena<Source, Sync>`: chunks from a source, a compare-and-swap bump that prepads an
  unaligned bump pointer exactly (the owner, 2026-12-09: "when bumping a pointer, the
  alignment code should be able to handle the base pointer not yet being aligned. it
  just adds prepadding. we shouldn't align everything to 64 just to avoid that."; a
  fetch-add that reserved the worst-case padding came first), compare-and-swap chunk
  installation with a spare slot, push-only chunk list freed by the destructor; options
  for chunk size, alignment and an owner tag. `span_arena` is the former `arena`.
- **4.** `buckets` (40 classes, 16 B to 32 KiB, constexpr `index`), `bucket_pool<Source>`
  (single owner), `default_pool` (the thread-safe singleton: per-CPU state, inbox,
  adoption), `cpu_arena` (the per-CPU arena as an allocator), compile-time
  `allocate<N>()`.
- **5.** `single_instance_pool<Source>` (and `single_instance_over<A>`, holding a stateful A by
  reference), `held_allocator<A>`, `std_allocator`, `memory_resource_adapter` (the only
  type erasure), `from_std`, `from_pmr`.
In `coro`: the tagged trailer, `operator new` overloads for `std::allocator_arg, A&` with
any allocator of the family, `frame_allocator_owner` classes whose
`coroutine_frame_allocator()` returns a stateful allocator by reference or a stateless
one by value, and the default pool as the default. `frame_resource`, `use_frames` and
`coroutine_frame_resource()` are removed; `fixed_frame_pool` and `frame_pool_set` are
allocators of the family. The libraries' coroutines (http server and client, dhcp, mdns,
ntp, async-io's stream helpers) take the allocator type as a template parameter. `vtr_frame_allocate` and `vtr_frame_deallocate` are retired:
platforms provide the page region and, for more than one CPU, `vtr_cpu_index()`.
`VTR_ALLOC_MAX_CPUS` (default 1) and `VTR_ALLOC_CPU_CHUNK_BYTES` (default 256 KiB) are
set per profile, the same in every translation unit of an image.

## Consequences
- Frames from the default pool cost one free-list pop and push on the owning CPU, no
  atomic instruction on that path; frames freed on another CPU cost one compare-and-swap.
  With `VTR_ALLOC_MAX_CPUS` 1 the system page heap is unsynchronized and a CPU's state
  has no inbox, so the image has no atomic instruction from the allocators. A build with
  more (the UEFI toolchains: 16 and 8) carries the remote-free path and the concurrent
  page heap in every image, those that start no core included: the count is per build,
  since compiled libraries include the pool. A single-core x86 image comes from the
  `kvm-x86_64-1core` preset (`VTR_MAX_CORES=1`; review CA-4, the owner's choice).
- Natural alignment costs memory between 64 and 128 bytes and in a few classes below 256
  (a 65-byte frame takes 128); a frame allocator must align its blocks naturally (the
  fixed pools align each block naturally for their block size).
- A composition that gives a library a non-default frame allocator names its type in the
  library's template arguments (the web app's mDNS responder takes `frame_pools`).
- Memory a CPU's pool took is kept by that pool for reuse (never returned to pages);
  a hosted thread's state outlives the thread and is reused by the next one.
- Tracked page runs are never split or merged: a workload that frees many runs of one
  order and then asks for another order grows the heap. Untracked pages are never freed.
- The arena's install race can retire a chunk with its tail unused (counted).
- `core-cache` overlaps the default pool's remote-free path. Neither replaces the other
  (decided by Claude under the owner's delegation, 2026-12-10). The default pool is the
  default: unbounded, no flush, a CPU identity from the platform hook. `core-cache` is
  for a composition that must bound each core's memory or place it on a NUMA node's
  memory (decision 0029). It carves a caller-given region into per-core spans, takes
  the core as an explicit handle, and pays for that with bounded rings and an explicit
  `flush`/`collect` at the idle point. It stays a separate library with no users in the
  tree until a composition needs a bounded or per-node heap; its README says when to
  choose it. (Withdrawn on 2026-12-24: the second amendment below.)
- Revisit if a measured workload needs page coalescing, pool memory returned to pages, or
  bounded per-CPU memory.

## Evidence
- `libraries/core/allocators/tests/allocators_family_test.cpp` and
  `libraries/core/coro/tests/coro_test.cpp` (linux-gcc, linux-clang, linux-asan,
  linux-tsan); benchmarks and the freestanding images in the branch log.

## Amendment (auto-accepted, 2026-12-23): no frames from `alloc::arena`
An object named for a frame that is no `alloc::allocator` was ignored, and the frame came
from the default pool. It is now a compile error that names what the object lacks. That
made a question of `alloc::arena` (decision 0114), which has no `deallocate`, while
`coro`'s header still named "an arena" as usable: this record meant its own
`arena<Source>`, which 0114 folded into `default_pool`.

- **Decided:** frames do not come from `alloc::arena`, and the header's text was wrong. An
  arena frees nothing before all of it, so a request that awaits a hundred children keeps
  a hundred frames to its end, where the pool gives every child the same block. A frame
  destroyed after the arena's release reads its trailer in memory that is no longer its
  own. The arena is no faster either: a frame from the default pool costs about as much as
  one from a bump. `web` makes one frame a request in the request's arena, with a promise
  of its own (`handler_task`), and is not changed by this.
- **The alternative:** an arena that meets the concept, with a `deallocate` that does
  nothing and says so (`deallocate_is_noop`, the trailer's constant 1), and natural
  alignment, which it refuses today. It is a few lines, and right for a coroutine that
  makes a known, small number of frames. Revisit when a program shows such a need that
  `single_instance_pool` does not meet.

## Amendment (auto-accepted, 2026-12-24): `core-cache` is removed
The Consequences kept `core-cache` as a library with no users until a composition needs a
bounded or per-node heap. None has. Writing its usage guide showed what it is worth beside
`default_pool`: a block that one thread takes and another frees cost 33 to 37 ns with it
and 39 to 44 ns with the pool, on a loaded machine
(`research/core-cache/results-2026-12-24.txt`), and its user has to call `flush` and
`collect` and to end them in the right order.

- **Decided:** the library is removed, with its tests, benchmark, examples and guide.
  `default_pool` is what a program with several cores takes, and `gheap` for sizes and
  lifetimes of every kind. Two remote-free protocols are left to keep correct.
- **Given up:** a fixed part of the memory for each core, so that one core cannot take
  what another needs, and a place for each part that the program chooses (a NUMA node's
  memory: items 11 and 12 of [0029](0029-multicore-execution.md) as a library of their
  own).
- **The alternative:** keep it, unused, and make its interface one that a program would
  want. Git has the library as it was: its last commit on main is 4cfa97f17. Revisit when a
  composition needs one of the two things given up.
