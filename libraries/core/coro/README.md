# coro

Status: preview (0.4.0).

The coroutine task type shared by every library that exposes coroutine APIs, with no
scheduler (decision 0013).

- `vtr::task<T>`: lazy, move-only, one pointer in size. Awaiting it transfers control
  symmetrically; completion resumes the awaiter. Destroying an unstarted or completed task
  frees its frame.
- Frame allocation (decisions 0013, 0040; `vtr/coro/frame.hpp`). A frame comes from:
  `std::allocator_arg, a` as the first coroutine parameters, `a` any allocator of the
  `allocators` family (an arena, the default pool, a single-instance pool, pages, an
  adapter), a `frame_resource` or a `frame_allocator`; else the first argument's
  `coroutine_frame_resource()` (below); else `alloc::default_pool`, the per-CPU bucketed
  pool. Each frame carries a one-word trailer naming its allocator (two words for an
  allocator whose deallocate needs its object). Frames are aligned naturally: their size
  rounded up to a power of two, 16 to 64 bytes. Allocation failure panics.
- `vtr::frame_allocator` (alias `vtr::use_frames`): a two-word type-erased reference to
  any of those; default constructed, the default pool. A free coroutine takes it as its
  first parameter to name its frame's allocator, and passes it on to its children;
  `single_instance_pool<frame_allocator>` reuses one block for a child called in a loop.
- `vtr::frame_resource`, `vtr::fixed_frame_pool<Size, Count>`: fixed frame storage
  (blocks aligned to 64; Size a multiple of 64).
- `vtr::frame_resource_owner`: a class with `coroutine_frame_resource()` (returning
  anything convertible to `frame_allocator`) gets its member coroutines' frames from it
  with no allocator argument on each (the object is the first argument of the promise's
  `operator new`).
- `vtr::frame_pool_set<Pools...>`: fixed_frame_pools in increasing block size; a frame
  takes a block from the first class it fits that has one free (O(classes)), and what
  fits none goes to a fallback resource, counted (`fallbacks()`, `allocations()`,
  `largest()`). Frame sizes are the compiler's: Clang at -O2 elides callee frames into the
  caller's (HALO), so a chain of awaited coroutines can be one large frame where GCC makes
  several small ones; size classes and counts for both.
- `vtr::start_detached`, `vtr::make_detached`: start a task with no parent (used by
  executors and tests).

Untrusted input: none
Footprint gate: `coro_footprint`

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
  them all full, to its fallback, counted in `fallbacks()`. Each frame carries a trailer
  of one word (two for a stateful allocator that frees).
- Allocation: frames only, from the allocator given, else the default pool (hosted and
  freestanding alike; freestanding, its pages are the region the platform installs).
- Frames: a task is one frame; `when_all` adds one wrapper frame per child.

## Known hazards
- **Frame sizes depend on the compiler.** Clang at -O2 merges callee frames into their
  caller (HALO), giving fewer and larger frames than GCC: a size class measured with one
  compiler can be too small with the other. Size classes from `largest()` under the
  compiler that ships, and check `fallbacks()` is 0 (the M1 twin does).
- **Fallback hides exhaustion.** A set's fallback is the default pool unless one is
  given, which panics only when the pages run out. Watch `fallbacks()`: a composition
  sized right sees none.
- **A stateful allocator must outlive its frames**: `frame_allocator` references it, and
  the frame's trailer holds its address.

## Verification

- `tests/coro_test.cpp`: nested tasks with symmetric transfer, lazy start and external
  resumption, destroying an unstarted task, the fixed frame pool bounding frame storage,
  member coroutines of a frame_resource_owner, a pool set's class choice and fallback,
  `when_all`; frames from a stateful allocator (freed through the two-word trailer, with
  the allocated size and the natural alignment), an arena, the per-CPU arena and the
  default pool; `use_frames` through nested calls and a single-instance pool serving ten
  calls with one block; frames 64-byte aligned from every source.
- The executor, sync and every coroutine API's tests run on it; asan and tsan presets.

## Benchmarks

2026-12-07, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), clang 20
optimized (linux-clang), fastest of 5 runs at a 1-minute load average of 4.2 to 6.6 (the
machine is shared). Reproduce with `tools/bench/collect.py coro_bench`.

| Benchmark | ns/op |
|---|---|
| create+await+destroy child task (heap frame, before decision 0040) | 23.9 |
| create+await+destroy child task (fixed pool) | 9.5 |

2026-12-09, same machine and method, load 1.5 to 2.2, with the allocator family:

| Benchmark | ns/op |
|---|---|
| create+await+destroy child task (default pool frame) | 9.2 |
| create+await+destroy child task (fixed pool) | 9.5 |
| create+await+destroy child task (single-instance pool, through `use_frames`) | 11.4 |

The default pool is as fast as a fixed pool. A single-instance pool reached through the
type-erased handle pays two indirect calls and a two-word trailer, so it is not faster
than the default pool on one thread; it keeps the frame in one place, off the shared
free lists.
