# allocators tests

The evidence behind the Verification summary in `../README.md`.

## allocators_test

`tests/allocators_test.cpp`: the span and region providers against the provider contract
(`vtr/allocators/testing/provider_contract.hpp`, also run by `allocators-hosted` and the
simulated faulty provider), whose cases include 64 rounds of freeing the older of two
chunks first and a run of four chunks returned chunk by chunk; the span provider's free
list (a chunk freed out of order served first, a run from the bump though a chunk is
free, the chunks an alignment skips reused), its bump lowered over the chunks freed
below it, its span trimmed to chunk boundaries, and a chunk returned to its own region;
span arena mark and rewind, a randomized heap workload that
must coalesce back to one block, over-aligned requests refused.

## allocator_family_test

`tests/family_test.cpp`, also under linux-asan and linux-tsan.

- Every size's bucket.
- The page heap's orders, reuse, alignment, exhaustion, and four threads allocating and
  freeing runs (no page handed out twice); its aligned runs and recycled gaps.
- Arenas' chunks, lone chunks, out of memory, aligned chunks naming their owner, and four
  threads allocating at once (no byte handed out twice, every chunk returned).
- Bucket pools; the default pool's reuse at both bucket paths, a block freed on another
  thread merged by allocation and by `collect()`, a thread's state adopted with its inbox
  by the next thread, allocation in a thread-local destructor after the pool's exit hook,
  and four threads trading blocks.
- The single-instance pool's reuse (run-time and compile-time sizes), growth, failure and
  recovery, natural block alignment (a block taken for a small explicit alignment still
  natural for its size) and realignment, one block at a time through the alignment
  sweep.
- The standard and pmr adapters, over-aligned types included.
- Every allocator against sizes 1 to 40000 at alignments natural, 1 to 64 KiB (each block
  aligned, none overlapping, each freed with its size and alignment, which a recording
  source checks); natural alignment keeping small blocks inside one cache line; the
  compile-time and run-time forms picking the same bucket; `create`/`destroy`.
