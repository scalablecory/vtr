# pools

Status: experimental (0.1.0). Freestanding, header-only.

- `vtr/pools/buffer_pool.hpp`: `buffer_pool` over caller memory (or `fixed_buffer_pool<Size,
  Count>` with inline storage). `try_acquire(headroom)` returns a lease or an empty lease
  when exhausted. Statistics: reserved, live, cached bytes, high water, failures.
- `vtr/pools/object_pool.hpp`: `object_pool<T, N>` with `create`/`destroy` or move-only
  `pool_ptr<T>` handles.
- Example: `examples/pools_example.cpp`.

Untrusted input: none
Footprint gate: `pools_footprint`

## Ownership
A lease or `pool_ptr` returns its slot on destruction. Releasing a buffer that is not
leased, or a pointer the pool does not own, panics (checked ownership transitions). The
pool must outlive every lease it issued (asserted on destruction).

## Locality and concurrency
Single core, no synchronization. Per-core caches and remote frees are phase 7.

## Allocation
None after construction; capacity is fixed. Exhaustion is reported, never fatal.

## Not supported

- Per-core caches and remote frees (phase 7).
- Growing a pool after construction; variable-sized buffers within one pool (use pools of
  different sizes).

## Verification

- `tests/pools_test.cpp`: exhaustion, reuse and accounting; leases moving without double
  release; the object pool's bound and handles.
- The web app's exhaustion test (`m1_sim_exhaustion`) empties pools under load and checks
  recovery.

## Benchmarks

2026-12-07, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), clang 20
optimized (linux-clang), fastest of 5 runs at a 1-minute load average of 4.2 to 6.6 (the
machine is shared). Reproduce with `tools/bench/collect.py pools_bench`.

| Benchmark | ns/op |
|---|---|
| buffer acquire+release | 16.5 |
