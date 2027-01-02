# Changelog: allocators

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- Changed (decision 0295): without memory the program ends, with a line that names the
  source and the bytes, where allocators returned `nullptr`, containers on `std_allocator`
  threw `std::bad_alloc`, and callers looked at each block. Only an allocator with a limit
  can refuse: it has `can_refuse`, and a container over it throws `out_of_space`. An
  allocator of your own that returned `nullptr` calls `vtr::out_of_memory`, or says
  `can_refuse`. An alignment that is no power of two panics.
- New: `vtr/allocators/new_or_crash.hpp`, `new` for a hosted program that ends when memory
  is out.
- New: `try_allocate` of `free_list_heap` and `first_of`, for who has another heap to ask.
- Removed: `testing/refuse_nth.hpp`, `testing/refused_frames.hpp` and
  `testing/refusing_pages.hpp`, with `vtr_test`'s `REFUSES_NTH`: the default pool and the
  system's pages can't refuse.
- Removed: `pool_stats::failures`, `chunk_heap_stats::refusals`, and `allow()` and
  `refused()` of `testing::counting`. `default_pool::prepare_cpu` returns nothing.
- Known hazards (README): "What a stranger can make large ends the program" and "A
  container over a limit may throw `out_of_space`", which takes the place of the one about
  `std::bad_alloc`.
- Changed: in a hosted program free page runs of 16 KiB and more give their memory back to
  the system when more than 64 of a size are free (fewer above 64 KiB), also while other
  runs hold their chunk. An image has no code for it. A program with a page source of its
  own defines a third function, `cool_system_pages`, which may do nothing. Runs that lost
  their memory and are taken again may stay from then on (at most 64 MiB of a size) until
  a while of other frees shows that no such wave comes.
- Changed: freeing the last run of a chunk walks the free runs only when a chunk goes
  back, not when it is or becomes the spare: 0.01 us beside 10,000 free runs of 64 KiB,
  where it was 194 us.
Usage guide unchanged: nothing that a program calls has changed, and none sets how long
runs stay warm.

- New: AddressSanitizer reports a use of a block that went back to `default_pool`, a
  coroutine's frame above all, and a block freed twice. The pool takes its memory in large
  chunks, so it saw neither. Images are the same to the byte.
- Changed (decision 0256): `std_allocator` and `memory_resource_adapter` throw
  `std::bad_alloc` when there is no memory, where they ended the program.
- Known hazard (README): "A container on `std_allocator` may throw `std::bad_alloc`"
- New: `first_of<First, Second>` and `global<object>` (`first_of.hpp`), `limited<>`
  (`limited.hpp`), which refuses past a number of bytes, and for tests
  `testing::counting<>`. `allocator_ref` says what it `owns` when its allocator does.
- Changed: `free_list_heap` is an allocator of the family. It aligns to any power of two,
  where it refused more than 16, takes `natural`, and says what it `owns`.
- Fixed: `free_list_heap` answered a size near `SIZE_MAX` with a block of 16 bytes.
- Fixed: on Windows a container on `std_allocator` was a pointer larger than on
  `std::allocator`.
- The guide starts with a shorter program and has a new part, a limit for strangers.

- `testing/free_blocks.hpp`: `take_free_blocks()`, which was copied in five examples, tells
  how much of the default pool an operation used.
  Usage guide unchanged: the header is for tests and measuring programs.
- `testing/refusing_pages.hpp`: a system page source that a test can close, on every system.
  Usage guide unchanged: the header is for tests.
- `testing/refuse_nth.hpp`: the default pool refuses exactly the n-th request, for a test
  that gives each frame of an operation its turn. `pool.hpp` asks it only in a program that
  `vtr_test(... REFUSES_NTH)` builds; any other program is unchanged.
  Usage guide unchanged: the header is for tests.
