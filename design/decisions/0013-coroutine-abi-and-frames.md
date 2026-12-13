# 0013: Coroutine ABI and frame policy (first cut)

- Status: accepted (first cut; freestanding policy confirmed in phase 2). The default
  frame source and the trailer are extended by 0040 (accepted 2026-12-10):
  frames default to the per-CPU bucketed pool, not `vtr_frame_allocate`.
- Date: 2026-12-06
- Phase: 1
- Governs: `libraries/core/coro/`, `libraries/io/executor/`

## Decision
- One task type, `vtr::task<T>` in library `coro`: lazy, move-only, one pointer, symmetric
  transfer to the awaiter on completion, no scheduler, no exceptions (an escaping exception
  panics). `when_all` and detached start live in `coro` too because they need no scheduler.
- Frame allocation: the promise's `operator new` uses, in order, an explicit
  `std::allocator_arg, frame_resource&` leading argument; otherwise the profile default
  (`::operator new` hosted, `vtr_frame_allocate` freestanding, supplied by the platform).
  Each frame has an 8-byte trailer recording its resource so one `operator delete` serves
  all. `fixed_frame_pool<Size, Count>` gives bounded, heap-free frame storage.
- Frame allocation failure panics. Bounded systems size frame storage for the worst case;
  `get_return_object_on_allocation_failure` was rejected because every awaiting site would
  need an error path for "task never existed".
- Cancellation is not part of the task; it is an explicit token on operations.

## Consequences
- 8 bytes per frame for the trailer, accepted for uniform deallocation.
- Coroutine lambdas with captures are banned by review rule and clang-tidy
  (`cppcoreguidelines-avoid-capturing-lambda-coroutines`).
