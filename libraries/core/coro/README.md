# coro

Status: preview (0.4.0). Decisions 0013, 0040, 0096, 0107.

Names: target `vtr::coro`, include `<vtr/coro/...>`, namespace `vtr`.

The coroutine task type shared by every library that exposes coroutine APIs, with no
scheduler. Who resumes a suspended task is decided by what it awaits, so the type works
with the project's executor, another one, or none. It has no timers, time limits or
cancellation: those are `executor`'s and `async-io`'s.
[USAGE.md](USAGE.md) shows it in use.

- `task<T>`: lazy, move-only, one pointer in size, with symmetric transfer.
- Exceptions cross `co_await` with the standard semantics.
- Frames from any allocator of the `allocators` family, passed by type; the default pool
  otherwise.
- `when_all`, which gives the results of several tasks in their order, without a
  scheduler; also of as many as a program finds out while it runs, from a `std::vector`
  with any allocator, or, in an image, a `std::span`.
- `callback`, which waits for anything that calls back, without an allocation; a late or a
  second call does nothing.
- `start`, for a task that nobody waits for, and a handler for what it throws.
- `fixed_frames<Slots, Bytes>`, memory of a fixed size for the frames.
- Under Clang 20 and later, an awaited call's frame inside its caller's.

API: `vtr/coro/task.hpp` (`task<T>`: awaited once, as an rvalue), `vtr/coro/when_all.hpp`
(`when_all`), `vtr/coro/when_all_range.hpp` (`when_all` of a vector or a span),
`vtr/coro/callback.hpp` (`callback`), `vtr/coro/start.hpp` (`start`),
`vtr/coro/fixed_frames.hpp` (`fixed_frames`), `vtr/coro/frame.hpp` (where a frame comes
from, in order: an `std::allocator_arg` parameter, the object's
`coroutine_frame_allocator()`, the default pool), and for what starts tasks itself
`vtr/coro/detached.hpp` (`start_detached`, `make_detached`, `detached_hook`). Each
header's comments are the reference.