- `testing/refused_frames.hpp`: a default pool that a test can empty, for tests of what a
  refused coroutine frame does. `usb`'s, `sd`'s and `lan95xx`'s use it.
  Usage guide unchanged: the header is for tests.
- `vtr::allocators` links the system's page source in a hosted build, as the archive
  `vtr::system-pages`, which is also in its installed package (decision 0113 item 5). A
  program outside this repository linked `vtr_allocators_hosted_pages` by hand, or did not
  link. The property `VTR_OWN_SYSTEM_PAGES` leaves it out for a program that has its own.
  Known hazard, now in the README; it was so before:
  "A shared library can have a page heap of its own."
- `default_pool` gives a burst's memory back in time that grows with the burst, not with
  its square (decision 0235). It took a chunk's blocks off the free lists by walking them,
  so blocks freed in a scattered order cost 21 s for a map of 1,600,000 nodes. Now the
  frees of a burst sort free blocks by chunk as they go, a bounded number at a time, and a
  chunk leaves with its blocks. `default_pool::chunks()` gains `steps`, the free blocks
  looked at to give chunks back, and `default_pool::max_free_steps` bounds what one free
  adds. A CPU whose blocks are all back may hold up to 7 chunks, not 2, after a burst of
  small blocks. A chunk's header grows from 64 to 1040 bytes. The hazard "Giving a pool
  chunk back walks the CPU's free lists" is now
  "A burst's give-back is paid by the frees of the burst".
- Fix: `from_pmr` and `from_std` return `nullptr` when the resource or allocator under
  them throws. Their `allocate` is `noexcept`, so running out ended the program.
- A usage guide (`USAGE.md`) and five examples whose output is tested:
  `allocators_example` (sounds in fast memory while there is room),
  `allocators_playlist`, `allocators_jobs`, `allocators_speed` and
  `allocators_playlist_test`. The old `allocators_example` only exercised what the tests
  cover.
- `paging.hpp` (decision 0205 item 11): the `paging_provider` concept (`page_sizes`,
  `allocate_huge`, `decommit`), `page_size_set`, and `mapped_provider`, which makes a no-OS
  provider one; `paging_contract` in the provider contract suite. Additions only:
  `memory_provider` and the existing providers are unchanged.
- `may_take_pages<P>`: false for a paging provider whose `takes_pages` is, as
  `mapped_provider`'s, so that a heap over it leaves out what only decommitted pages need.
  Usage guide unchanged: only who writes a provider for a heap meets it.
- Known hazards (README): A huge run goes back whole; `mapped_provider` believes its `Map`.
- `default_pool`'s allocate is a leaf that saves no registers when the CPU's state exists
  and the bucket's free list holds a block (attaching a thread or borrowing a state is out
  of line); a block carved goes straight to the chunk carver's rounded allocate, whose
  bump in the current chunk is inline and the rest out of line. 256-byte allocate and
  free 40.7 to 34.7 instructions, a remote free merged and reused 113.2 to 82.6, the local
  carver 57.4 to 29.4 (`allocators_bench`, linux-clang).
- `default_pool` gives its per-CPU chunks back (decision 0113): its chunks are tracked
  pages, each chunk's header counts its blocks out (the current chunk one more), and an
  empty chunk is kept as the CPU's one spare or, when the spare is empty too, taken off
  the free lists and given back. `default_pool::chunks()` (`chunk_counts`: held, given
  back) reads them. The chunk carver's `chunks()` is now the chunks held. The hazard
  "Pool memory is never returned to pages" is now
  "A pool chunk goes back only when every block in it is back"; new hazard:
  "Giving a pool chunk back walks the CPU's free lists". `default_pool::prepare_cpu`
  counts its probe block like any other.
- `chunk_page_heap::gauge()` and `page_gauge` (`chunk_heap.hpp`), and
  `system_pages_gauge()` (`pages.hpp`, where the system heap is chunked): the chunks'
  pages taken, held by callers and free, read on demand by a walk of the free stacks, so
  nothing is counted on allocate or free.
