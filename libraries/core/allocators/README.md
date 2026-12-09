# allocators

Status: preview (0.3.0). Freestanding, header-only. Decision 0014.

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
Single core. Per-core caches over a node's region, with cross-core frees batched back to
their owner, are the `core-cache` library (decision 0029).

## Limits and frames
- Fixed limits: a `region_provider<N>` holds up to N spans (an allocation never spans
  two); the heap's blocks are multiples of 16 bytes (`granule`) with a tag header; an
  arena holds its span. Everything comes from memory a provider was given.
- No coroutines, no frames.

## Known hazards
- **The free-list heap fragments.** It is first fit, so a long run of mixed sizes can
  leave a request failing with enough memory free in pieces. Request paths take no heap
  memory (phase 6c section 5 showed it); the heap is for setup and long-lived objects.
- **Single core.** No locking: using a heap from an interrupt handler or a second core
  corrupts it (per-core caches: `core-cache`).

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
| free_list_heap alloc+free 256 B behind 512 small holes (2026-12-08, load about 2) | 4935 |

First fit and address-ordered free both walk the free list: about 10 ns per free block
passed. The heap is kept off request paths rather than made O(1): on the UEFI platform it
backs only coroutine frames that fit no size class, and the web app's performance run
(`tools/perf/ab.py`, `perf_test.py`) fails if any frame fell back to it after its
heaviest load (wrk at 24 connections, 64 MiB chargen and discard). A size-class/TLSF heap
is phase 7.