Examples: `examples/coro_example.cpp` (a page that waits for two answers at once and then
for a third), `examples/coro_basket.cpp` (as many answers as a list is long),
`examples/coro_cost.cpp` (what frames cost), `examples/coro_memory.cpp`
(frames in memory of the program's own), `examples/coro_errors.cpp` (failures, and an
answer that never comes), `examples/coro_give_up.cpp` (tasks that their owner gives up: a
shop's pages and a lamp that fades), `examples/coro_page_test.cpp` (a test) and
`examples/coro_refusals.cpp` (each frame refused once).

Untrusted input: none.
Footprint gate: `coro_footprint`.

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
- `include/vtr/coro/when_all.hpp`: `when_all`, with and without results, separate so code
  that does not use it carries none of it.
- `include/vtr/coro/when_all_range.hpp`: `when_all` of a number of tasks that is known
  only at run time: a `std::span` of `task<void>` everywhere, a `std::vector` in hosted
  programs.
- `include/vtr/coro/join.hpp`: what a call that waits for several tasks is built from
  (`join_row`, `join_one`), for `when_all` here and the executor's `when_all` and races;
  `nothing`, the result of a task that returns none.
- `include/vtr/coro/callback.hpp`: `callback`, its `callback_done`, and what
  `exec::callback` shares with it.
- `src/callback.cpp`: the table of waits that a `callback_done` is looked up in, one for
  each thread or core.
- `include/vtr/coro/start.hpp`: `start`, with and without a handler and an allocator.
- `include/vtr/coro/fixed_frames.hpp`: `fixed_frames`, slots for frames.
- `include/vtr/coro/detached.hpp`: `start_detached`, `make_detached`, `detached_hook`,
  the starter that ends a chain with no header, and the panic for an exception that
  leaves a detached task.
- `include/vtr/coro/task_awaiter.hpp`: `task_awaiter<T>`, a task as an awaiter, for a
  class whose operations are coroutines and which has to satisfy an I/O concept.
- `include/vtr/coro/testing/counting_frames.hpp`: a frame allocator for tests that
  counts its calls (the frames in use, the most at once, the largest) and can refuse
  frames, and whether the build elides awaited frames.
- `examples/event_loop.hpp`: the event loop and the question that the examples share.

## Ownership, cancellation, allocation

A task owns its frame from the coroutine's call until the task is awaited, destroyed or
assigned over. An await takes the frame and frees it when its result is read, so a task
goes with the coroutine that waits for it, wherever it was made, and `t` holds nothing
after `co_await std::move(t)`.
Destroying a task that is suspended inside an I/O operation abandons that operation;
the operation keeps its buffer until terminal completion (see `async-io`). A stream's
operations do not allow it: abandoning one is a usage error, and panics. Destroying a task
whose `when_all` still runs destroys the children that have not ended, the last one first,
and with them what each waits in, under the same rules; no child may be the one who
destroys it. Coroutine lambdas with captures are not used.

`when_all` of a vector takes the tasks over, and gives the results in a vector with the
same allocator; these have their room before any task runs. Of a span it takes the tasks
out, so the places are empty afterwards, and their room must outlive the wait. A task of a
span is given up before the wait or after it: one that is destroyed, assigned over or
moved to another variable meanwhile ends the program, with a line that says so; one that
is awaited there breaks it, and nothing says so. In every form a task's frame goes when
the task ends, and what it was given by value with it.

A `when_all` takes tasks that have not been started. It resumes one that waits for
something already as if that had come, and nothing checks that.

So an owner gives a task up by destroying it, by assigning to it, or by going itself with
the task as its member, and each thing that is waited for lets go or panics by name. Not
from inside the task's own run: that destroys a coroutine that is running. A task that
leads to another returns which, to a loop in the owner (`examples/coro_give_up.cpp`). The
variable holds the new task, or nothing, before the old one's locals go. An owner whose
task uses it is neither moved nor copied, and has the task as its last member; awaiting
that member takes the task away from it.

Cancellation is not built into the task: it is passed explicitly as a
`vtr::io::cancel_token` to the operations that support it, and comes back as a value,
never as an exception.

A `callback` wait lies in the awaiting frame, and a `callback_done` refers to it by number
only, so it may outlive the wait. What `begin` returned runs once when the wait ends
without an answer. Memory of the frame that `begin` lent to its source is the program's to
take back there.

What allocates is frames, from the allocator given, else the default pool, and the table
behind `callback` when more than 32 are awaited at once on a thread. Something given that
is no `alloc::allocator` is a compile error that names what it lacks. An `alloc::arena` is
refused so: it frees nothing before all of it, so every child a request awaits would stay
in it to the request's end, where the pool reuses one block for all, and a frame destroyed
after the arena's release would be read there. A coroutine passes its allocator on to its
children by type, or a single-instance pool over it (`alloc::single_instance_over<A>`) to
a child called in a loop. `when_all`'s wrapper frames come from the default pool, or from
the memory that `when_all(std::allocator_arg, frames, ...)` names, whatever the tasks
name, and `start`'s in the same way; a `start_detached`'s always comes from the default
pool. The default pool takes its memory from the platform's pages, whose source
`vtr::coro` links in a hosted program, through `vtr::allocators`.

### Errors

coro throws one failure of its own, and carries what a task's body lets escape (decision
0096 items 5, 6 and 16):

- The call that makes a coroutine throws `out_of_space` (`no_space`) when its frame's
  allocator refuses (decision 0124); nothing of the coroutine ran, and its by-value
  arguments are destroyed in the unwinding. `start` throws the same when the frame around
  the task is refused; the task never ran and is gone. `start_detached`'s refusal is a
  value instead: `make_detached` returns a null handle and `start_detached` false, the
  task destroyed unstarted and the hook not called. `when_all` throws it when a wrapper's
  frame is refused: no child has run, and every task and the wrappers already made are
  freed; the tasks of a span stay in it, as they were. For the results of a vector it
  throws what the vector's allocator throws, also before any task runs.
- `co_await` of a `task` rethrows the exception that ended its body, after the body's
  frames have unwound; the task keeps it in its promise (an `exception_ptr`) from the
  end of the body until the await or its destruction. Guarantee: the awaiting frame is
  as it was before the await; the task's frame is finished, and freed with the await.
