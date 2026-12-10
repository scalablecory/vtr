# coro-alloc: allocator family and coroutine frame allocation

- Status: active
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
      partial: code, tests and README done; benchmark numbers, example, TSan/ASan runs
      open.
- [x] Alignment (the owner's addition): `allocate(size, align)`/`deallocate(p, size,
      align)` throughout, `natural` by default (power of two, 16 to 64), compile-time
      `allocate<Size, Align>()`, `create<T>`/`destroy`; aligned buckets; page runs
      aligned to their size with skipped pages recycled; frames aligned naturally.
- [x] `coro`: frames from any allocator (`std::allocator_arg, A&`, or the type-erased
      `vtr::use_frames`), the default pool as the default, trailer encoding; tests.
- [x] Freestanding platforms (uefi-common, mps2-an505): page region and CPU index for
      the default pool, replacing `vtr_frame_allocate`; QEMU tests on x86-64, AArch64
      and Cortex-M (the frames demo now exhausts the 64 KiB page region).
- [x] Every coroutine in the libraries: allocators plumbed through nested calls,
      single-instance pools for calls repeated in loops. Config `frames` fields take any
      allocator (http server and client, dhcp, mdns, ntp client and server); member
      coroutines inherit it through `coroutine_frame_resource()`. Loops given one block:
      http `connection::run` (each request), dhcp `run` (each state), mdns `run` (each
      received message), ntp `client::run` (each poll; `query` gains an allocator
      overload). untested: no test fails without the reuse itself (the behaviour is
      `single_instance_pool`'s, tested in `coro`).
- [ ] Gates (`tools/check.py gate`) for `allocators` and `coro`, `tools/ci.sh all`,
      adversarial review.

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
