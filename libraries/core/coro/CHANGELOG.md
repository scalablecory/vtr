# Changelog: coro

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- Without memory for a frame or for `callback`'s table the program ends (decision 0295). A
  coroutine's call, `start`, `when_all` and `callback` throw no `out_of_space` for it,
  `make_detached` never returns a null handle, and `start_detached` is always true. A
  frame that finds no slot in `fixed_frames`, or is too large for one, ends the program
  too. Only an allocator with a limit (`alloc::can_refuse`) still makes the coroutine's
  call throw. The hazard "A refused frame throws from the coroutine's call" becomes "A
  frame for which there is no memory ends the program". The example `coro_refusals` is
  gone.

- In a hosted program a `std::bad_alloc` that leaves a coroutine ends the program there.
  It is not kept for who awaits, and no `on_failure` hook sees it (decision 0295).

- New: `when_all` of a `std::vector` of tasks (`vtr/coro/when_all_range.hpp`), for a
  number that is known only when the program runs. The results come in a vector with the
  same allocator; a failure is treated as in the older `when_all`. In an image, a
  `std::span` of tasks that return nothing.

- With `VTR_ASYNC_FRAMES`, the promise's wrapper around an awaiter whose `await_suspend`
  may throw keeps the awaiting frame current while it runs and gives the core back after
  it returns, so a throw there walks from that frame; one that cannot throw leaves first,
  as before.
  Usage guide unchanged: no call or output a guide shows changed.

- New: the full tier of the async frame chain (decision 0107 items 4 and 5), with the
  build-wide option `VTR_ASYNC_FRAMES` (`cmake/vtr.cmake`): on by default for the 64-bit
  images and in the Linux development presets, off by default for every other hosted
  build and the 32-bit boards, which may turn it on. Each core (each
  thread on Linux) knows its running frame (`vtr_async_current`), which a frame enters
  when it is resumed and leaves when it suspends: in the promise's `await_transform`,
  which wraps every awaiter but a task's, and in a task's own await. A task's await
  records in the awaited frame where its caller waits (`site`, from `vtr_async_await`, a
  call of its own), which the walk gives for that caller. The header is two words larger
  with it (16 to 32 bytes on 64-bit), and a frame grows by 16 to 80 bytes (`coro_cost`).
  Off, coro and every image are byte for byte what they were.
- An awaiter whose answer must not be dropped declares `warns_dropped_result` (sync's do):
  with the option, the promise's wrapper around it then warns about `co_await x;` too, as
  the awaiter itself does without the option.
  Usage guide unchanged: the marker is for awaiter writers, whom the README tells.
- Usage guide: `coro_cost`'s numbers are those with the option on, and the guide says so.
- New tests: `coro_off_test`, `coro_off_frames` and `coro_off_none` keep coro without the
  option running in the builds that have it.
- Known hazard (README):
  Clang can fold two awaits of one task type in one function into one call.
  That call then has no line.
- Changed: assigning to a `task` stores the new one before it destroys the old, as
  `std::unique_ptr` does. What the old one's locals do as they go is the program's code:
  it may look at the variable, or assign to it, and found a task there that was half gone.
- Fixed: the same as the variable goes. A local that assigned to its own task's variable
  destroyed the frame a second time.
- Fixed: `task<T>` with a T aligned to more than two pointers. On Windows a fresh one said
  that it was done; elsewhere it could not wait for another task.
- Changed: what `vtr::callback` returns is awaited where it is written,
  `co_await vtr::callback(...)`. Kept in a variable and awaited there it does not compile:
  its coroutine could go on while it was being destroyed. In GCC's debug build a frame
  that waits so is 8 or 16 bytes larger; in Clang's optimized one it is as it was.
- Fixed: a task with static lifetime that waits for a `callback` when the program ends
  takes its question back, as any other does. The thread's table of waits goes before it.
- Fixed: a coroutine destroyed while it waited for a task that somebody else had made left
  that task running, and its end resumed freed memory. An await takes the task now, so it
  is destroyed with the coroutine that waits for it.
- Changed: `co_await std::move(t)` frees `t`'s frame, with its parameters and whatever
  they hold, at the end of that statement, and leaves `t` empty. Before, the frame lived
  until `t` went out of scope. For `co_await f()` nothing changes.
- Changed: `co_await w`, where `w` is a `wrapper<task<T>>` that converts to its task and
  is an awaiter too, awaits the task, where it called the wrapper's own functions.
- `task_awaiter` is one word, where it was two.
- `vtr::start(shop, shop.order(), handler)` takes the frame around the task from where the
  member coroutines of `shop` have theirs, its `coroutine_frame_allocator()`: the memory
  is named once, in the class. `detached.hpp` says what a task that is given up by hand
  must not wait for.
- An exception that leaves a detached task is printed with its trace before the panic, in
  a program that calls `throw_trace::print_uncaught` (decision 0257). Others are as they
  were, but for a null pointer and a test of it on Windows, in the function that panics.
  Usage guide unchanged: the call is throw-trace's, whose guide shows it.
- `co_await vtr::callback<int>([&](auto done) { shop.ask(done); })` waits for anything that
  calls back, without an awaiter of the program's own and without an allocation (decision
  0252). `done.fail(...)` is thrown from the await, and so is what making the answer throws;
  a second or a late call does nothing.
  Known hazard (README): A `done` belongs to the thread that awaits.
