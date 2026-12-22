# Phase 13i: a general-purpose heap

A high-performance, multi-threaded, general-purpose heap (working name `vtr::gheap`,
`libraries/core/gheap/`), designed in
[research/general-purpose-allocator.md](../research/general-purpose-allocator.md).
Added on 2026-12-13 at the owner's request. The owner's terms: huge pages are used where
the CPU supports them (section 5.3a), the design choices are Claude's, and it is
implemented before any hardware work (phase 15). It is part of M8, before the Raspberry
Pi drivers so that none is written twice (`plan/milestones.md`, "The milestones after
M4"); it runs after 13j's E1 to E8 and `web`'s routing.
12d's `json` does not wait for its `pmr` resource: `json` allocates nothing, and the
binding reads into the request's arena (the owner, 2026-12-14;
`plan/reviews/2026-12-14-plan-reorganization.md`, question 2).

The heap is the no-OS images' general-purpose allocator (the owner, 2026-12-13): no-OS
code may use it where a heap is the right tool, and the "no general-purpose heap" rule
for freestanding profiles is retired by this phase's decision record. Pools and arenas
stay preferred where performance calls for them: the request path, per-connection and
per-packet state, coroutine frames on hot paths, and anything an interrupt touches.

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
6. **The heap in no-OS images** (the owner's direction):
   - Global `operator new`/`delete` and `malloc`/`free` route to the heap in no-OS
     images, so standard containers, `std::function`, `std::string` and the like work
     there.
   - The heap is linked only when something uses it (strict pay-for-use). An image that
     allocates nothing carries none of it, and its footprint gate proves that.
   - Allocation failure follows phase 13j's taxonomy. `new` throws `std::bad_alloc` once
     exceptions are on. Code that can wait or degrade uses a non-throwing form.
   - Interrupt handlers never allocate.
   - The rule for choosing is performance and determinism: the heap where a size or
     lifetime is irregular or rare, a pool or arena where it is per-request, per-packet,
     per-connection or hot.

## Items
- [x] Decision record: the heap's design and decisions 1 to 6, amending decision 0029
      point 11, is `design/decisions/0205-general-heap.md`. Decision 6's choosing rule is
      in `.claude/rules/code.md`; `CLAUDE.md` ("Freestanding profiles") and
      `plan/rules.md` ("Library obligations") name the heap beside the page heap and the
      pools, and `ARCHITECTURE.md` no longer excludes it from images. The `new-library`
      gates held no such wording.
- [ ] No-OS wiring: global `operator new`/`delete` and `malloc`/`free` on every no-OS
      preset. A footprint gate shows an image that allocates nothing carries no heap.
      A test runs a standard container in a QEMU image on each architecture.
- [x] Memory-provider contract: `alloc::paging_provider` (`allocators`' `paging.hpp`) adds
      `decommit(span)`, a page-size query and a huge-backing request, implemented by
      `mmap_provider` and the opt-in `hugetlb_provider`, by `mapped_provider` over a no-OS
      platform's `memory()` or the system pages (its decommit keeps the pages and says so,
      decision 0205 item 11), and by `faulty_provider` (a refused huge request, a refused
      decommit), all under one `paging_contract`. `paging_qemu`, `a64_paging_qemu` and
      `kernel_paging_*_qemu` run it on the native maps and check the page tables;
      `hello_web` is +0 bytes on kvm-x86_64 and qemu-aarch64.
  - [ ] untested: a real reserved pool (`MAP_HUGETLB` granted, 2 MiB and 1 GiB). The tests
        script the kernel's side; it needs a machine with `nr_hugepages` set (root).
  - [ ] The no-OS platforms promise 4 KiB and 2 MiB pages only. A 1 GiB mapping exists
        where a region covers a whole gibibyte, but nothing asks for one, and on x86-64 a
        device range mapped inside it breaks it up.
- [ ] Footprint gate first: the single-core build carries no atomic, no remote list and
      no owner check; the hardened policy adds no field to `none`.
  - [x] For the page, the component's first code (`libraries/core/gheap/`, `block_page`):
        `gheap_page_footprint` holds the single-core, unhardened page and its allocate and
        free to the size of the same written by hand, on both compilers and five no-OS
        presets; each cost, planted, fails it (`tests/mutations.json`).
  - [ ] For the heap, when it exists: the segment header's owner field and the pointer
        lookup of a free, the heap object, the size-class path, and an image of
        kvm-x86_64-1core that uses the heap with no atomic instruction from it. The page
        gate cannot show these.
  - [ ] RV32: `footprint.py`'s atomic check does not know RISC-V's instructions (`amo*`,
        `lr`, `sc`), so the gate is not registered on qemu-riscv32.
  - [x] `gheap_bench`'s first numbers for the page are in the component's README: 1.5 ns for
        an allocate and a free on one core unhardened, 1.8 hardened, 4.0 freed by another
        heap (2026-12-22, a quiet machine).
- [ ] The heap: 2 MiB segments aligned to the huge page (smaller, configurable, on
      Cortex-M and RV32), 64 KiB pages, the `allocators::buckets` small classes plus
      medium classes to 1 MiB, large blocks in their own segments with a small cache,
      per-core heaps natively and thread-local heaps hosted with adoption of a dead
      thread's heap.
  - [ ] Adoption changes a segment's owner while other threads compare it: `heap_id` in
        the segment is atomic in the concurrent build and absent in the single-core one.
  - [ ] A member that only ever holds null in the single-core build still costs its
        store: the footprint gate's reference takes the same form as the code.
- [ ] Remote frees (decision 3), with `sync`'s bounded model checker on the protocol and
      TSan.
  - [ ] `remote_list::push` takes one block; the sender's chain (0205 item 3) needs a
        push of a first and a last link, the last encoded against the head.
  - [ ] `used()` falls only when the owner takes the list, on an allocate with both own
        lists empty: retiring pages needs a call that takes it at other times.
- [ ] Huge pages (research 5.3a): hosted THP (`MADV_HUGEPAGE`) and opt-in `MAP_HUGETLB`
      (2 MiB and 1 GiB) with fallback; huge-page-preserving memory return; a hosted test
      reading `/proc/self/smaps`; a native test that the identity map's huge entries
      survive heap churn.
  - [ ] `mmap_provider::page_sizes` and `allocate_huge` read `/sys` at each call: read
        once.
- [ ] Memory return: bounded purge from the slow path and `collect()` at the executor's
      idle point; no background thread.
  - [ ] Natively `decommit` returns false: the purge does not count those bytes as
        returned, nor tries them again on each pass. Under sanitizers the system pages
        give whole runs only, and a request over ASan's limit aborts instead of failing.
- [ ] API: the allocator-family concept plus unsized free, `usable_size`, `reallocate`;
      the `pmr` resource through `memory_resource_adapter`; `create<T>`.
- [ ] Pools and arenas that grow (the owner, 2026-12-15: "pools shouldn't really grow up
      to any ceiling, they should be essentially unlimited until the system runs out of
      memory"): `pools::object_pool`, `pools::buffer_pool` and the request arenas take
      more memory from the heap when empty, with no ceiling of their own, and give idle
      memory back at the executor's idle point (`collect()`). Exhaustion of the heap is
      the only limit; memory use is bounded by the protocol and server limits that govern
      the work (connections, streams, header and body sizes, windows), never by a pool's
      size (`plan/rules.md`, "Pools do not limit; protocol limits do"). The fixed form,
      over memory the caller gives, stays for images without a heap and for what an
      interrupt touches. Pay-for-use: a pool over fixed memory links none of the growth
      (a footprint gate). Then every fixed per-protocol cache sized to a guess moves onto
      them, HTTP/2's frame cache first (12g (c)).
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
