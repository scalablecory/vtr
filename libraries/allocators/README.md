# allocators

Status: preview (0.2.0). Freestanding, header-only. Decision 0014.

- `vtr/allocators/provider.hpp`: `memory_provider` concept, `alloc_error`,
  `span_provider` (regions from one fixed span), `region_provider<N>` (from up to N spans,
  first fit in the order added; nothing spans two).
- `vtr/allocators/arena.hpp`: bump arena with mark/rewind.
- `vtr/allocators/heap.hpp`: `heap` interface for independent heaps; `free_list_heap`.
- `vtr/allocators/testing/provider_contract.hpp`: contract suite for providers.
- Example: `examples/allocators_example.cpp`.

Hosted provider: `allocators-hosted` (`mmap_provider`). Native provider: the x86-64 UEFI
platform. Simulated provider with fault injection: `simulation` (`faulty_provider`).

Untrusted input: none
Footprint gate: `allocators_footprint`

## Ownership
Providers and heaps never track ownership beyond their own bookkeeping; freeing memory the
heap did not allocate, or freeing twice, panics (block tags).

## Concurrency
Single core. Heap topology (per-core, per-node) is phase 7.

## Not supported

- Per-core or per-NUMA-node heaps and remote frees (phase 7).
- Thread-safe allocation; returning memory to a provider from a heap (heaps keep their
  region for life).
- Allocation sizes or alignments beyond what one region holds (no growth).

## Verification

- `tests/allocators_test.cpp`: the span provider against the provider contract
  (`vtr/allocators/testing/provider_contract.hpp`, also run by `allocators-hosted` and
  the simulated faulty provider), arena mark and rewind, a randomized heap workload that
  must coalesce back to one block, over-aligned requests refused.

## Benchmarks

2026-12-07, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), clang 20
optimized (linux-clang), fastest of 5 runs at a 1-minute load average of 4.2 to 6.6 (the
machine is shared). Reproduce with `tools/bench/collect.py allocators_bench`.

| Benchmark | ns/op |
|---|---|
| free_list_heap alloc+free 256 B (8 live) | 7.3 |
