# Phase 13i: a general-purpose heap

*Milestone numbers below are the ones before 2026-12-28:
[old and new](done/README.md#the-milestones-old-numbers).*

A high-performance, multi-threaded, general-purpose heap (working name `vtr::gheap`,
`libraries/core/gheap/`), designed in
[research/general-purpose-allocator.md](../research/general-purpose-allocator.md).
The owner's terms (2026-12-13): huge pages are used where the CPU supports them (section
5.3a), the design choices are Claude's, and it is implemented before any hardware work
(phase 15). The heap is there; what is open below is what it still lacks.

**Reached when** every item below is done, or closed by the lead with its reason, and the
phase's review has nothing open.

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
   amends decision 0029 point 11 for this heap only.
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
  - [ ] What the benchmark's shop used and could not have in an image, as any web program
        would: `<string>`, `<vector>`, `<list>`, `<unordered_map>`, `<map>`, `<bitset>`,
        `<format>`, `<charconv>`, `<system_error>`, and `when_all` over a vector of tasks.
        libstdc++ refuses these headers in a freestanding build, so `operator new` alone
        does not bring them.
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
- [x] Footprint gate first: the single-core build carries no atomic, no remote list and
      no owner check; the hardened policy adds no field to `none`.
  - [x] For the page, the component's first code (`libraries/core/gheap/`, `block_page`):
        `gheap_page_footprint` holds the single-core, unhardened page and its allocate and
        free to the size of the same written by hand, on both compilers and five no-OS
        presets; each cost, planted, fails it (`tests/mutations.json`).
  - [x] For the heap: `gheap_heap_footprint` (the segment header, the pointer lookup of a
        free, the heap object and the size-class path against the same written by hand) and
        `gheap_single_core_footprint` (a kvm-x86_64-1core image that uses the heap has no
        atomic instruction from it).
  - [x] RV32: `footprint.py`'s atomic check knows RISC-V's instructions (`amo*`, `lr`,
        `sc`), and both gates run on qemu-riscv32.
  - [x] `gheap_bench`'s first numbers for the page are in the component's README: 1.5 ns for
        an allocate and a free on one core unhardened, 1.8 hardened, 4.0 freed by another
        heap (2026-12-22, a quiet machine).
- [x] The heap: 2 MiB segments aligned to the huge page (smaller, configurable, on
      Cortex-M and RV32), 64 KiB pages, the `allocators::buckets` small classes plus
      medium classes to 1 MiB, large blocks in their own segments with a small cache,
      per-core heaps natively and thread-local heaps hosted with adoption of a dead
      thread's heap (`system_heap`, and `hal/linux/gheap-linux` for Linux's threads).
  - [x] Adoption never changes a segment's owner: a heap is abandoned and adopted whole
        (0205 item 16), so the owner field needs no atomic.
  - [x] A member that only ever holds null in the single-core build still costs its
        store: the footprint gate's reference takes the same form as the code.
  - [x] The heap's own numbers, from `gheap_linux_bench` on a quiet machine: 4.7 ns for 64
        bytes and their free, 5.5 with the size, 17.4 for 4 KiB, 79.6 for 100 KiB.
  - [x] With `hardened`, a free with the size looks its run up once (`run_given`, 0205 item
        17), and the look at the map is inline with one probe: that took an allocation and
        its free of 64 bytes from 314 instructions to 175 with the size, and from 201 to 172
        without (`tools/perf/insn.py`, linux-clang).
  - [x] A second round on the calls themselves (2026-12-22): small sizes find their class in
        a table of 258 bytes, a free calls nothing on its usual way and so saves no
        registers, and a page keeps its counts in bytes. 64 bytes take 117 instructions, 137
        with the size; 4 KiB 293, 100 KiB 1,262. Three builds in turn on a quiet machine,
        before and after: frames 12.7 to 9.4 ns, 64 bytes 7.6 to 5.7, `mixed` 10.7 to 9.2.
        Blocks freed by other threads hardly gain: `exchange` on 2 to 16 threads 0 to 4%,
        `handoff` to 4 threads 2% slower.
  - [x] A page's descriptor split over two cache lines, the owner's and the others', was
        tried and taken out again: frees across threads 10 to 17% faster, local ones of 64
        and 256 bytes 0.4 and 0.5 ns slower (0205 item 8 has the numbers).
  - [x] The provider's calls have a lock of their own (0205 item 20): another thread's
        `munmap` of 2 GiB kept every thread that took a segment or a large block waiting 6
        ms, and now only one that needs the provider too.
  - [x] Two defects found on the way: a pointer behind a page's last block was taken for a
        block, and a search of the map for an address that is not there grew with every
        address ever removed.
  - [ ] 4 KiB: a page run that empties goes to its segment at once and is taken again a
        round later, a third of the pair's instructions. Keeping eight such pages saves
        them but holds 24 MiB more after a burst, so it is not in (0205 item 10, which
        names the form not tried).
  - [ ] 100 KiB takes 1,262 instructions, about 140 of them because a page's key is SipHash
        (0205 item 17), for a block that is a page run of its own.
