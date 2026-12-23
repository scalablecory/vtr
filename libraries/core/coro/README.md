# coro

Status: preview (0.4.0).

The coroutine task type shared by every library that exposes coroutine APIs, with no
scheduler (decision 0013). Who resumes a suspended task is decided by what it awaits, so
the type works with the project's executor, another one, or none. Frames come from an
allocator the caller chooses, never a general-purpose heap by surprise.

- `task<T>`: lazy, move-only, one pointer in size, with symmetric transfer;
- exceptions cross `co_await` with the standard semantics (decision 0096 item 5);
- frame allocation from any allocator of the `allocators` family, passed by type;
- fixed frame pools and size-class sets for bounded storage;
- `when_all` and detached starts, without a scheduler.

Untrusted input: none
Footprint gate: `coro_footprint`

## Files

- `include/vtr/coro/task.hpp`: `task<T>`, its promise and the final awaiter.
- `include/vtr/coro/async_frame.hpp`: `async_frame`, the header every vtr promise but a
  detached starter's starts with (continuation and stored exception), the walk from a
  frame through its awaiters (`walk_awaiters`, `frame_function`), and
  `vtr_coro_keep_exception`.
- `src/async_frame.cpp`: `vtr_coro_keep_exception`, the boundary every promise's
  `unhandled_exception` calls, out of line so throw-trace's capture can wrap it.
- `include/vtr/coro/frame.hpp`: the frame allocation policy: `frame_allocator_source`,
  `frame_allocator_owner`, `default_frames`, the frame trailer.
- `include/vtr/coro/when_all.hpp`: `when_all`, separate so code that does not use it
  carries none of it.
- `include/vtr/coro/detached.hpp`: `start_detached`, `make_detached`, `detached_hook`,
  the starter that ends a chain with no header, and the panic for an exception that
  leaves a detached task.
- `include/vtr/coro/task_awaiter.hpp`: `task_awaiter<T>`, a task as an awaiter, for a class
  whose operations are coroutines and which has to satisfy an I/O concept.
- `include/vtr/coro/testing/counting_frames.hpp`: a frame allocator for tests that
  counts its calls (the frames in use, the most at once, the largest) and can refuse
  frames, and whether the build elides awaited frames.

API (decisions 0013, 0040): `vtr/coro/task.hpp` (`task<T>`: awaited once, as an rvalue;
what destroying it does in each state), `vtr/coro/frame.hpp` (where a frame comes from,
in order: an `std::allocator_arg` parameter, the object's `coroutine_frame_allocator()`,
the default pool; the frame trailer),
`vtr/coro/when_all.hpp`, `vtr/coro/detached.hpp` and `vtr/coro/async_frame.hpp`. Each
header's comments are the reference.

