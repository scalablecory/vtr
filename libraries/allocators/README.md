# allocators

Status: experimental (0.1.0). Freestanding, header-only. Decision 0014.

- `vtr/allocators/provider.hpp`: `memory_provider` concept, `alloc_error`,
  `span_provider` (regions from one fixed span).
- `vtr/allocators/arena.hpp`: bump arena with mark/rewind.
- `vtr/allocators/heap.hpp`: `heap` interface for independent heaps; `free_list_heap`.
- `vtr/allocators/testing/provider_contract.hpp`: contract suite for providers.

Hosted provider: `allocators-hosted` (`mmap_provider`). Native provider: the x86-64 UEFI
platform. Simulated provider with fault injection: `simulation` (`faulty_provider`).

## Ownership
Providers and heaps never track ownership beyond their own bookkeeping; freeing memory the
heap did not allocate, or freeing twice, panics (block tags).

## Concurrency
Single core. Heap topology (per-core, per-node) is phase 7.
