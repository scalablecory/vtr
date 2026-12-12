# coro

Status: preview (0.4.0).

The coroutine task type shared by every library that exposes coroutine APIs, with no
scheduler (decision 0013). Who resumes a suspended task is decided by what it awaits, so
the type works with the project's executor, another one, or none. Frames come from an
allocator the caller chooses, never a general-purpose heap by surprise.

- `task<T>`: lazy, move-only, one pointer in size, with symmetric transfer;
- frame allocation from any allocator of the `allocators` family, passed by type;
- fixed frame pools and size-class sets for bounded storage;
- `when_all` and detached starts, without a scheduler.

Untrusted input: none
Footprint gate: `coro_footprint`

## Files

- `include/vtr/coro/task.hpp`: `task<T>`, its promise and the final awaiter.
- `include/vtr/coro/frame.hpp`: the frame allocation policy: `frame_allocator_source`,
  `frame_allocator_owner`, `default_frames`, `fixed_frame_pool`, `frame_pool_set`, the
  frame trailer.
- `include/vtr/coro/when_all.hpp`: `when_all`, separate so code that does not use it
  carries none of it.
- `include/vtr/coro/detached.hpp`: `start_detached`, `make_detached`, `detached_hook`.

## API

- `vtr::task<T>`: lazy, move-only, one pointer in size. Awaiting it transfers control
  symmetrically; completion resumes the awaiter. Destroying an unstarted or completed task
  frees its frame.
- Frame allocation (decisions 0013, 0040; `vtr/coro/frame.hpp`). A frame comes from:
  `std::allocator_arg, a` as the first coroutine parameters, `a` any allocator of the
  `allocators` family (an arena, the default pool, a single-instance pool, pages, a fixed
  frame pool, an adapter), its type a template argument
  (`template <class A> task<int> f(std::allocator_arg_t, A& a, ...)`); else the object's
  `coroutine_frame_allocator()`, for a member coroutine (below); else
  `alloc::default_pool`, the per-CPU bucketed pool. Allocators are passed by type, never
  erased: a coroutine passes its own `a` on to its children, or a single-instance pool
  over it (`alloc::single_instance_over<A>`) to a child called in a loop (one live
  frame at a time: the child is awaited before the next call). The family's
  only type erasure is the pmr adapter. Each frame carries a one-word trailer: 0 for the
  default pool, 1 for an allocator whose free does nothing (arenas, a single-instance
  pool: no call at all), else a pointer to a per-type constant holding the deallocate
  function (two words for an allocator whose deallocate needs its object). Frames are aligned naturally: their size rounded up
  to a power of two, 16 to 64 bytes. Allocation failure panics.
- `vtr::frame_allocator_source<A>`: the concept a frame's allocator meets (an allocator
  of the family). `vtr::default_frames`: the default pool as an lvalue, for an overload
  that passes "the default" to a function taking `A&`.
- `vtr::fixed_frame_pool<Size, Count>`: fixed frame storage, an allocator of the family
  (blocks aligned naturally for Size, spaced Size rounded up to that); a request that
  does not fit, or is aligned beyond its blocks, gets nullptr.
- `vtr::frame_allocator_owner`: a class with `coroutine_frame_allocator()` gets its member
  coroutines' frames from it with no allocator argument on each (the object is the first
  argument of the promise's `operator new`). It returns a stateful allocator by
  reference, a stateless one by value; a class keeps its allocator in a
  `[[no_unique_address]] alloc::held_allocator<A>`, a pointer or nothing. The libraries
  with coroutines (http server and client, dhcp, mdns, ntp) take the allocator type as a
  template parameter, the default pool by default, and the object as a constructor (or
  `serve`) argument.
- `vtr::frame_pool_set<Pools...>`: fixed_frame_pools in increasing block size, an
  allocator of the family; a frame takes a block from the first class it fits that has
  one free (O(classes)), and what fits none goes to the default pool, counted
  (`fallbacks()`, `allocations()`, `largest()`). Frame sizes are the compiler's: Clang at -O2 elides callee frames into the
  caller's (HALO), so a chain of awaited coroutines can be one large frame where GCC makes
  several small ones; size classes and counts for both.
