# buffer

Status: experimental (0.1.0). Freestanding, header-only, no allocation. Decision 0012.

## Public API
- `vtr/buffer/lease.hpp`: `vtr::lease` (exclusive owned storage with active region,
  headroom and tailroom; 40 bytes), `static_storage<N>`, `dma_mapper` hook.
- `vtr/buffer/shared.hpp`: `share<Counter>(lease&&)`, `local_slice` / `shared_slice`
  (16 bytes), `local_count`, `atomic_count`.
- `vtr/buffer/chain.hpp`: `chain<Slice, N>` (bounded segment list with find/copy/consume),
  `io_vector<N>`.
- Example: `examples/buffer_example.cpp`. Benchmarks: `benchmarks/buffer_bench.cpp`.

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
