# coro-alloc: allocator family and coroutine frame allocation

- Status: merged (dad1be4)
- Started: 2026-12-09, from 54e0380
- Worktree: ~/.worktrees/vtr/coro-alloc

## Request
2026-12-09, by `/goal`: "Execute `~/Documents/Research To Follow Up On/Coroutine
Allocator.md` to completion." The document ("Task Pools") asks, as an ad-hoc session in
a git-cow worktree with regular commits, for:
- an allocator concept, `void* allocate(size_t)` and `void deallocate(void*, size_t)`,
  the size given to deallocate being the size given to allocate;
- a page-granularity allocator ("`VirtualAlloc` equivalent"), a thread-safe singleton
  and the system's first-level allocator, in two versions: one tracks allocations, so
  deallocate returns memory to the system; one does not track them and cannot
  deallocate, used only by the per-thread allocators;
- an arena: large chunks handed out by a bump pointer, deallocate a no-op, the
  destructor returning every chunk; thread-safe; not a singleton (a request-level arena
  for locality), but with a per-CPU static instance;
- a bucketed pool: buckets of several sizes, a free list each, an overload computing the
  bucket at compile time when the size is a constant (for coroutine frames); a
  thread-safe singleton with a per-CPU static instance that takes its memory from the
  per-CPU arena;
- a single-instance pool: the first allocation takes memory from a source allocator
  (an arena, singleton or not, or a bucketed pool), every later one returns the same
  pointer; deallocate is a no-op; the destructor returns the memory. One per coroutine
  called repeatedly in a loop;
- the task library supporting arenas (singleton or not), the bucketed pool (the default
  when a coroutine is called with no allocator) and single-instance pools;
- adapters for the old standard allocators and for `pmr`;
- lock-free algorithms; on bare metal with one thread per CPU, a CPU-local unsynchronized
  structure plus a lock-free buffer other CPUs post to, emptied in one operation by its
  owner and merged into the local structure;
- every coroutine in the libraries updated to support this, allocators plumbed through
  nested coroutine calls, and single-instance pools used where appropriate.

Added by the owner during the session (2026-12-09):
- "the allocator should take an alignment value. the coroutines won't be able to call
  it, but everything that is type-aware will. there should be overloads for when the
  alignment and size is a constexpr value which automatically does any arithmetic for
  alignment at compile-time."
- "for coroutines, they should align to a power of 2 up to a max of 64 bytes. maybe this
  can be the default alignment of the allocator when alignment is not specified."
- "i would not expect a type-erased allocator to be used except through a PMR adapter.
  coroutines need to take their allocator as a template argument."
- "a frame from the single-instance pool should cost reading a pointer to allocate -- it
  should cost basically nothing, and the free literally does nothing. there's no way a
  thread-safe default allocator is faster than it."
- "the single-instance frame is intended to have free() never do anything, but the
  destructor return it if it was allocated. additionally, it should use the default
  alignment rather than making it 64-byte aligned."

## Scope
In: the allocator family in `allocators` (portable, header-only, freestanding), the frame
allocation of `coro`, the freestanding platforms' page and CPU-index hooks, and the
coroutines of the libraries, examples and platforms.

Roadmap overlap:
- Phase 7's heap topology (decision 0029) and the `core-cache` library: the default pool's
  per-CPU state with a remote-free inbox is a second answer to "per-core caches with
  remote frees". `core-cache` is left as it is; the owner decides at merge whether one
  replaces the other (noted, not changed).
- Decision 0013 (frame policy) and 0014 (allocation API): extended by decision 0040.

## Work items
- [x] Decision 0040: the allocator family, the frame trailer encoding, the default pool,
      the platform hooks, alignment.
- [ ] `allocators`: `allocator` concept, page allocators (tracked, untracked) and the
      portable lock-free `page_heap`, `arena`, size classes and `bucket_pool`,
      `default_pool` (per-CPU, remote-free inbox), `single_instance_pool`, standard and
      `pmr` adapters; tests (threads, TSan, ASan), benchmark, example, README.
      partial: code, tests (linux-gcc, linux-clang, linux-asan, linux-tsan), benchmark
      numbers, example and README done; the review's findings below are open.
- [x] Alignment (the owner's addition): `allocate(size, align)`/`deallocate(p, size,
      align)` throughout, `natural` by default (power of two, 16 to 64), compile-time
      `allocate<Size, Align>()`, `create<T>`/`destroy`; aligned buckets; page runs
      aligned to their size with skipped pages recycled; frames aligned naturally.
- [x] `coro`: frames from any allocator (`std::allocator_arg, A&`), the default pool as
      the default, trailer encoding; tests.
- [x] Allocators by type, never erased (the owner's correction): `frame_resource`,
      `use_frames`/`frame_allocator` and `coroutine_frame_resource()` removed; coroutines
      take `std::allocator_arg, A&` with A a template argument; classes with member
      coroutines take `Frames` as a template parameter (default pool by default) and keep
      it in `alloc::held_allocator` (empty when stateless); `single_instance_over<A>`;
      `fixed_frame_pool` and `frame_pool_set` are family allocators. Converted: http
      server (`connection`, `serve`, `serve_connection`) and client, dhcp, mdns, ntp
      client and server, async-io's stream helpers, the web app (its frame pools passed
      to `serve`, `serve_bulk` and the responder's type), tests, benchmark and example.
- [x] Freestanding platforms (uefi-common, mps2-an505): page region and CPU index for
      the default pool, replacing `vtr_frame_allocate`; QEMU tests on x86-64, AArch64
      and Cortex-M (the frames demo now exhausts the 64 KiB page region).
- [x] Every coroutine in the libraries: allocators plumbed through nested calls,
      single-instance pools for calls repeated in loops. Each library's `Frames`
      allocator (above) reaches its member coroutines through
      `coroutine_frame_allocator()`. Loops given one block:
      http `connection::run` (each request), dhcp `run` (each state), mdns `run` (each
      received message), ntp `client::run` (each poll; `query` gains an allocator
      overload). untested: no test fails without the reuse itself (the behaviour is
      `single_instance_pool`'s, tested in `coro`).
- [x] Gates (`tools/check.py gate`) for `allocators` and `coro`, `tools/ci.sh all`,
      adversarial review: the review is done (`plan/reviews/2026-12-09-coro-alloc.md`,
      its open findings carried into phase 9); the gates passed before the by-type
      change; `ci.sh all` passed on the branch rebased onto main (2026-12-10; format
      fixed and its stage and those after it rerun).
- Review findings (`plan/reviews/2026-12-09-coro-alloc.md`), open unless marked:
  - [ ] CA-1: a size near SIZE_MAX wraps in `pages::round` and `untracked_pages`.
  - [x] CA-2: a const stateful allocator mutated through `const_cast`: the erased
        `frame_allocator` it was in is removed; a const stateful allocator passed to a
        coroutine no longer compiles (its `allocate` is not const).
  - [ ] CA-3: mismatched `VTR_ALLOC_*` macros between translation units link silently.
  - [ ] CA-4: single-core UEFI and Cortex-M images carry the multi-core path and atomics.
  - [ ] CA-5: a secondary core out of pages panics instead of not being started.
  - [ ] CA-6: the default pool is not interrupt-safe; not in the hazards.
  - [ ] CA-7: an abandoned hosted state keeps what is freed to it until adopted.
  - [ ] CA-8: tests that pass anyway (page-heap ABA tag; default-pool frame alignment
        under 256 bytes; HTTP per-request reuse).
  - [ ] CA-9: `from_std` over-allocates natural-alignment requests over 16 bytes.
  - [ ] CA-10: frames on UEFI compute the bucket at run time.
  - [ ] CA-11 to CA-14: documentation (no-atomics claims, platform frame counters,
        adapters "by reference", decision 0018's retired hooks).

## Decisions
- 0040 (proposed, decided on the branch under the owner's delegation for ad-hoc
  sessions).

## Changes to shared rules
None yet.

## Open questions
None.

## Log
- 2026-12-09: branch started; surveyed `coro` (frame trailer, `frame_resource`,
  `use_frames`, owners), `allocators`, `core-cache`, the platforms' frame hooks.
- 2026-12-09: the family and frames from it (e4cf773).
- 2026-12-09: platforms on the default pool: x86-64 and AArch64 UEFI give their memory
  map to the system page heap, mps2-an505 a 64 KiB region; `vtr_cpu_index()` from
  `this_core()`. `build-test` passed for kvm-x86_64 and qemu-aarch64.
- 2026-12-09: alignment, as the owner asked. Mutants killed: the page heap's recycling,
  the concurrent arena's padding, the single-instance pool's alignment check, the fixed
  frame pool's 64-byte blocks; the natural alignment and the bucket alignment are
  guarded at compile time (their mutants fail `static_assert`s). Library config fields
  `frames` are `vtr::frame_allocator` (http, dhcp, mdns, ntp). HTTP `connection::run`
  takes every request's `one_request` frame from one single-instance pool per connection
  (http_test, m1_sim and m1_sim_exhaustion pass; untested: no test fails without the
  reuse itself). `build-test` passed on linux-gcc, kvm-x86_64, qemu-aarch64 and
  qemu-cortex-m; the Cortex-M footprint gate now forbids `free_list_heap` and requires
  the pool (its `vtr::allocators::` pattern matched nothing).
- 2026-12-09: DHCP, mDNS and NTP loops on single-instance pools; release notes name the
  new hazards; first benchmark numbers (default pool 5.0 ns alloc+free, frames 9.2 ns
  from the default pool). Adversarial review in a fresh session: 14 findings, report
  committed (855ea5b).
- 2026-12-09: the owner: allocators by type, never erased except behind pmr. The erased
  handle and `frame_resource` are removed; every library with coroutines takes its
  frame allocator as a template parameter (decision 0040 alternative 3 now (a)).
  `build-test` passed on linux-gcc, linux-clang, kvm-x86_64 and qemu-cortex-m. On
  qemu-aarch64 `a64_dma_qemu` (no coroutines, no allocation; the platform entry fills
  the page heap) timed out once at 175 s with three presets building; not reproduced in
  25 runs after it (6 s each, 20 of them four at a time). Open: watch for it again.
- 2026-12-09: the owner: a single-instance frame must cost a pointer read, its free
  nothing. The pool's free is now a no-op (`deallocate_is_noop`), allocate one compare
  and a load, the block taken 64-aligned; the in-use fallback is gone (decision 0040 8c:
  one live allocation at a time, checked only under `VTR_DEBUG_CHECKS`,
  `single_instance_checks_test`). Frames from an allocator whose free does nothing get
  trailer tag 1 and no call. coro_bench: single-instance frame 11.0 -> 6.1 ns (default
  pool 9.3); the pool alone 1.0 -> 0.5 ns.
- 2026-12-09: the owner: the free never does anything (no debug-build tracking either),
  the destructor returns the block, and the block takes the default (natural) alignment,
  not 64. The `VTR_DEBUG_CHECKS` tracking and `single_instance_checks_test` are removed;
  the block is aligned naturally for its size (raised only by an explicit request), which
  keeps the fast path a size compare.
- 2026-12-09: the owner: a bump pointer prepads an unaligned base; nothing is aligned to
  64 to avoid it. The concurrent arena claims its offset by compare-and-swap with the
  exact padding (it reserved the worst case before); `fixed_frame_pool` blocks are
  aligned naturally for their size (no multiple-of-64 rule). Asked whether the
  single-instance pool could keep only its pointer: its destructor needs the size and
  alignment to return the block, and the owner agreed it keeps them.
- 2026-12-10: merged as dad1be4 (tools/adhoc.py close).