- `when_all` keeps the first child's exception, waits for every child, then rethrows it;
  later ones are released unseen, and so are the results of the others. It owns no
  cancellation source, so the other children run on; `exec::when_all` stops them.
- `co_await callback(...)` throws what `done.fail` was given, what `begin` throws, and
  `out_of_space` (`no_space`), with `begin` not called, when its table cannot grow. It also
  throws what making the answer from the arguments of `done(...)` threw: `done` catches
  that, a conversion boundary, since the task waits for it and the source could do nothing
  about it. `done` throws nothing.
- A started task's exception goes to `start`'s handler. It panics as below when there is
  none, when the handler takes a `std::exception` and it is not one, and when the handler
  throws.
- A detached task's exception goes to its hook's `on_failure`; with none it panics:
  "exception escaped the detached task NAME (TYPE)". The starters, `final_suspend` and
  the hooks are `noexcept`, so nothing reaches the executor loop.
- Cancellation is never thrown: an awaited operation returns `canceled` as a value.
- A task's exception stays on one core: the executors resume a task only on their own
  core, and in a no-OS image the runtime panics on an `exception_ptr` used on another.

### The chain of awaiting frames

Every vtr promise derives first from `async_frame` (decision 0107 items 1 to 3). In the
continuation's place a detached starter, which ends the chain, holds its task's frame
instead, and a `when_all` child a tagged link to the state that names the parent. A `task`
or `when_all` is awaited only from a coroutine whose promise does so too (a compile error
otherwise; an awaiter that wraps one and passes the handle on type-erased, as async-io's
`legacy_op` does, is not checked), so the chain of coroutines awaiting any vtr frame can
be walked from it. throw-trace walks it when an exception first leaves a coroutine's body;
nothing walks it in a program without throw-trace's capture.

