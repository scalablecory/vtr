# coro tests

The evidence behind the Verification summary in `../README.md`, and the measurements that
its Benchmarks section no longer shows. The mutations are in `mutations.json`
(`tools/mutate.py --spec libraries/core/coro/tests/mutations.json`).

## Tests

- `coro_test.cpp`: nested tasks with symmetric transfer, lazy start and external
  resumption, destroying an unstarted task, a frame from an allocator passed by argument
  freed to it, member coroutines of a `frame_allocator_owner` (and, at compile time, which
  owners are refused: a stateful allocator by value), `when_all` (its frames freed once,
  freed when never awaited, and a parent destroyed while it runs, with every set of its
  three children ended before, with a `when_all` inside, and with a child whose destructor
  lets another one end: each frame and each local destroyed once, and nothing resumed);
  frames from a stateful allocator (freed through the two-word trailer, with the allocated
  size and the natural alignment), a bump allocator and the default pool; an allocator
  passed by type through nested calls and a single-instance pool serving ten calls with
  one block; frames 64-byte aligned from every source; a kept stateless allocator costs no
  space; `task_awaiter`, awaited and not.
- `coro_lifetime_test.cpp` (12 cases), with frames in memory that is filled when it is
  freed and then watched for writes: how long a parameter, and a `task`, lives, against
  what the await relies on; the order in which a task's locals, its result and its
  parameters go, for a call, a variable, a throw and a task that is never awaited; a task
  destroyed while it waits for one made outside, also in a `when_all` and through a
  `task_awaiter`; the variable destroyed first, after which the task goes on; a local that
  looks at its task's variable and assigns to it, as the task is assigned over and as the
  variable goes; and a result aligned to 64 bytes, given by a task that waits for another,
  thrown past, and never made.
- `coro_when_all_range_test.cpp` (22 cases): `when_all` of a vector, with results in every
  order of ending; tasks that end at once, none, and a thousand; two failures, of which
  the first in time is thrown; each frame refused in turn, and the room for the results;
  the parent destroyed with every set of the tasks ended before, one task that ends
  another as it goes, and a result that would; a permit given by value, for which another
  task of the vector waits, and that has gone itself when the parent goes on; results from
  the memory that the tasks' vector uses; a span, whose places are empty afterwards, whose
  tasks can still be run when a frame is refused, and in whose place of an ended task
  another may lie; the walk from inside a task to the parent; and the panics: a task that
  is empty or has ended, one given up or moved away in the wait, and a second await.
- `coro_when_all_results_test.cpp` (6 cases): `when_all` of a number, nothing and a parcel
  that can only be moved, ended in each of the six orders; tasks that do not wait; two
  failures beside a result, of which the first is thrown and the result destroyed; the
  parent destroyed with every set of the three ended before; each of the seven frames
  refused in turn, and then no task has run; and the frames from the allocator that the
  call names, with results and without.
- `coro_exception_test.cpp`: a throw crossing eight awaits to the caller's catch (every
  frame unwound, the exception released), a destroyed task releasing its stored exception,
  `when_all` waiting for every child and rethrowing the first, one destroyed while it
  keeps a child's exception, which is released, a detached task's exception given to its
  hook before `on_done`, the panic naming the task and the type, and a refused frame
  throwing `out_of_space` before the body runs (through `testing/counting_frames.hpp`'s
  refusals).
- `coro_refused_test.cpp`: with a page source of its own that gives one chunk, the default
  pool emptied but for one block: a `when_all` of three tasks whose second wrapper frame
  is refused throws, runs no child and frees the first wrapper and all three tasks (each
  block size in turn, as a wrapper's size is the compiler's); a `callback` whose table is
  full and cannot grow throws and asks nobody, and works again with memory; and a detached
  start whose starter's frame is refused says so, frees the task and calls no hook.
- `coro_callback_test.cpp` (14 cases): an answer within `begin` and after it, without a
  value, one that can only be moved, and one whose constructor throws; a failure, with its
  kind; a second call; the undo when the coroutine is destroyed, none after an answer, and
  one whose move would throw; a late call after the place was given to another wait, which
  it does not reach; a `begin` that throws; 200 waits at once; no allocation; one kept
  in a variable, which cannot be awaited there; 40 static tasks that wait when the program
  ends; and what is no `begin`.
- `coro_start_test.cpp` (8 cases): a task started and gone; the handler as a call that
  takes the exception and one that takes the pointer; the panics without one; the frame
  around the task refused, and in the place that an object names for its coroutines;
  `fixed_frames` at its limits of number, size and alignment, with every frame of a
  program in it, and gone too early.
- `coro_refuse_nth_test.cpp`: `vtr/allocators/testing/refuse_nth.hpp`, which the pool asks
  in a test built with `REFUSES_NTH`: a task's own frame (its call throws), the detached
  starter's (the spawn says no) and each child's (the hook is told) refused in turn; a
  request by a run-time size, by a compile-time one and for a large block counted alike;
  one refusal, or every later one; and none after the object ended.
- `coro_frames_refused.cpp` (`coro_frames_refused_0` to `_11`, compile only): a type that
  lacks `deallocate`, as an arena does, after `std::allocator_arg` in a free and in a
  member coroutine and from `coroutine_frame_allocator()`; an `allocate` without the
  alignment; either function not `noexcept`; a `coroutine_frame_allocator()` that is not
  `noexcept`, returns a stateful allocator by value, is private, takes an argument or has
  a constraint that is not met. Each must fail with its message; case 0, allocators in
  every place and coroutines of final, abstract and incomplete classes, a union, a lambda
  and a number, must compile.