- `vtr::start(task, handler)` starts a task that nobody waits for: what it throws goes to
  the handler, and a refused frame is thrown, as the task's own is.
  `start(std::allocator_arg, frames, ...)` takes the frame around the task from `frames`.
  `start_detached` stays for what starts tasks itself.
- `vtr::fixed_frames<3, 512>`: memory of a fixed size for coroutines, with `largest()` to
  choose it by.
- The guide's programs use the three. The awaiter, the hook and the slots that a program
  had to write itself are gone from them.
- `co_await when_all(price(shop), in_stock(shop))` gives what the tasks returned, a
  `std::tuple` in their order, with `vtr::nothing` for one that returns none (decision
  0252). They no longer write into variables of the caller's. When none returns anything
  the await gives nothing, as before, with the same code and frames. Tasks with results
  keep them now, 16 bytes a wrapper frame more, also where a caller drops them.
- `when_all(std::allocator_arg, frames, ...)` takes the frames around the tasks from
  `frames`.
- `join.hpp`: what such calls are built from, for the executor's.
- Destroying a coroutine that waits in a `when_all` destroys the children that have not
  ended, as destroying one that awaits a single task does. It was an assertion that ended
  the program, so a coroutine could be given up or not depending on where it waited. No
  frame grows.
- Fix: a `when_all` whose second or later wrapper frame was refused leaked the wrappers
  made before it, with their tasks. They are freed in the unwinding.
- An object after `std::allocator_arg`, or from `coroutine_frame_allocator()`, that is no
  `alloc::allocator` is a compile error that names what it lacks (breaking for code that
  passed one: it was ignored, and the frame came from the default pool). An `alloc::arena`
  is such an object: it holds no frames (decision 0040, the amendment). So is a
  `coroutine_frame_allocator()` that is private, takes arguments or has constraints that
  are not met. Known hazard (README):
  A private `coroutine_frame_allocator()` in a final class is not seen.
- A usage guide, `USAGE.md`, and its examples, whose tests compare what they print:
  `coro_example` (rewritten: a page that waits for two answers at once), `coro_cost` (frame
  bytes and allocations, held for GCC and for Clang), `coro_memory`, `coro_errors`,
  `coro_page_test` and `coro_refusals`.
- The README's claim of fixed frame pools is gone: there are none. `tests/README.md` has
  what each test covers and the older measurements.