- [x] Remote frees (decision 3), with the bounded model checker on the protocol and
      TSan. The checker (`vtr/testing/model.hpp`) tries every interleaving of up to 3
      preemptions in `gheap_model_test`; it sees atomics only, so races on plain data are
      TSan's to find.
  - [x] `remote_list::push` takes a sender's chain, by its first and last link.
  - [x] `take_remote()` takes the list outside an allocate; the sweep and a page's
        retirement use it.
- [ ] Huge pages (research 5.3a): hosted THP (`MADV_HUGEPAGE`) and opt-in `MAP_HUGETLB`
      (2 MiB and 1 GiB) with fallback; huge-page-preserving memory return; a hosted test
      reading `/proc/self/smaps`; a native test that the identity map's huge entries
      survive heap churn.
  - [x] Transparent huge pages: `gheap_linux_test` reads `/proc/self/smaps` after an
        allocation and after a return; `gheap_qemu`, `a64_gheap_qemu` and
        `kernel_gheap_*_qemu` walk the page tables after 50,000 blocks of churn.
  - [x] `mmap_provider` reads the transparent-page setting once a provider;
        `hugetlb_provider::page_sizes` still reads the pools' counts at each call, since
        they change.
  - [ ] `hugetlb_heap` over a pool that has pages: tested on an empty one only, where it
        falls back. It needs `nr_hugepages` set (root), for 2 MiB and for 1 GiB.
  - [ ] No churn test on `raspi4b`: QEMU models no entropy source there, and the heap
        does not start without one.
  - [x] `gheap_linux_test`'s two huge-page cases test what the heap does, not what the
        kernel had free: every mapping holding the blocks carries `hg` in smaps' VmFlags
        (advised `MADV_HUGEPAGE`), and the huge pages it got stay whole while more is used
        than free (`sparse.huge >= full.huge`); no count of huge pages is asserted. Cases
        renamed "its segments ask for huge pages, ..." and "a large block asks for huge
        pages, ...". Three new mutations in `hal/linux/gheap-linux/tests/mutations.json`
        (no madvise, for each case; a large block asked for in base pages), killed.
- [x] The slow gheap tests are well under the minute (linux-gcc, alone): the causes were
      in the shared harness, not in the cases, whose coverage is unchanged (the model
      test's schedule counts are the same: 241,008, 6,378, 37,918, 124,944, 264 and
      143,018).
  - [x] `gheap_hardening_test` 29.6 s to 0.2 s: each panic child's abort was handed to
        systemd-coredump (the core pattern is a pipe, which ignores `RLIMIT_CORE` 0), about
        270 ms a child and more under load. `run_in_child` now also makes the child not
        dumpable (`PR_SET_DUMPABLE`), which every panic test in the tree gains.
  - [x] `gheap_model_test` 36.1 s to 3.2 s: the model scheduler switched fibers with
        `swapcontext`, which sets the signal mask, a system call at every step (75% of
        the time in the kernel). `tools/testing/src/model_switch.cpp` switches registers
        only on x86-64 and AArch64; ucontext stays elsewhere. `sync_model_test` and
        `sync_rings_test_*` gain too (on linux-aarch64, under qemu-user,
        `sync_rings_test_3` 261 s to 41 s). Passes on linux-gcc, linux-clang, linux-asan,
        linux-tsan and linux-aarch64.
    - [ ] On linux-aarch64 `gheap_model_test` still takes 473 s (qemu-user, every
          schedule searched as on the host), inside its scaled timeout but far past the
          minute: the emulated presets could search the sanitizers' first 4,000.
    - [ ] `gheap_linux_test` fails on linux-aarch64 (three cases, before this change
          too): under qemu-user `/proc/self/smaps` describes the emulator's mappings, not
          the guest's. Its smaps cases should skip under an emulator.
  - [x] `malloc_shim_programs` (16.8 s when filed, 10.2 s alone before this change):
        each program's runs with and without the shim now run at once: 6.9 s; the
        compiler's pair (about 3.8 s each) is most of it.
