# buffer

Status: preview (0.4.0). Freestanding, header-only, no allocation. Decision 0012.

Untrusted input: none
Footprint gate: `buffer_footprint`

## Public API
- `vtr/buffer/lease.hpp`: `vtr::lease` (exclusive owned storage with active region,
  headroom and tailroom; 40 bytes), `static_storage<N>`. Device addresses for a lease
  are `machine::dma_domain`'s (decision 0039), not this library's.
- `vtr/buffer/shared.hpp`: `share<Counter>(lease&&)`, `local_slice` / `shared_slice`
  (16 bytes), `local_count`, `atomic_count`.
- `vtr/buffer/chain.hpp`: `chain<Slice, N>` (bounded segment list with find/copy/consume),
  `io_vector<N>`.
- Example: `examples/buffer_example.cpp`.

## Ownership and lifetime
A lease owns its storage until destroyed, `reset()` or `detach()`ed; destruction calls the
release function supplied by the storage's owner (pool, allocator). `share()` consumes the
lease; the storage is released when the last slice goes. Spans from `bytes()` borrow and
are invalid after the lease or slice is released.

## Cancellation
Not applicable.

## Locality and concurrency
Leases and `local_slice` are single-owner, single-core. `shared_slice` may be copied across
cores (atomic count); the bytes it views are immutable.

## Pay-for-use
Header-only; the atomic counter is only instantiated when `shared_slice` is used. Sizes
asserted in `tests/buffer_test.cpp`.

## Limits and frames
Sizes, offsets and capacities are 32-bit: a lease or slice covers at most 4 GiB − 1
bytes (`lease::borrow` asserts it). A `chain<Slice, N>` and an `io_vector<N>` hold N
segments inline. No coroutines, no frames, no allocation.

## Known hazards
- **Borrowed spans outlive nothing.** `bytes()`, `spare()` and slice views are invalid
  once the lease or slice is released, moved or shared; nothing detects a use after
  that (ASan does, in the tests).

## Not supported

- Growing a lease or slice (capacity is fixed by its storage).
- Scatter-gather beyond `chain`'s bound N; zero-copy into user-space from the kernel.
- Mutable shared slices (shared bytes are immutable by design).

## Verification

- `tests/buffer_test.cpp`: lease regions, prepend and release; borrowed leases never
  release; shared slices keep storage alive until the last one; atomic slices across
  copies; chain find, copy and consume; io_vector bounds; type sizes asserted.
- "share needs only the control block's size of headroom, and panics short of it":
  `share()` with headroom exactly `sizeof(shared_control)` keeps the payload, and one
  byte less panics (in a child process). Mutations (`tools/mutate.py`), both killed: the
  assertion raised to `share_headroom`, and the assertion removed.

## Benchmarks

2026-12-07, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), clang 20
optimized (linux-clang), fastest of 5 runs at a 1-minute load average of 4.2 to 6.6 (the
machine is shared). Reproduce with `tools/bench/collect.py buffer_bench`.

| Benchmark | ns/op |
|---|---|
| lease create+prepend+destroy | 0.4 |
| local slice copy+destroy | 4.3 |