- Async frames (decision 0107 items 1 to 3): every vtr promise derives first from
  `async_frame` (in the continuation's place a detached starter, which ends the chain,
  holds its task's frame instead, and a `when_all` child a tagged link to the state
  that names the parent), and a `task` or `when_all` is awaited only from a
  coroutine whose promise does (a compile error otherwise; an awaiter that wraps one and
  passes the handle on type-erased, as async-io's `legacy_op` does, is not checked), so
  the chain of coroutines awaiting any vtr frame can be walked from it. throw-trace walks
  it when an exception first leaves a coroutine's body; nothing walks it in a program
  without throw-trace's capture.

- A coroutine passes its allocator on to its children by type, or a single-instance pool
  over it (`alloc::single_instance_over<A>`) to a child called in a loop.
- Frame sizes are the compiler's: an optimizing Clang elides callee frames into the
  caller's (HALO), so a chain of awaited coroutines can be one large frame where GCC
  makes several small ones (the default pool's buckets serve both). `task` is
  `VTR_CORO_AWAIT_ELIDABLE` (`[[clang::coro_await_elidable]]`): a call awaited at once,
  `co_await f(...)` or `co_await when_all(f(), g())`, is elided whatever the promise's
  `unhandled_exception` does; a task stored and awaited later is elided only where
  Clang's own analysis proves it safe. The attribute's contract, that such a frame
  cannot outlive the await, holds by construction: the temporary task owns the frame
  until the end of the full-expression. A function that passes an awaited call's task
  on to a coroutine that finishes it within the await may mark that parameter
  `VTR_CORO_AWAIT_ELIDABLE_ARGUMENT` (`when_all`, `exec::when_all`, `exec::when_any`).

## Ownership and lifetime
A task owns its frame until awaited to completion or destroyed. Destroying a task that is
suspended inside an I/O operation abandons that operation; the operation keeps its buffer
until terminal completion (see `async-io`). Coroutine lambdas with captures are not used.

### Errors
coro throws one failure of its own, and carries what a task's body lets escape (decision
0096 items 5, 6 and 16):

- The call that makes a coroutine throws `out_of_space` (`no_space`) when its frame's
  allocator refuses (decision 0124); nothing of the coroutine ran, and its by-value
  arguments are destroyed in the unwinding. A detached starter's refusal is a value
  instead: `make_detached` returns a null handle and `start_detached` false, the task
  destroyed unstarted and the hook not called.
- `co_await` of a `task` rethrows the exception that ended its body, after the body's
  frames have unwound; the task keeps it in its promise (an `exception_ptr`) from the
  end of the body until the await or its destruction. Guarantee: the awaiting frame is
  as it was before the await; the task's frame is finished and still owned by the task.
- `when_all` keeps the first child's exception, waits for every child, then rethrows it;
  later ones are released unseen. It owns no cancellation source, so the other
  children run on; `exec::task_scope` cancels them.
- A detached task's exception goes to its hook's `on_failure`; with none it panics:
  "exception escaped the detached task NAME (TYPE)". The starters, `final_suspend` and
  the hooks are `noexcept`, so nothing reaches the executor loop.
- Cancellation is never thrown: an awaited operation returns `canceled` as a value.
- A task's exception stays on one core: the executors resume a task only on their own
  core, and in a no-OS image the runtime panics on an `exception_ptr` used on another.

## Cancellation
Not built into the task: cancellation is passed explicitly as a `vtr::io::cancel_token` to
the operations that support it, and comes back as a value, never as an exception.

## Pay-for-use
Headers and one out-of-line function (`vtr_coro_keep_exception`, which every promise's
`unhandled_exception` calls). Its own code has no global state and no atomics; the
default pool it takes frames from has per-CPU state (`allocators`). The async frame
header costs no word in a task's promise (its two members are what the promise held
before). A detached starter and a `when_all` child have none: in the continuation's place
the starter holds its task's frame, which ends the chain, and the child a tagged link to
the `when_all`'s state, through which the chain goes on to the parent
(`async_frame.hpp`), so their frames and code are as they were without the chain.
Example: `examples/coro_example.cpp`.

## Not supported

- Generators and async generators (no `co_yield`).
- Cancellation built into tasks (passed explicitly, above).
- Moving a suspended task, or its stored exception, to another core.

## Limits and frames
- Fixed limits: none. Each frame carries a trailer of one word (two for a stateful
  allocator that frees).
- Allocation: frames only, from the allocator given, else the default pool (hosted and
  freestanding alike; freestanding, its pages are the platform's, taken as the pool
  grows). There is no frame pool of fixed size classes (decision 0113 item 9): the
  default pool's per-CPU buckets serve frames as they serve every other small block, and
  give their chunks back as frames are freed.
- Frames: a task is one frame; `when_all` adds one wrapper frame per child. Under an
  optimizing Clang a task awaited at once, and `when_all`'s children, take no frame of
  their own: they live in the awaiting frame (`coro_elide_test` counts them). Each
  promise holds one `exception_ptr` (a pointer).
- Exceptions: in a no-OS image each one lives in a slot of the core's pool (`cxxabi`'s
  `slots_per_core`, four). One stored in a promise, a `when_all` or a `task_scope`, or
  held in an `exception_ptr` across a suspension, keeps its slot; a rethrow through an
  await takes a second one until the next frame's handler ends, however deep the chain.
  So two exceptions held across suspensions while a third propagates fill the pool; one
  more panics ("exception pool exhausted"). Hosted builds use the toolchain's runtime,
  which allocates.

## Known hazards
- **Frame sizes depend on the compiler.** Clang at -O2 merges callee frames into their
  caller (HALO), giving fewer and larger frames than GCC: a frame count or size measured
  with one compiler does not hold for the other (`counting_frames` measures either).