With `VTR_ASYNC_FRAMES` (items 4 and 5; a build-wide option in `cmake/vtr.cmake`, on by
default for the 64-bit images and in the Linux development presets, off by default for
every other hosted build and the 32-bit boards, which may turn it on) each core knows its
running frame (`vtr_async_current`: a thread's own on Linux, a core's in an image). A
frame enters when it is resumed and leaves when it suspends, through the promise's
`await_transform`, which wraps every awaiter but a task's, and through a task's own await,
which also records in the awaited frame where its caller waits (`site`, the return address
of `vtr_async_await`, a call of its own). So a throw, a panic and `std::terminate` walk
from the running frame, and each waiting task is named by the place it waits in. A task is
passed through `await_transform` unwrapped, so Clang still places an awaited call's frame
in its caller's (`coro_elide_test`). A promise that is not a task's (web's handler task,
http2's and http3's server coroutines) enters with `async_start` and leaves with
`async_stop` or `detail::async_leave`. The wrapper's `await_resume` cannot carry the inner
one's `[[gnu::warn_unused_result]]`, so an awaiter whose answer must not be dropped
declares `static constexpr bool warns_dropped_result`, and its wrapper's `await_resume`
carries the attribute too (sync's lock, take and send: `sync_dropped_1` to `_3`).

What a 32-bit board pays to turn it on (`MinSizeRel`, flash `.text` plus `.data`, RAM
`.data` plus `.bss`, every image of both presets built both ways; the table of each image
is in phase 12g's T3 line):

| image | qemu-cortex-m flash | RAM | qemu-riscv32 flash | RAM |
|---|---:|---:|---:|---:|
| `coro_exceptions` | 48,922 → 54,390 | 20,948 → 20,948 | 64,744 → 71,110 | 21,188 → 21,188 |
| `throw_causes` | 27,278 → 31,566 | 20,660 → 20,676 | 38,606 → 43,896 | 20,908 → 20,924 |
| `throw_print.cpp`'s terminate image | 36,882 → 37,750 | 20,752 → 20,760 | 52,356 → 53,670 | 21,000 → 21,000 |
| `cm_frames_demo`, `rv_frames_demo` | 35,174 → 35,690 | 20,240 → 20,244 | 49,224 → 49,846 | 20,480 → 20,484 |
| `freestanding_link_probe` | 889,312 → 904,336 | 30,176 → 30,176 | 1,077,199 → 1,092,739 | 30,620 → 30,620 |
| `unwind_frames` (no coroutine) | 60,808 → 60,808 | 20,484 → 20,484 | 82,396 → 82,396 | 20,872 → 20,872 |

## Limits and frames

- Fixed limits: none. Each frame carries a trailer of one word, or two for a stateful
  allocator that frees, which says how to free it.
- There is no frame pool of fixed size classes (decision 0113 item 9): the default pool's
  per-CPU buckets serve frames as they serve every other small block, and give their
  chunks back as frames are freed.
- A task is one frame; `when_all` adds one wrapper frame per child, and a detached start
  one. Each task's promise holds one `exception_ptr` (a pointer). A result aligned to more
  than two pointers takes its alignment less two pointers more in the frame. `coro_cost`
  prints the bytes and the allocations of five small coroutines, and `coro_cost_runs`
  holds them on both compilers.
- `start`'s frame has 64 bytes with GCC (debug) and 40 with Clang (optimized), and the
  handler's. A coroutine that does nothing but await one `callback<int>` has 160 and 112
  (`tools/frames/frames.py list`, `coro_start_test` and `coro_callback_test`).
- `callback`'s table has 32 places of 16 bytes for each thread, or each core in an image,
  and doubles from there. A program that awaits none links none of it. A place is retired
  after 2^32 uses, so no number comes twice.
- Frame sizes are the compiler's: an optimizing Clang elides callee frames into the
  caller's (HALO), so a chain of awaited coroutines can be one large frame where GCC
  makes several small ones. `task` is `VTR_CORO_AWAIT_ELIDABLE`
  (`[[clang::coro_await_elidable]]`): a call awaited at once, `co_await f(...)` or
  `co_await when_all(f(), g())`, takes no frame of its own whatever the promise's
  `unhandled_exception` does (`coro_elide_test`); `when_all`'s wrappers still do. A task
  stored and awaited later is elided only where Clang's own analysis proves it safe. The
  attribute's contract, that such a frame cannot outlive the await, holds by construction:
  the await owns the frame until the end of the full-expression. A function that
  passes an awaited call's task on to a coroutine that finishes it within the await may
  mark that parameter `VTR_CORO_AWAIT_ELIDABLE_ARGUMENT` (`when_all`, `exec::when_all`,
  `exec::when_any`).
- Exceptions: in a no-OS image each one lies in a static slot of its core or in memory
  (`cxxabi`). One stored in a promise, a `when_all` or a `task_scope`, or held in an
  `exception_ptr` across a suspension, keeps its place; a rethrow through an await takes a
  second record until the next frame's handler ends, however deep the chain. Hosted builds
  use the toolchain's runtime, which allocates.
- Pay-for-use: headers, one out-of-line function and `callback`'s table, which is the only
  global state. There are no atomics; the default pool it takes frames from has per-CPU
  state (`allocators`). The async frame header costs no word in a task's promise (its two
  members are what the promise held before), and a detached starter and a `when_all` child
  have none, so their frames and code are as they were without the chain (`coro_frames`).

## Known hazards

- **Clang can fold two awaits of one task type in one function into one call.** With
  `VTR_ASYNC_FRAMES` both then record the same place, whose line is none: the task is
  named without a line (throw-trace's `throw_trace_awaited.clang.out`).
- **A private `coroutine_frame_allocator()` in a final class is not seen.** Its coroutines
  take the default pool without a word. In other classes one that is private, takes
  arguments or has constraints that are not met is a compile error, found by deriving from
  the class: so it is also missed in a union and where the virtual destructor is private,
  and a class that is not final but whose virtual destructor is does not compile (make the
  class final). A class template whose allocator is there only for some arguments returns
  an `alloc::default_pool` for the others, under `if constexpr`, in place of a `requires`.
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
  call site awaited at once adds its callee's frame to the caller's, and a large callee, a
  handler with a buffer, makes every caller frame large even while it runs something else:
  an `http` connection's `run` holds its handler's frame between requests. Keep buffers
  out of frames, and check a component's frames with `tools/frames/frames.py` (`http`'s
  `tests/frames.json`).
- **A refused frame throws from the coroutine's call.** The default pool refusing (its
  pages exhausted) or a caller's allocator returning null throws `out_of_space`
  (`no_space`) from the call that makes the coroutine, before its body runs; arguments
  taken by value were already moved into the call, so a caller that must keep an object on
  refusal passes it by reference and the coroutine moves it first (`http::serve`'s
  connections). A detached starter's frame is taken without a throw. Protocol limits
  (connections, request heads) bound how many frames a composition holds.