- New: `task_awaiter.hpp`, a task as an awaiter, which the I/O concepts ask a device's
  operations to be (used by `sd` and by `usb`'s mass storage).

- Builds and passes its tests on Windows (decision 0210). There the panic for an exception
  that escapes a detached task names the exception's type only when it derives from
  `std::exception`, as every vtr kind does. `walk_awaiters` ends at any source file's no-op
  coroutine, of which each has its own there.

- A refused frame no longer panics (decision 0124): `frame_allocate` throws
  `out_of_space` (`no_space`) from the coroutine's call, and `frame_try_allocate` returns
  null. The detached starter takes its frame without a throw: `make_detached` returns a
  null handle and `start_detached` returns `bool`, false when the starter's frame was
  refused (the task destroyed unstarted). `counting_frames` can refuse frames
  (`refuse_after`, `refusals`, `refused`). The hazard "A frame the pages cannot hold
  panics" becomes "A refused frame throws from the coroutine's call".

- A group child (dns's race children) can do without the async frame header (decision
  0107 items 1 and 2): `async_linked`, an empty first base that lets a promise await a
  vtr task, `async_end_tag`, a link that ends the walk, and `vtr_coro_store_exception`,
  the boundary's code under a second name that throw-trace's capture does not wrap.
- A `when_all` child no longer carries the async frame header (decision 0107 items 1 and
  2): its promise holds only the link to the `when_all`'s state, the state's address plus
  `async_join_tag`, where the header's continuation would be, and the walk takes the
  parent from a tagged link's state (`async_join`). The child awaits its task through
  `child_awaiter`, which moves the task's exception into the state instead of rethrowing
  it, so the child's body cannot throw (its `unhandled_exception` panics). A program
  without throw-trace's capture gets the child's frame back to its size before the
  header, with less code than then. `coro_example` gains a `when_all`, and `coro_frames`
  budgets the child's frame.
- A detached starter no longer carries the async frame header (decision 0107 item 1):
  its promise holds the task's frame where the header's continuation would be, the walk
  stops at a continuation leading back to the frame it came from, and `make_detached`
  hands the task to the promise instead of to `run_detached`. A program without
  throw-trace's capture gets its starter frame and code back to their size before the
  header. `task`'s and `when_all`'s checking `await_suspend<P>` are always inline, so GCC
  at `-Og` emits no forwarder per caller type.
- `fixed_frame_pool` and `frame_pool_set` are removed (decision 0113 item 9): frames come
  from the default pool, whose per-CPU buckets grow from the pages and give chunks back,
  unless a caller passes an allocator. `vtr::testing::counting_frames` gains `in_use()`,
  `high_water`, `largest` and `aligned_requests`, for the tests that counted frames
  through a set. `frame.hpp` no longer includes `<algorithm>`. The fixed pool's benchmark
  and its rows in the README's benchmarks are removed. The hazard "Fallback hides
  exhaustion" becomes "A frame the pages cannot hold panics".
- The async frame header (decision 0107 items 1 to 3, `vtr/coro/async_frame.hpp`):
  every promise (`task`'s, `when_all`'s children, the detached starter) derives first
  from `vtr::async_frame`, which holds the continuation and the stored exception;
  `task` and `when_all` refuse at compile time to be awaited from a coroutine whose
  promise does not. Every `unhandled_exception` calls the `extern "C"`
  `vtr_coro_keep_exception`, coro's first source file (`src/async_frame.cpp`), which
  throw-trace's capture wraps. A `when_all` child's frame and a detached starter's grow
  by two words.
- Clang elides an awaited task's frame again (decision 0096 item 5): `task` and
  `when_all`'s awaiter are `[[clang::coro_await_elidable]]` (`VTR_CORO_AWAIT_ELIDABLE`)
  and `when_all`'s children `coro_await_elidable_argument`, so a call awaited at once
  (`co_await f()`, `co_await when_all(f(), g())`) takes no frame of its own under an
  optimizing Clang 20, as before exceptions crossed `co_await`. GCC ignores the
  attributes. Contract: a task awaited at once must not outlive the await (the task
  type guarantees it). New `vtr/coro/testing/counting_frames.hpp` and
  `coro_elide_test`, which fail when elision is lost. New known hazards:
  "Elision depends on the attribute";
  "An elided callee is part of its caller's frame for the caller's whole life".
- Exceptions cross `co_await` (decision 0096 item 5; breaking: an exception that left a
  task panicked): a `task`'s promise keeps what its body lets escape and the await
  rethrows it; `when_all` waits for every child and rethrows the first child's
  exception; a detached task's goes to the new `detached_hook::on_failure`, or panics
  with the task's name and type. `start_detached` and `make_detached` take an optional
  name and are `noexcept`. Each promise holds an `exception_ptr` (one pointer). New
  known hazard: "Held exceptions fill a small pool" (four slots per core on no-OS).
- `frame.hpp` no longer includes `<memory>` (it pulled `<ostream>` and `<format>` into
  every coroutine user, about a second of compile each); a file that used `<memory>`
  through it includes it itself (breaking for such files only).
- Frames from any allocator of the family (decision 0040), its type a template argument:
  `std::allocator_arg, A&` first, or a member coroutine's `coroutine_frame_allocator()`
  (`frame_allocator_owner`). A frame with no allocator comes from `alloc::default_pool`,
  not from the platform's `vtr_frame_allocate` hooks, which are removed (breaking).
- Type-erased frame storage is removed (breaking): `frame_resource`,
  `frame_resource_owner`, `coroutine_frame_resource()` and `use_frames`.
  `fixed_frame_pool` and `frame_pool_set` are allocators of the family; a set's fallback
  is always the default pool. Added `frame_allocator_source`, `frame_allocator_owner`,
  `default_frames`.
- Frames are aligned naturally (their size rounded up to a power of two, 16 to 64
  bytes); `fixed_frame_pool` blocks are aligned naturally for their size (any size
  holding a pointer).
- Known hazards (README): a stateful allocator must outlive its frames; fallback hides
  exhaustion (now into the default pool).

## 0.4.0 (2026-12-09, milestone M2)

- Preview: meets the [M2 definition](../../../plan/milestones.md#m2-definition); the M1c definition still holds. Moved to `libraries/core/` (decision 0024).
- Known hazards (README): frame sizes depend on the compiler; fallback hides exhaustion.

## 0.3.0 (2026-12-08, milestone M1c)

- Preview: meets the [M1c definition](../../../plan/milestones.md#m1c-definition) (M1, hardened).

- `frame_resource_owner` and `use_frames`: member coroutines of a class naming a resource, or free coroutines taking `use_frames` first, allocate their frames from it with no allocator argument.
- `frame_pool_set<Pools...>`: size classes of `fixed_frame_pool`s with a counted fallback; `fixed_frame_pool::owns`, `block_count`.
- Fix: a `when_all` that was never awaited leaked its children's frames and the tasks they held; it now frees them. Destroying the awaiter while its children still run asserts (they would resume a freed parent). The awaiter is no longer copyable.

## 0.2.0 (2026-12-07, milestone M1b)

- Preview: meets the M1b release criteria ([milestones](../../../plan/milestones.md#m1b-definition)): standalone build, tests on GCC, Clang and ASan, example, benchmark, README, footprint gate.

## 0.1.0 (2026-12-06, milestone M1)

- First version, on the M1 path.