- `coro_elide_test.cpp`: frames counted through a counting allocator: under an optimizing
  Clang 20 a child awaited at once, a child that throws and `when_all`'s children take
  none of their own (`when_all`'s wrappers come from the default pool and are not
  counted), and destroying a caller suspended in an elided child destroys it once; under
  GCC and unoptimized Clang, one per call. Its mutations run on linux-clang (their
  `preset`).
- `coro_exceptions_qemu` (`tests/freestanding/coro_exceptions.cpp`, with the executor):
  the exceptions on the in-tree runtime on all five no-OS presets, with the pool's slot
  counts; two more images end in the detached-task panic and the pool's exhaustion. Each
  links throw-trace's capture, and the chain case prints its exception's awaited frames
  (decision 0107 item 3), checked in the image and named offline from the ELF.
- `coro_frames` and `coro_inline_awaits` (linux-gcc and linux-clang): what a program
  without throw-trace's capture pays for the async frame header: in `coro_elide_test` the
  frames of the detached starter and of `when_all`'s children, with and without a result,
  no larger than with no header (`frames.json`), and no checking `await_suspend<P>` of
  `task` or `when_all` out of line in `coro_exception_test`. With `VTR_ASYNC_FRAMES`,
  `frames.py` reads the `-async` keys, whose sizes are the same: these frames have no
  header.
- `coro_off_test` (where the build has `VTR_ASYNC_FRAMES`): `coro_test.cpp`,
  `coro_exception_test.cpp` and `coro_elide_test.cpp` with coro's two sources compiled in,
  the macro undefined (29 cases), so the path without the full tier keeps running on
  Linux. `coro_off_frames` checks its frames against the keys without `-async`, and
  `coro_off_none` that none of the full tier's symbols (`vtr_async_`) is in it.

A false report: `tools/probe.py FILE --cxx gcc "--flags=-fsanitize=address,undefined"` may
say "store to null pointer" at `async_enter_left` or `async_leave`. The store is right.
GCC 14 tests the flags of the `add` that gives the thread-local's address, and GNU ld
makes that a `lea`, which sets none. Clang's UBSan reports nothing. GCC seems to know it as PR
112947, "Contradictory indications of extern __thread address NULL or not with UBSAN", a
duplicate of PR 95656: by its title, not read.

## Measurements

All on an Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned) with clang 20
optimized (linux-clang).

### 2026-12-07 and 2026-12-09

Fastest of 5 runs of `tools/bench/collect.py coro_bench`, at a 1-minute load average of
4.2 to 6.6 for the first row and 1.7 to 2.0 for the others: before and after the allocator
family, allocators passed by type, and a single-instance pool whose free does nothing.

| Benchmark | ns/op |
|---|---|
| create+await+destroy child task (heap frame, before decision 0040) | 23.9 |
| create+await+destroy child task (default pool frame) | 9.3 |
| create+await+destroy child task (single-instance pool) | 6.1 |

A single-instance frame costs one compare and a load to allocate and, freed, one load of
the trailer's tag (1: nothing to free) and no call; what remains of the 6.1 ns is the
coroutine itself. Before the free became a no-op the single-instance case was 11.0 (a
two-word trailer and an indirect call to a deallocate that cleared an in-use flag), and
11.4 through the type-erased handle before that.

### 2026-12-14, exceptions across `co_await`

Median of five runs at a 1-minute load average of 1.6 to 2.0 (provisional: the machine was
shared and the lock was taken at `--max-load 2.0`), before and after.

| Benchmark | before, ns/op | after, ns/op |
|---|---|---|
| chain of 8 awaits, the leaf returns | 152 | 228 |
| chain of 8 awaits, the leaf throws, caught at the top | (panics) | 23,135 |
| create+await+destroy child task (default pool frame) | 5.8 | 10.6 |
| create+await+destroy child task (fixed pool) | 5.8 | 9.9 |
| create+await+destroy child task (single-instance pool) | 5.8 | 7.5 |

Clang no longer elided an awaited task's frame into a caller whose `unhandled_exception`
returns, which every `task` then did
(`research/cxx-exceptions-rtti-noos/halo_probe.cpp`): the numbers before, 5.8 ns whatever
the allocator, are an elided frame. The chain, recursive and so never elided, pays the
rest: about 8 ns a frame for the handler's landing pad, the check before the result is
taken, and the release of the promise's `exception_ptr` on destruction. A throw through
eight frames costs 23 us with libgcc's unwinder, about 2.5 us a frame, one rethrow each.
`chain`'s frame grew from 56 to 64 bytes (the `exception_ptr`). `http_pipeline_bench`
slowed by 7 to 10% (sequential 479 to 513 ns, pipelined one coroutine 718 to 792, eight
coroutines 649 to 712), and `http::connection::one_request`'s Clang frame shrank from its
budgeted 5.9 KB to 4.2 KB as callees left it.

### 2026-12-14, `[[clang::coro_await_elidable]]`

`task` and `when_all` with the attribute against the commit before (`9ceffe29`): the saved
binaries of both alternated three times under `tools/perf/lock.py run --max-load 1.3`,
each run the median of five, the fastest run per benchmark kept. Provisional: the load
average was 1.14 at the start and 1.59 at the end.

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
so the allocator no longer matters. What remains over the 5.8 ns before exceptions crossed
`co_await` is the propagation itself. The recursive chain cannot be elided and does not
change. `http_pipeline_bench` gets back 4 to 6%, about half of what was lost.