- **A stateful allocator must outlive its frames**: the frame's trailer holds its
  address, as does a class that keeps it (`held_allocator`). `fixed_frames` panics when it
  goes first.
- **A `done` belongs to the thread that awaits.** Its number is one in that thread's
  table: called on another thread, or core, it is dropped or answers another wait. Hand
  the answer to the right thread first (`exec::interrupt_source` from an interrupt).

## Not supported

- Generators and async generators (no `co_yield`).
- `when_all` that keeps only so many of a vector's tasks going at a time: it starts all.
  Results from a span: its tasks return nothing, and write where their caller says.
- Giving up a task from inside its own run (Ownership, above).
- Awaiting what `callback` returned later than at once, or from an awaiter of the
  program's own: the compiler refuses it. One `done` given to several sources waits for
  the first of them.
- Cancellation built into tasks (passed explicitly, above), and time limits.
- Moving a suspended task, or its stored exception, to another core.

## Verification

What each test covers is in `tests/README.md`; mutations are in `tests/mutations.json`.

- `coro_test`, `coro_exception_test`, `coro_elide_test`: tasks, frame allocators,
  `when_all`, exceptions through awaits, refused frames, and the frames that Clang elides.
- `coro_lifetime_test` (12 cases): who frees a task that is awaited, when, and in which
  order; a variable that its task's locals assign to; a result aligned to 64 bytes.
- `coro_when_all_results_test` (6 cases): results, whoever ends first, and what goes
  early.
- `coro_when_all_range_test` (22 cases): the same for a vector and a span, and each misuse
  that panics.
- `coro_frames_refused_0` to `_11`: what is no allocator does not compile, and why is
  said.
- `coro_callback_test` (14 cases): answers, failures, late calls, a place used again.
- `coro_start_test` (8 cases): the handler, a refused frame, an object's frames, and
  `fixed_frames`.
- `coro_refused_test` (3 cases): no memory under `when_all`, `callback` and a detached
  start.
- `coro_refuse_nth_test` (3 cases): each frame of a call refused in its turn, through
  `vtr/allocators/testing/refuse_nth.hpp`.
- `coro_exceptions_qemu` (`tests/freestanding/coro_exceptions.cpp`, with the executor):
  the same on the in-tree runtime on all five no-OS presets, with the pool's slot counts.
- `coro_frames` and `coro_inline_awaits` (linux-gcc and linux-clang): what a program
  without throw-trace's capture pays for the async frame header.
- `coro_off_test` (29 cases), `coro_off_frames` and `coro_off_none`: coro's suites and
  frames built without `VTR_ASYNC_FRAMES` where the build has it.
- The guide's examples, each compared with what it prints.
- The executor, sync and every coroutine API's tests run on it; asan and tsan presets.

## Benchmarks

2026-12-14, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), clang 20
optimized (linux-clang): the median of five runs, the fastest of three such kept.
Provisional: the load average was 1.14 at the start and 1.59 at the end. Reproduce with
`tools/perf/lock.py run -- build/linux-clang/vtr/coro/coro_bench`. The measurements before
this one, and what changed between them, are in `tests/README.md`.

| Benchmark | ns/op |
|---|---|
| chain of 8 awaits, the leaf returns | 221 |
| chain of 8 awaits, the leaf throws, caught at the top | 23,058 |
| create+await+destroy child task (default pool frame) | 7.2 |
| create+await+destroy child task (fixed pool) | 7.2 |
| create+await+destroy child task (single-instance pool) | 7.2 |

The child is elided, so its allocator does not matter. The recursive chain cannot be.