- Breaking (decision 0114 item 9.6): the arena handles are removed, with their tests
  (`allocators_arena_test`, `allocators_make_refused_0` to `_2`) and mutations:
  `arena.hpp` (`span_arena`, `arena_operations`), `arena_ref.hpp` (`arena_allocator`,
  `arena_mark`, `arena_ref`) and `testing/arenas.hpp` (`failing_arena`). Their users take
  `alloc::arena` (`vtr::arena`), the one per-request arena; a test's caller-sized arena
  is an `alloc::arena` over a room, its failures `alloc::testing::test_memory`. The
  example no longer shows an arena. Code that included `arena.hpp` for the family's
  other headers includes `allocator.hpp` or `provider.hpp`. The hazard "A concurrent
  arena's install race can retire a chunk" is now "A concurrent chunk carver's install
  race can retire a chunk".
- Breaking (decision 0114 item 9.3): `arena_handle` is removed: `web::arena` is
  `alloc::arena` itself, its one user. `arena_ref`, `arena_mark` and
  `testing::failing_arena` stay until the parser and clients take `alloc::arena&`.
- Breaking (decision 0114 item 9.2): `arena_source`, `owned_arena`, `block_arenas<A>` and
  `testing::test_arenas` are removed: the servers' requests are over `alloc::arena` and
  an `arena_memory` (`vtr::arena`), and tests use `alloc::testing::test_memory`.
  `arena_ref`, `arena_handle`, `arena_mark` and `testing::failing_arena` stay.
- Breaking (decision 0114): `cpu_arena` is renamed `cpu_bump`, so that "arena" names only
  `alloc::arena`. The hazard "`cpu_arena` never frees" is now "`cpu_bump` never frees".
- Breaking (decision 0114 item 9.6): the family's chunk bump `arena<Source, Sync>` and
  `arena_options` are no longer public. They are the default pool's detail,
  `pool_detail::chunk_carver<Source, Sync>` and `chunk_carver_options` in
  `detail/chunk_carver.hpp`, so that `alloc::arena` names the one per-request arena
  (`vtr::arena`). Behaviour is unchanged; the example no longer shows a request-scoped
  chunk arena.
- The system page heap grows by chunks and gives wholly free ones back with one spare
  (decision 0113 items 3 to 5): `chunk_page_heap<Sync, Source, ChunkBytes>`
  (`chunk_heap.hpp`), `chunk_source`, `provider_chunks<P>`, `chunk_heap_stats`. Where
  `VTR_ALLOC_PAGE_CHUNK_BYTES` (a new configuration macro, 2 MiB by default, part of the
  configuration's namespace and symbol) is above 0, `system_page_heap()` is one, over the
  system page source the build defines (`take_system_chunks`, `give_system_chunks`,
  declared in `pages.hpp`). Hosted, `pages` and `untracked_pages` take it too, over
  `allocators-hosted`'s mmap, but under AddressSanitizer or ThreadSanitizer while
  `VTR_ALLOC_SANITIZERS_TAKE_NEW` is 1, where they stay `::operator new`. Breaking:
  `install_system_pages` exists only where the chunk is 0; `page_bytes` and
  `page_order()` move to `allocator.hpp`. `pages_provider`: the tracked pages as a
  memory provider. `local::atomic` gains `fetch_sub`.
- Chunk providers that free what they give (decision 0113 item 2): `span_provider` hands
  out whole chunks (a new constructor argument, the page by default; `chunk_size()`),
  trims its span to chunk boundaries, and takes back any allocation in any order through
  a free list threaded through the freed chunks; a single chunk comes from that list
  first, a run from the bump, and a run may go back chunk by chunk. `region_provider<N>`
  passes the chunk size to its regions. The span constructor is no longer `constexpr`.
  `provider_contract` frees out of order and returns a run chunk by chunk, and checks a
  provider's `used()` where it has one.
- Breaking (decision 0096 item 15): `memory_provider` requires `deallocate` to be
  `noexcept`, and its comment gives the provider's errors (moved from async-io's
  `timer.hpp`): nothing throws; `out_of_memory` is exhaustion, a value. The provider
  contract's header comment says what its constraint checks.
