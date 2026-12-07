# coro

Status: experimental (0.1.0).

The coroutine task type shared by every library that exposes coroutine APIs, with no
scheduler (decision 0013).

- `vtr::task<T>`: lazy, move-only, one pointer in size. Awaiting it transfers control
  symmetrically; completion resumes the awaiter. Destroying an unstarted or completed task
  frees its frame.
- `vtr::frame_resource`, `vtr::fixed_frame_pool<Size, Count>`: frame allocation policy.
  Pass `std::allocator_arg, resource` as the first coroutine parameters to allocate the
  frame from a resource; otherwise frames use `::operator new` (hosted) or the platform's
  `vtr_frame_allocate` (freestanding). Each frame carries an 8-byte trailer naming its
  resource. Allocation failure panics.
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
Header-only. No global state, no atomics. Example: `examples/coro_example.cpp`.

## Not supported

- Generators and async generators (no `co_yield`).
- Cancellation built into tasks (passed explicitly, above).
- Exceptions in coroutines (freestanding profiles build without them; an unhandled
  exception path is a panic).

## Verification

- `tests/coro_test.cpp`: nested tasks with symmetric transfer, lazy start and external
  resumption, destroying an unstarted task, the fixed frame pool bounding frame storage,
  `when_all`.
- The executor, sync and every coroutine API's tests run on it; asan and tsan presets.

## Benchmarks

2026-12-07, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), clang 20
optimized (linux-clang), fastest of 5 runs at a 1-minute load average of 4.2 to 6.6 (the
machine is shared). Reproduce with `tools/bench/collect.py coro_bench`.

| Benchmark | ns/op |
|---|---|
| create+await+destroy child task (heap frame) | 23.9 |
| create+await+destroy child task (fixed pool) | 9.5 |