- `vtr::start_detached`, `vtr::make_detached`: start a task with no parent (used by
  executors and tests).

## Ownership and lifetime
A task owns its frame until awaited to completion or destroyed. Destroying a task that is
suspended inside an I/O operation abandons that operation; the operation keeps its buffer
until terminal completion (see `async-io`). Coroutine lambdas with captures are not used.

## Cancellation
Not built into the task: cancellation is passed explicitly as a `vtr::io::cancel_token` to
the operations that support it.

## Pay-for-use
Header-only. Its own code has no global state and no atomics; the default pool it takes
frames from has per-CPU state (`allocators`). Example: `examples/coro_example.cpp`.

## Not supported

- Generators and async generators (no `co_yield`).
- Cancellation built into tasks (passed explicitly, above).
- Exceptions in coroutines (freestanding profiles build without them; an unhandled
  exception path is a panic).

## Limits and frames
- Fixed limits: a `fixed_frame_pool<Size, Count>` holds Count blocks of Size bytes; a
  `frame_pool_set` tries its classes in order and sends a frame that fits none, or finds
  them all full, to the default pool, counted in `fallbacks()`. Each frame carries a trailer
  of one word (two for a stateful allocator that frees).
- Allocation: frames only, from the allocator given, else the default pool (hosted and
  freestanding alike; freestanding, its pages are the region the platform installs).
- Frames: a task is one frame; `when_all` adds one wrapper frame per child.

## Known hazards
- **Frame sizes depend on the compiler.** Clang at -O2 merges callee frames into their
  caller (HALO), giving fewer and larger frames than GCC: a size class measured with one
  compiler can be too small with the other. Size classes from `largest()` under the
  compiler that ships, and check `fallbacks()` is 0 (the M1 twin does).
- **Fallback hides exhaustion.** A set's fallback is the default pool, which panics only
  when the pages run out. Watch `fallbacks()`: a composition
  sized right sees none.
- **A stateful allocator must outlive its frames**: the frame's trailer holds its
  address, as does a class that keeps it (`held_allocator`).

## Verification

- `tests/coro_test.cpp`: nested tasks with symmetric transfer, lazy start and external
  resumption, destroying an unstarted task, the fixed frame pool bounding frame storage,
  member coroutines of a frame_allocator_owner (and, at compile time, which owners are
  refused: a stateful allocator by value), a pool set's class choice and fallback,
  `when_all`; frames from a stateful allocator (freed through the two-word trailer, with
  the allocated size and the natural alignment), an arena, the per-CPU arena and the
  default pool; an allocator passed by type through nested calls and a single-instance
  pool serving ten calls with one block; frames 64-byte aligned from every source; a
  kept stateless allocator costs no space.
- The executor, sync and every coroutine API's tests run on it; asan and tsan presets.

## Benchmarks

2026-12-07, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), clang 20
optimized (linux-clang), fastest of 5 runs at a 1-minute load average of 4.2 to 6.6 (the
machine is shared). Reproduce with `tools/bench/collect.py coro_bench`.

| Benchmark | ns/op |
|---|---|
| create+await+destroy child task (heap frame, before decision 0040) | 23.9 |
| create+await+destroy child task (fixed pool) | 9.5 |

2026-12-09, same machine and method, load 1.7 to 2.0, with the allocator family,
allocators passed by type, and the single-instance pool's free a no-op:

| Benchmark | ns/op |
|---|---|
| create+await+destroy child task (default pool frame) | 9.3 |
| create+await+destroy child task (fixed pool) | 10.1 |
| create+await+destroy child task (single-instance pool) | 6.1 |

A single-instance frame costs one compare and a load to allocate and, freed, one load
of the trailer's tag (1: nothing to free) and no call; what remains of the 6.1 ns is the
coroutine itself (creating, resuming and destroying the child). The default pool is as
fast as a fixed pool. Before the free became a no-op the single-instance case was 11.0
(a two-word trailer and an indirect call to a deallocate that cleared an in-use flag),
and 11.4 through the type-erased handle before that.
