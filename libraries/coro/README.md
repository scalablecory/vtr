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

## Ownership and lifetime
A task owns its frame until awaited to completion or destroyed. Destroying a task that is
suspended inside an I/O operation abandons that operation; the operation keeps its buffer
until terminal completion (see `async-io`). Coroutine lambdas with captures are not used.

## Cancellation
Not built into the task: cancellation is passed explicitly as a `vtr::io::cancel_token` to
the operations that support it.

## Pay-for-use
Header-only. No global state, no atomics. Example and benchmark: `benchmarks/coro_bench.cpp`.