- Typed arena allocation and rewinding (decision 0100): `arena_operations` gives every
  arena handle `make<T>`, `make_array<T>` and `copy(string_view)`, for trivially
  destructible types only; `arena_ref` and `owned_arena` mark and rewind (`arena_mark`),
  an arena that cannot rewind answering false; `arena_handle`, an arena that is neither
  copied nor moved, for code that binds it by reference. The lending types move to
  `arena_ref.hpp`, which `arena.hpp` includes.
- `vtr/allocators/testing/arenas.hpp`: `failing_arena` and `test_arenas`, the arenas
  `http`'s and `http2`'s tests wrote each for themselves.
- Arenas lent per request (`arena.hpp`): the `arena_allocator` concept, `arena_ref`
  (any arena by reference, type-erased; a default one allocates nothing), the
  `arena_source` concept (acquire, release), `owned_arena` (a lent arena given back when
  destroyed or released) and `block_arenas<A>` (a source of span arenas, a block of
  allocator `A` each).
- The allocator family (decision 0040): the `allocator` concept with sized and
  aligned deallocation (`natural` alignment by default: a power of two from 16 to 64)
  and compile-time `allocate<Size, Align>()`, `create`/`destroy`; `page_heap`, `pages`
  and `untracked_pages`; the lock-free `arena`; the bucketed `bucket_pool` and
  `default_pool` (per CPU, or per thread hosted, with a lock-free inbox for remote
  frees); `single_instance_pool` (allocate one compare and a load, deallocate a no-op,
  the block aligned naturally for its size, returned by the destructor; one live
  allocation at a time); the standard
  and pmr adapters; `held_allocator`, `single_instance_over`.
- The span bump arena is renamed `span_arena` (breaking).
- Sizes and alignments above `max_request` (SIZE_MAX / 4) fail at every allocator; a
  size near SIZE_MAX no longer rounds to a zero-byte block in `pages` (review CA-1).
- `from_std<std::allocator<T>>` asks for the exact size and alignment (CA-9).
- Known hazards (README):
  - Single-owner types are not thread-safe.
  - The default pool is not interrupt-safe.
  - Pool memory is never returned to pages.
  - A provider's multi-chunk run goes back as single chunks.
  - Page runs are never split or merged.
  - A pop racing a give-back.
  - `platform::memory()` and the system page heap share the platform's provider.
  - A concurrent chunk carver's install race can retire a chunk.
  - A single-instance pool held while its block is live.
  - `cpu_arena` never frees.
  - Natural alignment pads.

## 0.4.0 (2026-12-09, milestone M2)

- Preview: meets the [M2 definition](../../../plan/milestones.md#m2-definition); the M1c definition still holds. Moved to `libraries/core/` (decision 0024).
- Known hazards (README): the free-list heap fragments; single core.

## 0.3.0 (2026-12-08, milestone M1c)

- Preview: meets the [M1c definition](../../../plan/milestones.md#m1c-definition) (M1, hardened).

- Benchmark of `free_list_heap` at its worst (512 free blocks to walk): 4935 ns against 7 ns with few; the README says why it stays off request paths.

- `region_provider<N>`: regions from up to N separate spans, first fit in the order added (the native platform's memory map). `span_provider` gains a constexpr default constructor (empty) and `contains`.

## 0.2.0 (2026-12-07, milestone M1b)

- Preview: meets the M1b release criteria ([milestones](../../../plan/milestones.md#m1b-definition)): standalone build, tests on GCC, Clang and ASan, example, benchmark, README, footprint gate.

## 0.1.0 (2026-12-06, milestone M1)

- First version, on the M1 path.
