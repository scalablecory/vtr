# Phase 13i: a general-purpose heap

A high-performance, multi-threaded, general-purpose heap (working name `vtr::gheap`,
`libraries/core/gheap/`), designed in
[research/general-purpose-allocator.md](../research/general-purpose-allocator.md).
Added on 2026-12-13 at the owner's request. The owner's terms: huge pages are used where
the CPU supports them (section 5.3a), the design choices are Claude's, and it is
implemented before any hardware work (phase 15). It does not gate M5; it runs after M5,
and its `pmr` resource lands before phase 12d's `json` and `web` need one.

The pools, arenas and `default_pool` stay on the request path, and no freestanding
profile requires the heap: the "no general-purpose heap" rule for freestanding profiles
stands. The heap is an opt-in library.

## Decisions (Claude, under the owner's delegation, 2026-12-13)
1. The heap is built beside `default_pool`, not under it. Whether `default_pool` is later
   re-based on the heap's size-class layer is decided by the frame-churn benchmark
   (item "Benchmarks"), not before.
2. The Linux `malloc` shim is built, as a test and benchmark vehicle only, never a
   default, and last.
3. Remote frees use mimalloc-style per-page lists with rpmalloc's sender chain. This
   amends decision 0029 point 11 for this heap only; `core-cache` keeps its batched
   queues.
4. The hardened policy (encoded links keyed from entropy, double-free and foreign-pointer
   checks) is the default; `none` is the opt-in. Natively it uses canaries, not guard
   pages, so huge mappings stay whole.
5. The native coalescing page-frame allocator is part of this phase, as its last item.

## Items
- [ ] Decision record: the heap's design and decisions 1 to 5, amending decision 0029
      point 11 (the next free number; `- Governs:` the new directories).
- [ ] Memory-provider contract: `decommit(span)`, a page-size query (4 KiB, 2 MiB,
      1 GiB) and a huge-backing request, in all three providers (`mmap_provider`, the
      native page heaps, `faulty_provider` with a refused huge request), with the
      contract suite extended.
- [ ] Footprint gate first: the single-core build carries no atomic, no remote list and
      no owner check; the hardened policy adds no field to `none`.
- [ ] The heap: 2 MiB segments aligned to the huge page (smaller, configurable, on
      Cortex-M and RV32), 64 KiB pages, the `allocators::buckets` small classes plus
      medium classes to 1 MiB, large blocks in their own segments with a small cache,
      per-core heaps natively and thread-local heaps hosted with adoption of a dead
      thread's heap.
- [ ] Remote frees (decision 3), with `sync`'s bounded model checker on the protocol and
      TSan.
- [ ] Huge pages (research 5.3a): hosted THP (`MADV_HUGEPAGE`) and opt-in `MAP_HUGETLB`
      (2 MiB and 1 GiB) with fallback; huge-page-preserving memory return; a hosted test
      reading `/proc/self/smaps`; a native test that the identity map's huge entries
      survive heap churn.
- [ ] Memory return: bounded purge from the slow path and `collect()` at the executor's
      idle point; no background thread.
- [ ] API: the allocator-family concept plus unsized free, `usable_size`, `reallocate`;
      the `pmr` resource through `memory_resource_adapter`; `create<T>`.
- [ ] Hardening policy (decision 4), with a named panic test for each check.
- [ ] Differential fuzz target against a model of live ranges, with a seed corpus, and
      every failure point of the fault-injecting provider.
- [ ] Benchmarks: `gheap_bench` against glibc, mimalloc and tcmalloc on a quiet machine
      (local ns/op, Pareto sizes, producer-consumer, p99 and p99.9, memory after a burst,
      huge-page use and dTLB misses, frame churn against `default_pool`), numbers in the
      README.
- [ ] Linux `malloc` shim (`hal/linux/malloc-shim`, decision 2): fork-safe,
      initial-exec TLS; the hosted test suite and a mimalloc-bench subset run under it.
- [ ] Native coalescing page-frame allocator (buddy or LLFree-style) replacing
      `page_heap`'s never-merging runs (decision 5); its own adversarial review.
- [ ] Adversarial review of the phase.
