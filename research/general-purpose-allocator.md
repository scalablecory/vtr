# A general-purpose heap allocator for vtr

Status: research and a proposal, 2026-12-13. Nothing here is decided; the proposed design
is for the owner to accept, change or reject (the open questions are at the end).

- **Observed:** 2026-12-13. mimalloc v3.7.2, v2.5.5 and v1.15.5 (all 2026-11-30, the
  repository README); snmalloc `main` README and `docs/security/README.md` (the 0.6.0
  hardening report); tcmalloc `master` (pushed 2026-12-11), its design document; jemalloc
  5.4.0 (2026-09-17); rpmalloc 2.0.1 (2026-07-15), `develop` README; Hoard 3.2
  (2025-12-30); Mesh `master` (pushed 2026-11-25); mimalloc-bench `master` (pushed
  2026-11-26); LLVM 23.1.7 (Scudo); Chromium `main` (PartitionAlloc); glibc 2.39 (this
  machine, Ubuntu 2.39-0ubuntu8.13). vtr at commit `70318708`.
- **Sources:**
  - mimalloc: D. Leijen, B. Zorn, L. de Moura, "Mimalloc: Free List Sharding in Action",
    MSR-TR-2019-18 (2019), sections 2 and 3 (the three sharded free lists per page, the
    temporal cadence of the slow path); README, "Secure mode" and "Benchmarks"
    (<https://github.com/microsoft/mimalloc>).
  - snmalloc: P. Liétar et al., "snmalloc: A Message Passing Allocator", ISMM 2019,
    section 2 (batched remote deallocation, the 1 MiB send threshold, the temporal radix
    tree of 2^6 buckets, one atomic exchange per batch per destination, 64 bits of
    metadata per 64 KiB slab, large at 16 MiB and medium from 64 KiB); `snmalloc.pdf` in
    the repository; `docs/security/README.md` (hardening under 5% on a 72-core VM).
  - tcmalloc: design document <https://google.github.io/tcmalloc/design.html> (per-CPU
    front end over rseq, transfer cache, central free list, the hugepage-aware back end,
    60 to 80 size classes, the 2- or 3-level pagemap); A. H. Hunter et al., "Beyond
    malloc efficiency to fleet efficiency: a hugepage-aware memory allocator", OSDI 2021,
    abstract (7.7% more requests per second, 2.4% less RAM, 6% fewer TLB-miss stalls,
    26% less fragmentation waste); Z. Zhou et al., "Characterizing a Memory Allocator at
    Warehouse Scale", ASPLOS 2024, abstract (dynamic per-CPU cache sizing, topology-aware
    transfer cache, up to 8.1% throughput and 6.3% memory).
  - jemalloc: J. Evans, "A Scalable Concurrent malloc(3) Implementation for FreeBSD",
    BSDCan 2006 (arenas, thread caches); the repository archived 2025-06 and unarchived
    with Meta's post of 2026-03-02 ("Investing in infrastructure: Meta's renewed
    commitment to jemalloc", engineering.fb.com); 5.4.0 released 2026-09-17.
  - rpmalloc: README on `develop` (256 MiB span alignment, 64 KiB/1 MiB/4 MiB/16 MiB page
    types, per-page atomic deferred-free lists, one chain of frees to the same remote
    page handed over with one atomic operation, flushed on a different page, at 256 KiB,
    in the slow path or on collect; decommit after 250 ms).
  - Hoard: E. Berger, K. McKinley, R. Blumofe, P. Wilson, "Hoard: A Scalable Memory
    Allocator for Multithreaded Applications", ASPLOS 2000 (superblocks, bounded blowup).
  - Mesh: B. Powers, D. Tench, E. Berger, A. McGregor, "Mesh: Compacting Memory Management
    for C/C++ Applications", PLDI 2019 (arXiv:1902.04738, abstract: Firefox 16% and Redis
    39% less memory).
  - Scudo: <https://llvm.org/docs/ScudoHardenedAllocator.html> (primary and secondary,
    8-byte chunk header with a CRC32-based 16-bit checksum over a secret, optional
    quarantine, exclusive and shared TSD models, `release_to_os_interval_ms` default
    5000, default on Android and Fuchsia).
  - PartitionAlloc: `base/allocator/partition_allocator/PartitionAlloc.md` in Chromium
    (partitions, buckets, slot spans, 2 MiB super pages with guard partition pages,
    metadata out of line in the first partition page, byte-swapped free-list pointers
    with an encoded shadow, a thread cache in front of a locked central allocator).
  - LLFree: L. Wrenger, F. Rommel, A. Halbuer, C. Dietrich, D. Lohmann, "LLFree: Scalable
    and Optionally-Persistent Page-Frame Allocation", USENIX ATC 2023, abstract (lock-
    and log-free, up to 88% less time for concurrent 4 KiB and 98% for 2 MiB allocation
    against Linux's frame allocator).
  - N. van Kempen, E. Berger, "Reconsidering \"Reconsidering Custom Memory
    Allocation\"", arXiv:2605.17119 (2026-05, to appear at ISMM 2026), abstract: region
    allocators still win on bulk free and locality; per-class pools gain little over a
    modern general-purpose allocator.
  - mimalloc-bench: <https://github.com/daanx/mimalloc-bench> README (the workloads, the
    27 allocators it builds, time and RSS reported).
  - vtr: `libraries/core/allocators/README.md`, `include/vtr/allocators/pool.hpp`
    (lines 15 to 40: the default pool's per-CPU state and inbox),
    `libraries/core/core-cache/README.md`, decisions
    [0029](../design/decisions/0029-multicore-execution.md) (points 11 to 13) and
    [0040](../design/decisions/0040-allocator-family-and-frame-allocation.md)
    (Consequences), [plan/adhoc/coro-alloc.md](../plan/adhoc/coro-alloc.md).
- **Reproduced:** no. The machine's load was 25.1 (1-minute average, 8 hardware threads)
  at 10:56 on 2026-12-13, with other agents building, so nothing was measured; the
  numbers below are the sources' own or vtr's published ones
  (`libraries/core/allocators/README.md`, 2026-12-09). Claims about glibc ptmalloc
  (tcache from 2.26, safe-linking from 2.32, rseq registration from 2.35), Hoard's
  blowup bound, TLSF and the papers listed in "Other work" were not re-read this session
  and are leads in the sense of `register.md` until checked.

## 1. What vtr already has, and what a general heap would add

The allocator family (decision 0040) already covers the request paths: `default_pool`
gives every CPU (every thread, hosted) 40 size classes from 16 B to 32 KiB over that
CPU's arena chunks, with no atomic instruction on a local allocate or free and one
compare-and-swap onto the owner's inbox for a free on another CPU (`pool.hpp`). It
serves coroutine frames at 5.0 ns for an allocate and free of 256 B, and 34.5 ns per
block freed on another thread, merged and reused (README, 2026-12-09). Packet and
request buffers come from `pools` (`buffer_pool` leases, fixed capacity, 64-byte
aligned); `core-cache` gives bounded per-core spans with batched remote return through
`sync::mpsc_ring` (decision 0029, point 11). The protocol libraries allocate nothing:
TLS, HTTP/2 and QUIC work in caller-owned storage and pool buffers (their READMEs,
"Ownership, cancellation, allocation").

What none of these do, and what makes an allocator "general purpose":

1. **A free without the size.** Every family allocator needs the size and alignment given
   to `allocate`; `free(p)`, `std::pmr` code that loses the size, `realloc` and
   `malloc_usable_size` cannot use them.
2. **Returning memory.** Pool memory is never returned to pages; page runs are never
   split or merged; untracked pages are never freed (README, "Known hazards"). A
   long-running process with a burst of large or mixed allocations keeps its peak.
3. **Variable-size, long-lived objects at scale.** `free_list_heap` is first fit, 7.3 ns
   with 8 live blocks and 4.9 us behind 512 holes; it is for setup only.
4. **Large allocations** above 32 KiB served by something better than power-of-two page
   runs that never coalesce.
5. **Hardening** against heap corruption from code that parses untrusted input.

The owner prefers pools to a general heap, and the evidence agrees for the paths vtr
cares about: van Kempen and Berger (2026) confirm that region allocators (vtr's arenas)
still win by bulk free and locality, and that per-class pools gain little over a modern
general allocator. That second finding cuts both ways: vtr's pools are not slower than
mimalloc would be for frames, so there is no performance reason to replace them; and a
general heap would not be slower than a pool for code that is not on a hot path.

### Where a general-purpose allocator belongs, and where it does not

| Use | Belongs? | Why |
|---|---|---|
| Coroutine frames | No (keep `default_pool`, `single_instance_pool`) | Sizes known at compile time; core-affine (0029 point 4); the pool is already as fast as any malloc's fast path, and the single-instance pool (0.5 ns) is faster than any could be |
| Packet, request and TLS record buffers | No (keep `pools`) | Fixed capacity is the overload defence; leases carry ownership; exhaustion is reported, not grown |
| Per-request scratch | No (arenas) | Bulk free; the 2026 paper's locality result |
| Hosted builds: tests, tools, examples, the hosted M1 variants | Yes, optional | They already use glibc's malloc through libstdc++; a vtr heap is only worth linking if it measurably beats glibc, and it is the cheapest place to prove the allocator under real load |
| A `malloc` replacement on Linux (shim) | Yes, opt-in | The proving ground: the whole test suite and mimalloc-bench can run over it; never the default |
| `std::pmr::memory_resource` for third-party-shaped code | Yes | Code written for the standard containers (12d's `json` DOM, `web`, configuration, tools) gets a heap without `malloc`; `memory_resource_adapter` already exists |
| Opt-in native compositions with variable, long-lived state (a TLS session cache, a DNS cache, a JSON document, a scripting runtime) | Yes, per composition | Replaces `free_list_heap` where it fragments; bounded by its provider's region, so a composition still states its budget |
| The single-core constrained profile (Cortex-M, RV32) | No by default | Decision 0009 and the "no general-purpose heap" freestanding rule; selectable, never linked unless named |
| Interrupt handlers | No | Same as the default pool: not interrupt-safe, by design |

So the freestanding rule stands: no freestanding profile *requires* a general heap. The
heap is a library a composition may select, as the architecture draft already proposes
("independently selectable general-purpose heaps", `design/architecture.md` lines 221
and 474 to 478).

## 2. State of the art

### mimalloc (Microsoft Research; v3.7.2)
- **Structure.** Size-class pages (usually 64 KiB on 64-bit) inside larger aligned
  regions (segments in v1 and v2; v3 reworks this around arenas, usually 1 GiB, and adds
  first-class heaps usable from any thread). The page of a pointer is found by masking
  its address to the region alignment, so no global map is needed.
- **Free-list sharding.** Each page has its own free list (allocate pops it), a local
  free list (local frees push it; it is swapped in when the free list empties, so
  allocation never touches it), and an atomic thread-free list for other threads' frees.
  A remote free is one compare-and-swap on that page's list: contention is spread over
  thousands of pages rather than one per heap (TR section 2; README).
- **Fast path.** A pop from the page's free list found through a direct array of the
  small sizes: a handful of instructions, no atomics.
- **Slow path cadence.** Leaving the fast path happens at bounded intervals (when a
  page's list empties), and that is where deferred work runs: merging thread-free lists,
  freeing empty pages, purging. This "temporal cadence" is what makes a cooperative,
  single-threaded owner workable: no background thread is needed.
- **Memory return.** Empty pages are purged (decommitted or reset) after a delay
  (`purge_delay`); thread exit abandons segments, which other threads reclaim.
- **Metadata.** Page descriptors at the start of the segment, apart from the blocks;
  free-list links inside free blocks.
- **Hardening (`MI_SECURE`).** BASIC: guard pages around metadata, free lists encoded
  with per-page keys, double-free detection, randomized OS allocation addresses, a guard
  page after blocks above 80 KiB; CHECKED adds pointer validation in `mi_free`,
  randomized free-list order and delayed reuse. Cost "usually less than 5%" for BASIC,
  about 10% for the full mode (README; the two figures are for different levels). v3 adds
  experimental MTE and PAC.

### snmalloc (Microsoft Research)
- **Message passing.** Each allocator owns an MPSC queue. A free of another allocator's
  object is not pushed at once: it goes on a per-destination outgoing list kept in a
  "temporal radix tree" of 2^6 buckets indexed by the destination's address bits; when
  the outgoing total reaches a threshold (1 MiB in the paper), each bucket's list is
  posted with one atomic exchange, and a receiver forwards messages not meant for it to
  the next level (paper section 2). The cost is one atomic per batch, not per object;
  the price is memory held in the sender until the batch goes.
- **Structure and metadata.** 64 KiB slabs with a bump pointer and a free list in 64 bits
  of metadata per slab; medium objects from 64 KiB, large from 16 MiB (paper); current
  versions keep most metadata apart from the objects in a pagemap, behind guard pages.
- **Fast path.** "Two branches" for `malloc` on Linux with Clang (README).
- **Hardening.** Randomized placement, metadata out of band, an in-band free-list
  encoding that detects corruption, a bounds-checked `memcpy`, CHERI support; the 0.6.0
  report measures the checks at under 5% (`docs/security/README.md`).
- **Fit.** The message-passing model is the one decision 0029 chose (point 11): batch per
  destination, send when full or idle, the owner frees locally.

### tcmalloc (Google)
- **Front end.** Per-CPU caches (a slab of about 256 KiB per CPU, carved into per-class
  arrays of pointers) updated inside Linux restartable sequences: no lock and no atomic
  instruction, a preempted or migrated sequence restarts. A legacy per-thread mode
  remains (design document).
- **Middle.** A transfer cache per class (a mutex-protected array that moves batches
  between CPUs, the producer-consumer path) and a central free list of spans per class.
- **Back end.** The hugepage-aware allocator (Temeraire) packs allocations into 2 MiB
  hugepages to keep them intact for the TLB: fleet-wide 7.7% more requests per second,
  2.4% less RAM (OSDI 2021). The 2024 characterization added usage-based per-CPU cache
  sizing and a topology-aware transfer cache.
- **Metadata.** A 2- or 3-level radix pagemap from page to span and class.
- **Memory return.** The back end releases memory gradually (a release rate, driven by
  the application or a background thread).
- **Remote frees.** No ownership: a block freed on CPU B goes into B's cache and is
  reused there. Producer-consumer traffic flows through the transfer cache's mutex.
- **Hardening.** Little beyond sampling and guarded sampling (GWP-ASan-style).

### jemalloc (5.4.0)
- **Structure.** Several arenas (by default four per CPU), threads assigned round robin,
  each with bins of slabs for small classes and extents for large ones; a thread cache
  in front. Metadata in an `rtree` (radix) from address to extent.
- **Remote frees.** Into the freeing thread's cache, then flushed to the owning arena's
  bin under its lock: no ownership transfer protocol, a lock per batch.
- **Memory return.** Time-based decay: dirty pages purged along a smooth curve over
  `dirty_decay_ms` (10 s by default) and `muzzy_decay_ms`, optionally by a background
  thread. The best-studied answer to "when to return memory".
- **Status.** Archived 2025-06, revived by Meta 2026-03 with hugepage and AArch64 work.
- **Hardening.** Little (junk filling and redzones in debug builds).

### rpmalloc (2.0.1)
- Per-thread heaps owning pages of one class (64 KiB, 1 MiB, 4 MiB and 16 MiB page
  types for blocks up to 4 KiB, 32 KiB, 256 KiB and 2 MiB) inside 256 MiB-aligned spans;
  huge blocks mapped directly with a 32-entry cache.
- **Remote frees.** An atomic list on the owning page, and a sender-side chain: frees
  to the same remote page are linked and handed over with one atomic operation, the
  chain flushed when the next free goes to a different page, at 256 KiB, on the slow
  path or on collect. One chain at a time bounds what a sender holds.
- **Memory return.** Decommit after 250 ms; explicit trim and idle-reap calls.
- Public domain; small (one C file). A useful reference for size.

### Hoard (3.2)
- Per-thread heaps of superblocks with a global heap; a superblock that falls below an
  emptiness threshold moves to the global heap, which bounds blowup (memory held versus
  the program's live memory) by a constant factor. The first allocator to bound
  fragmentation under producer-consumer patterns; its global-heap lock is the cost.

### glibc ptmalloc (2.39 on this machine)
- Arenas with a mutex each (up to 8 per CPU on 64-bit), a per-thread tcache in front
  (from 2.26), boundary-tag chunks with an in-band header, bins and fastbins, `sbrk`
  top plus `mmap` above a threshold. A remote free goes to the owning arena under its
  lock. Fragmentation from in-band headers and per-arena heaps is well known; memory
  returns only from the top of each heap or through `malloc_trim`.
- **Hardening.** Safe-linking of single-linked lists (2.32), header sanity checks.
  In-band metadata is its weakness: most heap exploitation techniques target it.

### Scudo (LLVM 23)
- Primary (size-class regions, randomized block choice) and secondary (mapped with
  guard pages); an 8-byte header before each chunk with state, class, size and a 16-bit
  checksum (CRC32 over a secret, the address and the header); an optional quarantine
  against use-after-free; exclusive (TLS) or shared (a fixed pool) per-thread caches;
  MTE support. Release to the OS every 5 s by default. Android's default since 11.
- The model for a hardened mode that detects corruption without keeping all metadata
  out of band, at the price of a header per chunk.

### PartitionAlloc (Chromium)
- Partitions are separate address-space regions: a freed slot is reused only by its
  partition, so an overflow cannot reach another partition's objects (type isolation).
  2 MiB super pages, first and last partition pages guards, metadata in a page of its own
  in the middle of the first partition page; free-list pointers byte-swapped with an
  encoded shadow, so a partial overwrite faults. A thread cache over a locked central
  allocator. BackupRefPtr (MiraclePtr) adds a reference count against use-after-free.
- The model for isolating untrusted-input code in vtr: a separate heap instance per
  parser, not a mode switch.

### Mesh (PLDI 2019)
- Compaction without moving objects: two pages whose live objects do not overlap in
  offset are merged onto one physical page by remapping, found by randomized allocation
  and a probabilistic matching (Firefox 16% and Redis 39% less memory). Needs virtual
  memory remapping, so it applies to hosted builds and to native ones with a page-table
  API; out of scope for a first version.

### LLFree (ATC 2023)
- A page-frame allocator, not a malloc: lock-free bit fields per 2 MiB frame grouped in
  trees, with per-CPU reservation of a tree to keep cores apart and huge frames intact.
  The reference for replacing `page_heap`'s never-merging runs (the native back end).

### Other work (leads, not re-read)
- TLSF (Masmano, Ripoll, Crespo, Real, ECRTS 2004): O(1) good-fit for real-time
  systems, two-level bitmaps; a candidate for the constrained profile's variable-size
  heap instead of first fit.
- Mallacc (Kanev et al., ASPLOS 2017): measured that malloc takes a few percent of
  datacenter cycles and accelerated the size-class lookup in hardware.
- LLAMA (Maas et al., ASPLOS 2020): lifetime prediction to place objects for huge pages.
- DieHard and DieHarder (Berger, Zorn; PLDI 2006, CCS 2010), FreeGuard (CCS 2017),
  Guarder (USENIX Security 2018), SlimGuard (Middleware 2019), GrapheneOS
  hardened_malloc, isoalloc: the hardened family that mimalloc-bench also builds.

### Comparison

Fast-path figures are the structure of the path, not measured cycles on one machine.

| Allocator | Fast path | Remote free | Fragmentation and return | Metadata | Hardening |
|---|---|---|---|---|---|
| mimalloc | pop from the page's list; no atomic | one CAS on the page's thread-free list; owner merges on its slow path | per-page; empty pages purged after a delay; abandoned segments reclaimed | page descriptors at the region start, found by mask | secure modes: encoded lists, guards, randomization, double-free check (under 5 to 10%) |
| snmalloc | pop or bump in a 64 KiB slab; "two branches" | batched per destination, one exchange per batch, radix forwarding | per-slab; returned to the OS by the back end | pagemap, out of band, guarded | out-of-band metadata, encoded lists, randomization, CHERI (under 5%) |
| tcmalloc | per-CPU array pop inside rseq; no atomic, no lock | none: freed into the local CPU's cache; transfer cache (mutex) moves batches | hugepage-aware back end; gradual release | radix pagemap | sampling only |
| jemalloc | thread-cache pop | into the local tcache, flushed to the owner's bin under its lock | extents; time-based decay of dirty and muzzy pages | rtree, out of band | debug fills only |
| rpmalloc | pop from the page list in a thread heap | atomic list per page; sender chains frees to one page, one atomic per chain | page caches; decommit after 250 ms | span headers, found by mask | none to speak of |
| Hoard | per-thread superblock pop | to the owning superblock under its heap's lock | bounded blowup via a global heap | superblock headers | none |
| glibc ptmalloc | tcache pop | to the owning arena under its mutex | in-band chunks; trim at the top only | in-band headers | safe-linking, header checks |
| Scudo | per-thread cache pop plus header write and checksum | into the local cache; shared pools | regions released every 5 s | 8-byte header per chunk | checksummed headers, quarantine, randomization, MTE |
| PartitionAlloc | thread-cache pop | into the local cache; central allocator under a lock | slot spans decommitted | out of line per partition page | partitions, encoded and shadowed lists, guards, BackupRefPtr |
| Mesh | randomized pop | per-thread heaps, global lock for meshing | compaction by remapping pages | out of band | randomization |
| vtr `default_pool` (today) | pop from the CPU's class list; no atomic | one CAS onto the owner CPU's single inbox; owner takes all with one exchange | never returned | owner in the arena chunk header; no size lookup | none |
| vtr `core-cache` (today) | pop; no atomic | per-destination batch of 32 through a bounded MPSC ring; explicit flush and collect | per-core span, never shared | 16-byte header per block | double free panics |

## 3. How allocators are judged

### mimalloc-bench
The common yardstick: it builds 27 allocators (glibc, jemalloc, both tcmallocs,
mimalloc and its secure build, snmalloc, rpmalloc, Hoard, Mesh, Scudo, PartitionAlloc,
TBB, the hardened family) and runs them by `LD_PRELOAD` over:
- single-threaded programs: `cfrac`, `espresso`, `barnes`, `gs`, `lua`, `z3`,
  `glibc-simple`, `alloc-test1`, `malloc-large`;
- multi-threaded with local frees: `leanN`, `alloc-testN`, `glibc-thread`, `rptestN`,
  `cache-scratch` (passive false sharing), `cache-thrash`;
- **cross-thread frees**: `larsonN` and `larsonN-sized` (a server model, objects freed by
  other threads), `mstressN` (migration and thread churn), `xmalloc-testN` (100 threads
  only allocating, 100 only freeing), `sh8benchN`;
- an application: `redis` (requests per second);
- lifecycle: `mleak` (memory of exited threads), `rbstress`.

It reports time and peak RSS per workload. Its own published results are old (April 2019
on a 4-core Xeon; mimalloc's README shows 2021-01 on a 16-core Zen 3) and every allocator
has changed since; the README itself says so. Numbers must be taken on the same machine
and day.

### The metrics, and which matter to vtr

| Metric | What it catches | Weight for vtr |
|---|---|---|
| Throughput of local allocate and free (ns/op, small sizes) | fast-path length | Medium. Frames and buffers do not go through the general heap; the heap's users are off the request path |
| Tail latency (p99, p99.9 of one call) | purge, decommit, segment acquisition, lock waits on the slow path | **High.** On a cooperative core a 50 us `malloc` stalls every connection on that core. Purging must be bounded per call or run at the idle point |
| Peak RSS and RSS after a burst (blowup) | memory held after the live set shrinks | **High** for long-running appliances and the native profile, where the region is the budget |
| Fragmentation over time (live bytes / held bytes under churn) | size-class waste, page runs that never merge | High on native: a fixed region cannot grow |
| Scalability with threads | contention in shared structures | Low to medium: shared-nothing cores share nothing in the heap except remote-free lists |
| Producer-consumer cross-thread frees | the remote-free protocol, memory held in transit | Medium. vtr's own cross-core frees are rare by design (frames are core-affine, buffers return through their pool's queue); it matters most for the hosted shim under other people's code |
| Memory of exited threads (`mleak`) | heaps of dead threads | Medium (hosted only: executors do not exit; tool threads do) |
| Hardening cost and detection rate | the price of checks | Medium: only heaps that serve parsers enable them |

The vtr workloads that would touch a general heap: a TLS session cache (entries of a few
hundred bytes, long-lived, evicted by age), HTTP/2 and QPACK dynamic tables if a
composition chooses a heap over fixed tables, a JSON document (12d), DNS caches, the
hosted tools. All of them are core-affine or core-0 services. The network producer
pattern (RX on one core, freed on another) is the buffer pool's, not the heap's.

## 4. The fit with vtr's rules

- **Freestanding.** Pages come from a `memory_provider` (`provider.hpp`: `allocate(n,
  align)`, `deallocate(span, align)`, `page_size()`). The heap needs aligned regions (for
  the mask lookup), which the concept already takes. There is no TLS segment natively:
  the heap of the running core is `heaps[vtr_cpu_index()]`, the hook the default pool
  already uses; hosted it is a `thread_local` pointer (initial-exec model in the shim, so
  the lookup does not call `__tls_get_addr`, which may allocate).
- **Single core, no atomics.** The remote-free list is a member chosen at compile time,
  as `pool.hpp` does with `no_inbox`: with `VTR_ALLOC_MAX_CPUS` 1 (or a `local` sync
  policy) it is an empty type under `[[no_unique_address]]`, the owner check is
  `if constexpr` false, and no atomic instruction is emitted. The footprint gate checks
  the absence (no `lock`-prefixed instruction, no `__atomic_*` symbol) and the `sizeof`
  of the page descriptor.
- **Pay-for-use.** A separate target; hardening, purging and statistics are policy
  template parameters, never runtime flags. An image that does not name the heap links
  none of it (checked by footprint as today for `allocators_footprint`).
- **From scratch.** Written in vtr; mimalloc, snmalloc, rpmalloc and LLFree are read as
  references (all permissively licensed, MIT, MIT, public domain/MIT and MIT or
  similar; no code copied). The benchmark peers (mimalloc, jemalloc, tcmalloc, snmalloc
  built in `~/.local/opt` or from the system) and mimalloc-bench are third-party dev
  tools: they need a decision record (CLAUDE.md, "From scratch"), as decision 0089 did
  for the TLS test tools.
- **Three implementations of the memory provider.** Already met: `mmap_provider`
  (`allocators-hosted`), the UEFI and board page heaps (native), `faulty_provider`
  (`simulation`), sharing `testing/provider_contract.hpp`. The heap adds one optional
  operation, `decommit(span)` (hosted `madvise(MADV_DONTNEED)`; native a no-op or a
  return to the page heap; simulated, recorded and faultable). That extends the contract
  suite, so all three need it in the same change.
- **Existing pools and adapters.** The heap meets the family's `allocator` concept
  (sized `allocate`/`deallocate`, `allocate<Size, Align>()`), so `create<T>`,
  `std_allocator<T, A>`, `memory_resource_adapter<A>` (the `pmr` resource), `held_allocator`
  and coroutine frames (`coro`'s template argument) take it with no new adapter. It adds
  an unsized `deallocate(p)`, `usable_size(p)` and `reallocate`. Pools and arenas can
  take the heap as their `Source`, or keep their own providers.
- **The default pool.** The heap's small-class layer would be a second per-CPU
  size-class cache beside `default_pool` (and a third beside `core-cache`). That
  duplication is the biggest design question (open question 1).
- **Hardening for parsers.** vtr's parsers do not allocate (each README says so), so
  hardening protects code that does: the JSON DOM, tools, third-party-shaped code. The
  stronger tool is isolation, as PartitionAlloc does: a parser's heap is its own
  instance over its own region, so an overflow there cannot reach session keys in
  another. Checks are a policy: encoded free-list links keyed from the platform entropy
  source (the secrets rule: the key's config field has no default), double-free and
  foreign-pointer detection at free, optional guard pages between metadata and blocks
  where the provider can map them, randomized initial free-list order, and MTE on
  AArch64 later (QEMU `virt,mte=on`).
- **Testing.** See section 5.4.

## 5. Proposed design

Working name: `vtr::gheap` in `libraries/core/gheap/` (portable, header-only like the
family), and a Linux shim in `hal/linux/malloc-shim/` (it defines libc's symbols and uses
`mmap`, so it is HAL). Names are the owner's to change.

### 5.1 Layout
- **Segment**: an aligned region from the provider, 4 MiB hosted and on 64-bit native,
  configurable down to 256 KiB (Cortex-M: 64 KiB, matching the default pool's 16 KiB
  chunk scale). The segment header holds the owner heap's index, a generation, and an
  array of page descriptors; blocks start after it. `segment_of(p)` is a mask. In the
  hardened policy the header sits behind a guard page where the provider can protect
  pages, and the segment is checked against a per-heap bitmap of the segments it owns
  before its header is trusted (a pointer the heap never gave out panics, not corrupts).
- **Pages**: 64 KiB slices of a segment for small classes, holding one class each;
  medium classes take runs of pages. Page descriptor (target 32 bytes on 64-bit):
  `free` (allocate pops), `local_free` (local frees push; swapped in when `free` is
  empty), `thread_free` (remote frees; absent in single-core builds), `used` count,
  `capacity`, a bump index for blocks not yet carved (snmalloc's bump-then-free-list, so
  a new page costs no initialization), class index, flags.
- **Size classes**: reuse `allocators::buckets` (40 classes, 16 B to 32 KiB, alignment by
  the largest power of two dividing the class up to 64), so a frame and a heap block of
  one size land in the same class; extend with four classes per power of two from 32 KiB
  to 1 MiB (medium, page runs). Above half a segment, **large**: a segment of its own,
  rounded to the provider's page, with a small per-heap cache of recently freed large
  segments (rpmalloc keeps 32) to absorb churn.
- **Heap**: per core natively, per thread hosted. Holds per class a list of pages with
  free blocks, a direct array from small size (by 16 B) to its first page (mimalloc's
  `pages_free_direct`, so the fast path is one load, one pop, one store), the segments it
  owns, and its purge queue.

### 5.2 Remote frees: recommendation
Two candidates:

- **A. Per-page thread-free lists (mimalloc).** One CAS per remote free on the page's
  list; the owner merges a page's list when it needs that page, at no cost to the others.
  No flush, no idle hook, nothing held in transit; contention spread over pages. Works
  for any thread, including foreign threads under the `malloc` shim that never reach an
  idle point.
- **B. Batched message queues (snmalloc; decision 0029 point 11; `core-cache`).** No
  atomic per object, one exchange per batch per destination; but memory sits in the
  sender until the batch fills or the sender reaches its idle point, a bounded queue
  needs a full policy, and a thread that never idles (a foreign thread under the shim)
  needs a flush it never calls.

**Recommendation: A, with rpmalloc's sender-side chain.** The freeing core keeps one
pending chain of blocks for one remote page and hands it over with one CAS when the next
remote free goes to a different page, when the chain reaches a bound (for example 64
blocks), when the core enters the allocation slow path, or at `collect()` (which the
executor calls at its idle point, as 0029 asks). That gets B's one-atomic-per-batch for
bursts (a peer freeing a run of a connection's objects), holds at most one chain per
core, needs no bounded ring and no full policy, and degrades to plain A for scattered
frees. Rationale specific to vtr: cross-core frees are rare by design here (frames are
core-affine, buffers return through their pool), so the remote path should be simple and
hold nothing, rather than optimized for xmalloc-style floods; and the shim must serve
threads that are not executors. A differs from decision 0029 point 11 (batches through an
MPSC remote-return queue): accepting it means amending 0029 for the general heap, or
recording why the heap differs (open question 3). `core-cache` stays the bounded,
batched option 0029 describes.

The owner-side protocol: the owner swaps a page's `thread_free` to null with one exchange
(acquire) when its local lists are empty, and walks it into `local_free`; a page whose
`used` reaches zero after a merge is retired. A remote free that finds the page owned by
an abandoned heap (hosted thread exit) still pushes; the adopting thread merges.
Teardown follows 0029 point 12: stop producers, collect, then free.

### 5.3 Returning memory
- A page whose `used` drops to zero returns to its segment's free pages; a segment with
  no used page goes on the heap's purge queue with a timestamp.
- Purging is **driven by the owner, at bounded cost**: the slow path and `collect()` purge
  at most N pages per call whose delay has passed (default 1 s hosted, like rpmalloc's
  250 ms to jemalloc's 10 s range; configurable), by `provider.decommit` and finally
  `provider.deallocate` of whole segments. No background thread (there is none natively,
  and the shim must not start one). This bounds the tail latency the cooperative cores
  care about.
- Native: segments return to the platform page heap, which today never merges runs;
  the matching back-end item is a page-frame allocator that coalesces (a buddy or
  LLFree-style bit-field trees). Hosted: `mmap`/`munmap` plus `MADV_DONTNEED`, at huge-page
  granularity where huge pages are in use (5.3a).

### 5.3a Huge pages (the owner, 2026-12-13)
The owner wants huge pages used on CPUs that support them. That moves huge-page
awareness from "later, on a measured need" into the core design:
- **Native, already true for the identity map.** x86-64 maps RAM with 1 GiB pages (the
  HAL panics without `pdpe1gb`, `hal/x86_64/src/machine.cpp`) and AArch64 with 1 GiB and
  2 MiB blocks (`hal/aarch64/include/vtr/aarch64/page_tables.hpp`). The heap's job there
  is not to break them: guard pages and decommit split a huge mapping into 4 KiB ones
  (`split` in `machine.cpp`, with no TLB shootdown to other cores). So natively the
  hardened policy uses canaries and the segment bitmap instead of guard pages, and
  decommit returns segments to the page allocator without changing mappings. Cortex-M
  and RV32 have no paging, so this does not apply.
- **The provider reports its page sizes.** The memory-provider contract gains a query for
  the sizes it can back (4 KiB, 2 MiB, 1 GiB) and an allocation flag asking for a huge
  backing; all three providers implement it, the simulated one with faults (a huge
  request refused, falling back).
- **Segments are huge-page sized and aligned**: 2 MiB on x86-64 and AArch64 with 4 KiB
  granules, so one segment is one TLB entry (the 4 MiB in 5.1 becomes 2 MiB, or a whole
  number of huge pages). Large allocations of 2 MiB or more are rounded to huge pages.
- **Hosted Linux.** Detection at run time: `/sys/kernel/mm/transparent_hugepage/enabled`
  and `/proc/meminfo` `Hugepagesize`, `HugePages_Free`. Segments are reserved 2 MiB
  aligned and given `madvise(MADV_HUGEPAGE)`; an opt-in uses `MAP_HUGETLB` from the
  reserved pool (and 1 GiB pages where the pool has them), falling back to THP and then
  4 KiB pages when a request fails, never failing the allocation for want of huge pages.
- **Memory return keeps huge pages whole** (tcmalloc's Temeraire): the heap fills the
  fullest segments first so empty ones appear, returns whole huge pages, and returns
  part of one (breaking it) only under a configured memory limit. The bench records
  `AnonHugePages` and TLB misses (`perf stat -e dTLB-load-misses`) beside RSS.
- **Tests.** The provider contract on each page size; a hosted test that asks for THP
  and reads `/proc/self/smaps` to see it granted (a `SKIP` where the kernel has THP off);
  a native test that the identity map's huge entries are still huge after heap churn
  with the hardened policy.

### 5.4 Hosted: thread-local, not rseq
- **Thread-local heaps** (mimalloc, rpmalloc, the default pool today): a heap per thread,
  abandoned at exit and adopted by the next thread with its pending remote frees (the
  default pool's mechanism, already tested). vtr's executors are pinned threads, so for
  them a thread heap is a per-CPU heap.
- **Per-CPU over rseq** (tcmalloc): fewer caches when threads outnumber CPUs, but every
  operation must fit a restartable sequence ending in one store, ownership by CPU breaks
  the "page owned by a heap" model (a thread migrates mid-operation), and glibc 2.35 and
  later already registers rseq for every thread, so a shim must use glibc's area
  (`__rseq_offset`), not its own. Its gain is for thread-oversubscribed servers, not the
  thread-per-core model. **Deferred**; revisit only if the shim is used for such code
  and a benchmark shows the per-thread memory matters.

### 5.5 API
- `gheap::heap<Provider, Sync = per_build, Hardening = none, Purge = timed>`, one owner;
  `gheap::system()` the per-core (per-thread hosted) singleton over the platform pages.
- The family concept: `allocate(size, align)`, `deallocate(p, size, align)`,
  `allocate<S, A>()`; plus `deallocate(p)`, `usable_size(p)`, `reallocate(p, n, align)`,
  `collect()` (merge remote frees, flush the pending chain, purge a bounded amount),
  `stats()`.
- `std::pmr`: `allocators::memory_resource_adapter<gheap::system_type>`, as existing.
- Typed: `allocators::create<T>(heap, args...)` and `destroy`, as existing.
- **Linux shim** (`hal/linux/malloc-shim`, a separate shared and static library, never
  linked by default): `malloc`, `free`, `calloc`, `realloc`, `aligned_alloc`,
  `posix_memalign`, `memalign`, `valloc`, `pvalloc`, `malloc_usable_size`, and the
  replaceable `operator new`/`delete` forms (sized and aligned). Needs: lazy
  initialization before `main` with constinit state, `fork` safety (`pthread_atfork`:
  the child keeps only the forking thread's heap), the initial-exec TLS model, and
  refusing to be loaded twice. It is a test and benchmark vehicle first.

### 5.6 Verification
- **Differential fuzzing** (`vtr_fuzz` target `gheap_fuzz`, seed corpus in the commit):
  an op stream (allocate size/alignment, free, sized free, realloc, free on another
  simulated core, collect, purge, provider failure) run against the heap and a reference
  model (a map of live ranges with their fill patterns). Checked after each op: no
  overlap, alignment, `usable_size` at least the request, contents preserved across
  realloc, every byte returned at teardown (the recording provider). Against glibc only
  the observable semantics are compared (null on failure, realloc copying), never
  addresses.
- **Resource failures**: `faulty_provider` fails segment, decommit and large allocations
  at every point; each must return null and leave the heap consistent (plan/rules.md,
  "What implemented means").
- **Concurrency**: TSan (linux-tsan, threaded tests at small sizes) on producer-consumer,
  abandonment and adoption, the pending chain; the thread-free protocol under `sync`'s
  bounded model checker (`libraries/core/sync/tests/model.hpp`: every schedule with up to
  3 preemptions, a TSO mode for fences), which needs the heap's atomics to be a policy
  as `sync`'s are; QEMU `-smp 4` native runs.
- **Hardening tests**: a double free, a foreign pointer, a corrupted free-list link and an
  overflow into the next block must each panic (named tests, each proven with
  `tools/mutate.py`).
- **Real load**: the hosted test suite once with the shim preloaded (a last-line item,
  not every run), and mimalloc-bench over the shim.
- **Footprint**: the single-core build has no atomic instruction and no thread-free
  member; an image that does not select the heap is byte-identical.

### 5.7 Benchmarks it ships with
`vtr_benchmark` `gheap_bench`, compared on the same machine, the same day and under the
machine lock (`tools/perf/lock.py`, as `research/benchmarks/m2.md`) against glibc 2.39,
mimalloc (latest v3, built in `~/.local/opt`), and the system `libtcmalloc_minimal`,
recorded in the README and a `research/benchmarks/` page:
1. allocate and free, one size (16, 256, 4096 B), local: ns/op;
2. random sizes from a Pareto distribution to 1 KiB (alloc-test's), local;
3. producer-consumer: one core allocates, another frees (xmalloc-like), and the
   larson server model; ns per block and memory held in transit;
4. tail latency: p99 and p99.9 of single calls over a churn workload that purges;
5. RSS after a burst: allocate 1 GiB in mixed sizes, free 90%, collect, measure;
6. frame churn: `default_pool` versus the heap as a coroutine's frame allocator (input
   to open question 1);
7. mimalloc-bench's `larsonN`, `mstressN`, `xmalloc-testN`, `cfrac`, `espresso`,
   `alloc-testN`, `mleak` through the shim.

### 5.8 Work items

| Item | Size | Notes |
|---|---|---|
| Decision record: the general heap's place, remote-free protocol (amending 0029 point 11 or not), hardening policy | S | proposed, for the owner |
| Decision record: benchmark peers and mimalloc-bench as dev tools | S | like 0089 |
| `decommit` in `memory_provider` and its contract suite, all three providers | S | hosted, native, simulated together |
| Segments, pages, small and medium classes, local fast path, single-core profile | M | footprint gate for no atomics |
| Remote frees: per-page thread-free lists, the sender chain, abandonment and adoption | M | TSan, model or exhaustive interleavings |
| Large allocations and the large-segment cache | S | |
| Purging at bounded cost from the slow path and `collect()` | S | tail-latency benchmark |
| Hardening policy: encoded links keyed from entropy, double-free and foreign-pointer checks, guard pages where possible, randomized order | M | named panic tests |
| Differential fuzz target with the reference model | M | seed corpus in the same commit |
| `gheap_bench` and the same-machine comparison page | M | needs a quiet machine |
| Linux `malloc` shim, test suite under it, mimalloc-bench run | M | last-line item |
| Native back end: a coalescing page-frame allocator (buddy or LLFree-style) replacing never-merging runs | L | affects every native image; its own review |
| Executor integration: `collect()` at the idle point in multicore compositions | S | |
| Possibly re-base `default_pool` on the heap's class layer | M | only if open question 1 says so |
| Huge pages (5.3a): provider page-size query and huge flag in all three providers; 2 MiB segments; hosted THP and `MAP_HUGETLB` with fallback; huge-page-preserving return; native policy that never splits the identity map | M | the owner's requirement, 2026-12-13 |
| Later: MTE tagging on AArch64; rseq per-CPU mode | L each | each only on a measured need |

About 4 to 6 weeks of agent work for everything but the L items. Phase: none of it gates
M5, and the libraries need none of it. It fits as a phase of its own after M5, or
inside 12b (operability and hardening) since its main gains are memory return and
hardening, with the `pmr` resource in place before 12d's `json` and `web` need one.
Where it goes is the owner's decision.

### 5.9 Risks
- **Duplication**: a third per-CPU size-class cache beside `default_pool` and
  `core-cache`, with three remote-free protocols to keep correct. Mitigation: open
  question 1.
- **Lock-free correctness**: the thread-free protocol, abandonment and adoption are where
  allocators have had their bugs (mimalloc's issue tracker has years of them). TSan plus
  a model plus fuzzing before any composition uses it.
- **Native page back end**: the gains in memory return depend on a page allocator that
  coalesces; without it segments return to runs that never merge.
- **The shim**: init ordering, `fork`, `dlsym` recursion and glibc internals
  (`__libc_memalign` users) make a `malloc` replacement easy to get subtly wrong; keep it
  a test and benchmark vehicle, never a default.
- **Benchmarks on a shared machine**: allocator comparisons swing with load and cache
  pollution; a published comparison needs the machine lock and the load recorded.
- **Pay-for-use regressions**: a policy parameter that leaks a field or an atomic into the
  single-core build. The footprint gate is the defence and must be written first.
- **Scope**: "world-class" invites rseq, meshing and MTE work with no vtr user; each
  stays behind a measured need. Huge pages are in scope (5.3a).
- **Huge pages against hardening and return**: guard pages and partial decommit break
  huge mappings, and a hosted THP request can silently fall back to 4 KiB pages. The
  native policy avoids splitting; the hosted test reads `smaps` to see what it got.

## 6. Open questions for the owner

Answered 2026-12-13: the owner delegated these to Claude, requiring only huge pages
(5.3a) and implementation before hardware work. The answers are in
[phase 13i](../plan/phase-13i-general-heap.md): beside `default_pool` (re-basing decided
by the frame-churn benchmark); the shim, for testing only; per-page remote lists,
amending 0029 point 11 for this heap; hardened by default; a phase of its own after M5,
with the coalescing page allocator in it.

1. **One per-CPU size-class layer or two?** Build the heap beside `default_pool` (frames
   keep their pool, the heap serves unsized and variable-size use), or make the heap's
   class layer the default pool (one design; frames gain memory return; a free must then
   find its page, which costs a mask and a load more than today)? Benchmark 6 informs it.
2. **Is the `malloc` shim wanted at all**, given that the hosted builds are content with
   glibc and the shim is the riskiest piece? Without it the heap is a `pmr` and family
   allocator only.
3. **Remote frees**: accept per-page lists with a sender chain for the general heap,
   amending decision 0029 point 11 for it, or require 0029's batched MPSC queues
   (snmalloc's model) everywhere?
4. **Hardening by default?** The checked policy (encoded links, double-free and
   foreign-pointer checks, a few percent by mimalloc's and snmalloc's figures) as the
   default with `none` opt-in, or the reverse?
5. **Where it goes**: a phase of its own after M5, or 12b; and whether the native
   coalescing page allocator (an L item affecting every native image) is part of it.
