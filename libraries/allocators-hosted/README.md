# allocators-hosted

Status: experimental (0.1.0). Linux only.

`vtr::alloc::mmap_provider` (`vtr/allocators_hosted/mmap_provider.hpp`): the Linux memory
provider, anonymous private mappings with any power-of-two alignment, passing the provider
contract of `allocators`. It is the hosted counterpart of the span provider a bare-metal
platform builds from the firmware memory map. Separate from `allocators` so freestanding
consumers never link OS code. Example: `examples/mmap_example.cpp`.

Untrusted input: none
Footprint gate: `allocators-hosted_footprint`

## Ownership, cancellation, allocation

Each `allocate` maps a region (over-mapping and trimming for alignments above the page
size) that belongs to the caller until `deallocate` unmaps it; the provider only counts
mapped bytes. Failure is `alloc_error::out_of_memory`, never an exception. A system
call per allocation: meant for coarse regions (pools, arenas), not per-object use. Not
cancellable; single owner.

## Not supported

- Huge pages, NUMA placement, locked (`mlock`) memory.
- Platforms other than Linux.

## Verification

- `tests/mmap_provider_test.cpp`: the provider contract
  (`vtr/allocators/testing/provider_contract.hpp`) and large alignments.

## Benchmarks

2026-12-07, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), clang 20
optimized (linux-clang), fastest of 5 runs at a 1-minute load average of 4.2 to 6.6 (the
machine is shared). Reproduce with `tools/bench/collect.py mmap_bench`.

| Benchmark | ns/op |
|---|---|
| map and unmap 64 KiB | 4653 |