- [ ] Memory return: bounded purge from the slow path and `collect()` at the executor's
      idle point; no background thread.
  - [x] The bounded purge, `collect()` and `collect_all()`, with a delay and a memory
        target. A provider that refuses a `decommit`, as the native one does, is not asked
        again, and its bytes are not counted as returned.
  - [x] `give_back()`: all that can go back, now, whatever the delay and the target. It
        reaches the caller's heap and those without a thread, not other threads' heaps.
  - [ ] No executor calls `collect()` at its idle point yet: it comes with the wiring of
        the heap into the hosts and images.
  - [x] `collect()` says when to call again: `more::now` until a whole round over the heap's
        segments, and those of the heaps without a thread, has found nothing and no cached
        run is due; `later` while something waits out its delay; else `none` (decision 0205
        item 10; `gheap_heap_test`, `gheap_store_test`, `gheap_system_test`, and
        `gheap_fuzz`'s model). It answered `false` with segments and cached runs left.
  - [x] A heap bounds the free pages it keeps in segments in use by its pages in use, or 8
        MiB (decision 0205 item 10; `gheap_retention_test`): 2,000 vectors of 1 to 300 kB,
        200 left, are 129 MiB resident and not 326, unasked, where glibc's `malloc` has 83
        (2026-12-24, Ryzen 9 5950X, `gheap_cache`).
    - [ ] A program that swings between full and a tenth pays page faults until the bound has
          risen: 20 rounds take 19 and 23% longer in two runs with the same faults, a difference
          nobody has explained; 200 rounds, 9% (`gheap-linux`'s README, "A load that swings").
          Accepted for the memory (decision 0205 item 10).
    - [ ] Blocks to 2 kB with nine of ten freed stay at 224 MiB, glibc's at 199: few of their
          pages of 64 KiB empty, so the bound has nothing to return.
  - [ ] No provider without an operating system takes free pages of a segment back: the system
        page heap could give single pages to the pools that ask it for some. `mapped_provider`
        says that it never does (`takes_pages`), so the bound is not compiled into images.
  - [ ] Under sanitizers the system pages give whole runs only, and a request over ASan's
        limit aborts instead of failing.
- [x] API: the allocator-family concept plus unsized free, `usable_size`, `reallocate`;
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
- [x] Hardening policy (decision 4), with a named panic test for each check
      (`gheap_hardening_test`; 0205 item 17 lists what it finds).
  - [ ] No canary after a block that is out: an overflow into a neighbour that is also out
        is not found, only one into a free block.
  - [ ] A page's key can be read out of a new block its caller never wrote, where the
        memory held smaller blocks before (508 of 512 such links, in new 8 KiB blocks over
        a retired page of 64-byte ones).
  - [x] A leaked key is its own page's alone: keys are SipHash-2-4, from a 128-bit seed, of
        the heap's number in its store and the key's in its heap.
  - [x] Every way to give up a block makes the same checks, in one function; `usable_size`
        answers for a free block (0205 item 17 has the table and why).
- [x] Differential fuzz target (`gheap_fuzz`) against a model of live ranges, with a seed
      corpus: every entry point of `heap`, large blocks included, three threads' heaps of one
      store with exits and adoption, both sync and hardening policies, both shapes.
      `gheap_fuzz_check_test` refuses each of the provider's requests in turn. 144,000 runs
      in two minutes on eight workers found nothing (2026-12-22).
  - [ ] `system_heap` itself is not fuzzed: its state is the program's and does not start
        anew with each input. Its tests are `gheap_system_test`'s.
- [x] Benchmarks: `gheap_bench` against glibc, mimalloc and tcmalloc on a quiet machine
      (local ns/op, Pareto sizes, producer-consumer, p99 and p99.9, memory after a burst,
      huge-page use and dTLB misses, frame churn against `default_pool`), numbers in the
      README.
  - [x] The program (`gheap_compare`, `compare.py`, decision 0206): all of the above, and
        frees across up to 16 threads that contend for the same pages.
  - [x] Its numbers, on a quiet machine (2026-12-22), are in the README of `gheap-linux`,
        the losses stated first.
  - [ ] Re-basing `default_pool` on the heap's size classes (0205 item 1) was to wait until
        hardened frames are at least as fast. They are: 9.3 ns a frame, against 10.4 with
        `default_pool` in the same run (2026-12-22, hosted, one thread). The re-basing is
        not begun, and frames freed on another core or in an image are not measured.
  - [ ] 100 KiB takes 80 ns, tcmalloc 6.6: ours makes a page run of it each time.
  - [ ] Frees of other threads' small blocks: tcmalloc, which keeps such a block in the
        freeing thread's cache, is three to four times faster in `exchange` from 2 to 16
        threads. A trade of 0205 item 3; work only if a program of ours frees that way.
  - [x] A free with a size the compiler does not know looks its class up in the table that
        allocation uses: 20 instructions more than one without the size, where it computed
        the class in 32. A second table, of each class's least size, was not built for the
        rest.
- [ ] Linux `malloc` shim (`hal/linux/malloc-shim`, decision 2): fork-safe,
      initial-exec TLS; the hosted test suite and a mimalloc-bench subset run under it.
  - [x] The shim: the C family with glibc's answers and `errno`, blocks from before it was
        active, a thread whose first allocation comes from inside the C library
        (`gheap_reentry_test`, `malloc_shim_test`), and `fork()` while other threads
        allocate (`pthread_atfork` handlers in `gheap-linux`, 0205 item 21).
  - [x] Real programs over it, each beside a run without it (`malloc_shim_programs`):
        Python, `sort`, `xz`, `perl`, `git`, `g++`, and `coro_test`, `executor_test`,
        `gheap_system_test`, `http_pipeline_test`, `http_test` and `json_fields_test`.
  - [ ] The rest of the hosted test suite, and a mimalloc-bench subset, have not run under
        it.
  - [ ] `calloc` clears all of a large block, fresh from the kernel or not: a provider
        would have to say which memory is known to be zero.
  - [ ] A child forked while another thread makes the process's first call to the heap may
        wait for ever: the handlers are registered in that call.
- [ ] Giving pages back walks every free run (WR-C3, S; from the whole-repository review,
      placed by the lead 2026-12-23): `give_back`
      (`libraries/core/allocators/include/vtr/allocators/detail/chunk_heap_impl.hpp`)
      takes and walks all the stacks, then asks `chunk != current`. Make the cheap test
      first. Few callers and no number yet: measure a give-back with many free runs before
      and after.
- [ ] Freeing many blocks to `default_pool` in scattered order takes quadratic time (found
      with `allocators`' usage guide, 12l). In order it does not: 400,000 blocks of 48 bytes
      take 2.4 ms, 2.7 reversed and 614 shuffled (`malloc` 21 shuffled). Each chunk that
      empties while the spare is empty too has its blocks searched for in the CPU's free
      lists (`bucket_pool::unlink_within`), which hold every free block. A
      `std::map<int, int>` with random keys, destroyed
      (2026-12-23, Ryzen 9 5950X, GCC 14 `-O2`, load 3 to 5):
      | nodes | `default_pool` | glibc `malloc` | `gheap` |
      |---|---|---|---|
      | 100,000 | 13 ms | 1.6 ms | 1.4 ms |
      | 400,000 | 652 ms | 18 ms | 10 ms |
      | 1,600,000 | 20.1 s | 0.14 s | 0.10 s |

      1,600,000 blocks of 32 bytes freed in random order take 14.6 s, and 0.09 s with
      `malloc`. Coroutine frames come from the same pool. When it is fixed, the paragraph
      "Do not free very many blocks to the pool in scattered order" of
      `libraries/core/allocators/USAGE.md` and the rows of the README's last table go.
- [ ] The page heap cuts a larger free run before it refuses (the lead, 2026-12-30;
      important for a server under attack). A freed run serves only its size, so an
      allocation fails with memory free, against "they grow until the system runs out of
      memory" (`plan/rules-memory.md`). Seen after a flood of UDP datagrams at a stack
      with little memory, when all of them were read (the reader of
      `udp_socket::hold_datagrams`, on the simulated network):

      | The flooded socket holds | Free after the flood | Further TCP connections that open |
      |---|---|---|
      | eight datagrams | not noted | 85 |
      | as many as come | 3,364 KiB, in runs of 32 KiB | 29 |

      Done when after such a flood is read as many connections open as without the longer
      queue, in a test. Part of it: the queue's blocks (`longer_queue.hpp`, `block_bytes`)
      become runs of 64 KiB, which serve a stack's connection slots as they are; and the
      sentences about this limit in netstack's README and at `hold_datagrams` go.
      A web server's image needs it too: 1,000 connections that fell quiet over https gave
      their runs of 64 KiB back, so that 53.8 KiB of each were held where it was 125.5,
      and the heap had taken 149.5 KiB for each as before. What is free there serves only
      other secure connections.
- [ ] Native coalescing page-frame allocator (buddy or LLFree-style) replacing
      `page_heap`'s never-merging runs (decision 5); its own adversarial review.
- [ ] Adversarial review of the phase.
