# pools

Status: experimental (0.1.0). Freestanding, header-only.

- `vtr/pools/buffer_pool.hpp`: `buffer_pool` over caller memory (or `fixed_buffer_pool<Size,
  Count>` with inline storage). `try_acquire(headroom)` returns a lease or an empty lease
  when exhausted. Statistics: reserved, live, cached bytes, high water, failures.
- `vtr/pools/object_pool.hpp`: `object_pool<T, N>` with `create`/`destroy` or move-only
  `pool_ptr<T>` handles.

## Ownership
A lease or `pool_ptr` returns its slot on destruction. Releasing a buffer that is not
leased, or a pointer the pool does not own, panics (checked ownership transitions). The
pool must outlive every lease it issued (asserted on destruction).

## Locality and concurrency
Single core, no synchronization. Per-core caches and remote frees are phase 7.

## Allocation
None after construction; capacity is fixed. Exhaustion is reported, never fatal.