- **Elision depends on the attribute.** Clang's own analysis does not elide into a
  caller whose `unhandled_exception` returns, which is every `task`
  (`research/cxx-exceptions-rtti-noos/halo_probe.cpp`); `[[clang::coro_await_elidable]]`
  does. A task type without it, or an await that is not of a prvalue call
  (`co_await std::move(t)`, a conditional), may cost a frame allocation per await.
  `coro_elide_test` fails if `task` loses it.
- **An elided callee is part of its caller's frame for the caller's whole life.** Every
  call site awaited at once adds its callee's frame to the caller's (code.md: one call
  site per callee), and a large callee, a handler with a buffer, makes every caller frame
  large even while it runs something else: an `http` connection's `run` holds its
  handler's frame between requests. Keep buffers out of frames, and check a
  component's frames with `tools/frames/frames.py` (`http`'s `tests/frames.json`).
- **A refused frame throws from the coroutine's call.** The default pool refusing (its
  pages exhausted) or a caller's allocator returning null throws `out_of_space`
  (`no_space`) from the call that makes the coroutine, before its body runs (decision
  0124); arguments taken by value were already moved into the call, so a caller that must
  keep an object on refusal passes it by reference and the coroutine moves it first
  (`http::serve`'s connections). A detached starter's frame is taken without a throw:
  `start_detached` returns false and destroys the task unstarted. Protocol limits
  (connections, request heads) bound how many frames a composition holds.
- **A stateful allocator must outlive its frames**: the frame's trailer holds its
  address, as does a class that keeps it (`held_allocator`).
- **Held exceptions fill a small pool.** On no-OS, a task that catches a failure and
  keeps the `exception_ptr` across a suspension holds one of four slots for that long
  (Limits and frames): record the code, not the exception.

## Verification

- `tests/coro_test.cpp`: nested tasks with symmetric transfer, lazy start and external
  resumption, destroying an unstarted task, a frame from an allocator passed by argument
  freed to it, member coroutines of a frame_allocator_owner (and, at compile time, which
  owners are refused: a stateful allocator by value), `when_all`; frames from a stateful
  allocator (freed through the two-word trailer, with the allocated size and the natural
  alignment), an arena, the per-CPU arena and the default pool; an allocator passed by
  type through nested calls and a single-instance pool serving ten calls with one block;
  frames 64-byte aligned from every source; a kept stateless allocator costs no space;
  `task_awaiter`, awaited and not.
- `tests/coro_exception_test.cpp`: a throw crossing eight awaits to the caller's catch
  (every frame unwound, the exception released), a destroyed task releasing its stored
  exception, `when_all` waiting for every child and rethrowing the first, a detached
  task's exception given to its hook before `on_done`, the panic naming the task and
  the type, and a refused frame throwing `out_of_space` before the body runs (through
  `testing/counting_frames.hpp`'s refusals).
- `tests/coro_elide_test.cpp`: frames counted through a counting allocator: under an
  optimizing Clang 20 a child awaited at once, a child that throws and `when_all`'s
  children take none of their own, and destroying a caller suspended in an elided child
  destroys it once; under GCC and unoptimized Clang, one per call. Its mutations run on
  linux-clang (their `preset`).
- `coro_exceptions_qemu` (`tests/freestanding/coro_exceptions.cpp`, with the executor)
  runs the same on the in-tree runtime on all five no-OS presets, with the pool's slot
  counts; two more images end in the detached-task panic and the pool's exhaustion. Each
  links throw-trace's capture, and the chain case prints its exception's awaited frames
  (decision 0107 item 3), checked in the image and named offline from the ELF.
  Mutations: `tests/mutations.json`.
- `coro_frames` and `coro_inline_awaits` (linux-gcc and linux-clang): what a program
  without throw-trace's capture pays for the async frame header: `coro_example`'s detached
  starter's and `when_all` child's frames no larger than with no header
  (`tests/frames.json`), and no checking `await_suspend<P>` of `task` or `when_all` out of
  line in `coro_exception_test`.
- The executor, sync and every coroutine API's tests run on it; asan and tsan presets.

## Benchmarks

2026-12-07, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), clang 20
optimized (linux-clang), fastest of 5 runs at a 1-minute load average of 4.2 to 6.6 (the
machine is shared). Reproduce with `tools/bench/collect.py coro_bench`.

| Benchmark | ns/op |
|---|---|
| create+await+destroy child task (heap frame, before decision 0040) | 23.9 |

2026-12-09, same machine and method, load 1.7 to 2.0, with the allocator family,
allocators passed by type, and the single-instance pool's free a no-op:

| Benchmark | ns/op |
|---|---|
| create+await+destroy child task (default pool frame) | 9.3 |
| create+await+destroy child task (single-instance pool) | 6.1 |

A single-instance frame costs one compare and a load to allocate and, freed, one load
of the trailer's tag (1: nothing to free) and no call; what remains of the 6.1 ns is the
coroutine itself (creating, resuming and destroying the child). The default pool is as
fast as a fixed pool. Before the free became a no-op the single-instance case was 11.0
(a two-word trailer and an indirect call to a deallocate that cleared an in-use flag),
and 11.4 through the type-erased handle before that.

2026-12-14, same machine, clang 20 (linux-clang), median of five runs at a 1-minute load
average of 1.6 to 2.0 (provisional: the machine was shared and the lock was taken at
`--max-load 2.0`), before (E6) and after exceptions cross `co_await`. Reproduce with
`tools/perf/lock.py run -- build/linux-clang/vtr/coro/coro_bench --filter chain` and the
same at the earlier commit.

| Benchmark | before, ns/op | after, ns/op |
|---|---|---|
| chain of 8 awaits, the leaf returns | 152 | 228 |
| chain of 8 awaits, the leaf throws, caught at the top | (panics) | 23,135 |
| create+await+destroy child task (default pool frame) | 5.8 | 10.6 |
| create+await+destroy child task (fixed pool) | 5.8 | 9.9 |
| create+await+destroy child task (single-instance pool) | 5.8 | 7.5 |

Two causes. Clang no longer elides an awaited task's frame into a caller whose
`unhandled_exception` returns, which every `task` now does
(`research/cxx-exceptions-rtti-noos/halo_probe.cpp`): the child loops' before numbers,
5.8 ns whatever the allocator, are an elided frame (`loop`'s frame shrank from 104 to
80 bytes when the child moved out of it); after, each await allocates and frees a frame
again. The chain, recursive and so never elided, pays the rest: about 8 ns a frame for
the handler's landing pad, the check before the result is taken, and the release of
the promise's `exception_ptr` on destruction. A throw through eight frames costs 23 us
with libgcc's unwinder, about 2.5 us a frame, one rethrow each. Frame bytes
(`tools/frames/frames.py list`): `chain` 56 to 64 (the `exception_ptr`).
`http_pipeline_bench` slows 7 to 10% (sequential 479 to 513 ns, pipelined one coroutine
718 to 792, eight coroutines 649 to 712), and `http::connection::one_request`'s Clang
frame shrinks from its budgeted 5.9 KB to 4.2 KB as callees leave it.

2026-12-14, same machine, clang 20 (linux-clang), with `task` and `when_all`
`[[clang::coro_await_elidable]]` against the commit before (`9ceffe29`): the saved
binaries of both alternated three times under `tools/perf/lock.py run --max-load 1.3`,
each run the median of five, the fastest run per benchmark kept. Provisional: the load
average was 1.14 at the start and 1.59 at the end (another worker had just stopped
building); a quiet-machine rerun is open in the plan.

| Benchmark | before, ns/op | after, ns/op |
|---|---|---|
| chain of 8 awaits, the leaf returns | 223 | 221 |
| chain of 8 awaits, the leaf throws, caught at the top | 23,037 | 23,058 |
| create+await+destroy child task (default pool frame) | 10.3 | 7.2 |
| create+await+destroy child task (fixed pool) | 9.9 | 7.2 |
| create+await+destroy child task (single-instance pool) | 7.5 | 7.2 |
| `http_pipeline_bench`: sequential | 516 | 495 |
| `http_pipeline_bench`: pipelined, one coroutine | 801 | 751 |
| `http_pipeline_bench`: pipelined, eight coroutines | 718 | 684 |

The child is elided again (`loop`'s frame grows from 80 to 120 bytes with `leaf` in it),
so the allocator no longer matters: 7.2 ns whatever it is. What remains over the 5.8 ns
before exceptions crossed `co_await` is the propagation itself (the handler's landing
pad, the check before the result is taken). The recursive chain cannot be elided and
does not change. `http_pipeline_bench` gets back 4 to 6%, about half of what E7 cost.
