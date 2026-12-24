# gheap

Status: experimental (0.1.0). Decision 0205.

Names: target `vtr::gheap`, include `<vtr/gheap/...>`, namespace `vtr::gheap`.

The general heap: blocks of any size and lifetime, freed from any thread, without their
size if the caller does not know it. It is for what is irregular or rare. What is
allocated per request, per packet or in a hot loop belongs in a pool or an arena, which
can be bounded. It replaces neither `default_pool` nor `malloc`: nothing here is global
`operator new`. [USAGE.md](USAGE.md) shows it in use.

- small and medium blocks, to half a segment, from pages of one size class each; larger
  ones in runs of their own;
- one heap a thread when hosted, taken over by another thread after an exit; one a CPU
  without an operating system;
- another heap's blocks go back to their page in chains, one compare-and-swap each;
- segments of one huge page (2 MiB), filled fullest first, so that memory goes back in
  whole huge pages; 64 KiB segments on targets without paging;
- memory goes back a bounded step at a time, on the slow path and at `collect()`, and all
  that can go at `give_back()`: no thread;
- misuse panics by default (the list is under "Ownership, cancellation, allocation");
- on one core, no atomic instruction, no remote list and no owner check; with
  `no_hardening`, no key and no check.

API: `vtr/gheap/system_heap.hpp` (`system_heap<System>`, the heap a program shares);
`vtr/gheap/heap.hpp` (`heap<Store>`, one heap); `vtr/gheap/store.hpp` (`segment_store`,
`heap_policy`, `store_options`, `store_stats`). Linux's ready-made one is
`vtr::gheap::general_heap` (`hal/linux/gheap-linux`).

```cpp
struct my_system {                                     // what the heap is made of
  using provider = my_paging_provider;                 // alloc::paging_provider
  using policy = vtr::gheap::heap_policy<>;            // this build's, hardened
  static provider& memory() noexcept;                  // lives as long as the program
  static policy::hardening::seed keys() noexcept;      // from the host's entropy source
};
using heap = vtr::gheap::system_heap<my_system>;       // no state: every object is the same heap
void* block = heap::allocate(5000);                    // nullptr when there is no memory
block = heap::reallocate(block, 9000);
heap::deallocate(block);                               // from any thread, size optional
heap::collect();                                       // when idle; says when to call again
heap::give_back();                                     // before a long time of little use
```

It is an allocator of the family (`vtr/allocators/allocator.hpp`): `create<T>`, the
standard adapter and the `pmr` one work over it.

Examples: `examples/gheap_example.cpp` (a notebook that writes to a deleted note),
`examples/gheap_misuse.cpp` (mistakes, here and with glibc's `malloc`),
`examples/gheap_cache.cpp` (giving memory back), `examples/gheap_threads.cpp`,
`examples/gheap_system.cpp` (a heap over one's own memory) and
`examples/gheap_note_test.cpp` (a test).

Untrusted input: none.
Footprint gate: `gheap_heap_footprint`.

## Files

- `include/vtr/gheap/system_heap.hpp`: the shared heap: a heap a thread or CPU, a thread's
  exit, and what a thread that is exiting may still do.
- `include/vtr/gheap/heap.hpp`: one heap: allocation, frees, `reallocate`, `collect()`;
  its comment has the order of the slow path.
- `include/vtr/gheap/detail/heap_impl.hpp`: its bodies.
- `include/vtr/gheap/store.hpp`: what heaps share: the provider, large blocks, the cache
  of memory on its way back, the options and the statistics.
- `include/vtr/gheap/detail/store_impl.hpp`: its bodies.
- `include/vtr/gheap/segment.hpp`: a segment's header and its page descriptors.
- `include/vtr/gheap/segment_map.hpp`: which addresses are segments or large blocks; read
  without a lock.
- `include/vtr/gheap/page.hpp`: `block_page`, one page of equal blocks; the header's
  comment has the lists and their memory orders.
- `include/vtr/gheap/classes.hpp`: the segment shapes and size classes.
- `include/vtr/gheap/hardening.hpp`: `hardened` and `no_hardening`.
- `include/vtr/gheap/abandoned.hpp`: the heaps of threads that exited.
- `include/vtr/gheap/spin_lock.hpp`: the store's and that list's locks; nothing on one
  core.
- `tests/gheap_page_probe.cpp`, `tests/gheap_heap_probe.cpp`: the footprint gates'
  objects, each operation beside the same one written by hand.
- `tests/recording_provider.hpp`, `tests/heap_fixture.hpp`: the tests' provider and clock,
  shared with the fuzz target; a heap over them, and the policies.
- `fuzz/live_ranges.hpp`: the model `gheap_fuzz` compares the heap with, and the format of
  its inputs, which `fuzz/seeds.py` writes.

## Ownership, cancellation, allocation

A block is the caller's from `allocate` to `deallocate`, whichever thread frees it. A heap
is used by one thread or core at a time. The provider outlives the store and the store its
heaps; a `system_heap` is never destroyed. Nothing waits but for two spin locks: one held
for a few steps, one across a provider's call, which only a call that needs the provider
takes. Nothing throws. An allocation that finds no memory answers null at once, leaves the
heap as it was and is counted (`store_stats::refusals`). A free never fails.

With `hardened`, each of these panics: a double free, or a `reallocate` of a free block; a
pointer the heap never gave out, or one into a block's middle; a block freed with a size
of another class; a block of the owner's page that was never handed out; a freed block
written to (found when it is handed out again); a heap or store destroyed with blocks out.
With `no_hardening` they are undefined.

## Limits and frames

No table has a size that load can reach: the segment map grows from the provider, and a
refusal there refuses the one allocation. The bounds that exist are of work or of a cache:

- a heap holds back at most 32 remote frees, or a page's worth of bytes (`chain_blocks`);
- 8 full pages are looked at for remote frees before a new page is taken (`full_scan`);
- memory waits for its next use at most `purge_delay_ms` (1 s), where the policy has a
  clock, in at most 16 runs and `cache_bytes` (64 MiB).

`collect(n)` looks at `n` segments and gives back at most `n` cached runs, and answers
`more::now` until every segment has been looked at since the last find (a
`system_heap`: also every heap without a thread). `more::later` means that memory waits for
its delay, or an empty page for its class; `more::none`, that nothing is left to do. How
far a round has come takes 4 bytes more per heap on 32-bit targets, and 0 on 64-bit; the
hand-written heap of `gheap_heap_footprint` has the same word.

A request is rounded up to its class: to the next 16 bytes up to 128, above that at most a
quarter more. With the default alignment, which grows with the size to 64 bytes, a small
one can take more (100 bytes a block of 128, not 112). A large one is rounded to whole
system pages, or huge ones when that wastes at most an eighth. No coroutines, no frames.

## Known hazards

- **Not every misuse is found.** An overflow into a block that is out is not detected, a
  double free whose block was handed out again frees the new owner's, and `usable_size` of
  a free block answers. A write to a freed block is found only in its first two words, and
  not at all in a freed large block.
- **Most blocks freed is not most memory back.** With a tenth of a load of blocks to
  300 kB left, the heap holds 326 MiB where glibc's `malloc` holds 83 without being asked;
  `give_back()` brings it to 54 (`gheap_cache`, resident; `USAGE.md`).
- **A free block's bytes give its page's key away.** They hold it for whoever knows the
  block's address; no other page's key follows from it. A block is handed
  out with its own two words cleared, but two ways are left: a read of a block after its
  free, and memory the caller never wrote, since a large block, or one made of a page that
  held smaller blocks, still has those blocks' words inside. Hardening finds bugs; it does
  not stop an attacker who can read either.
- **Remote frees wait for the owner.** Blocks other heaps freed count as used until their
  owner allocates in that class or calls `collect()`; a thread that stops for long without
  either keeps them, and up to a chain of others' blocks.
- **Not safe from an interrupt handler**: one that allocates or frees on the core it
  interrupted corrupts the lists, whatever the policy. Nor, without an operating system,
  may a task that another can preempt on its CPU use it.
- **A memory target breaks huge pages**, and so does `give_back()`. Free pages inside
  segments in use go back too, above the target or at the call, and what is left of their
  huge page is mapped in base pages. `give_back()` takes as long as the heap is large, and
  does not reach the heaps other threads are using.

## Not supported

- Global `operator new`: nothing routes to the heap. `malloc` does only where a program
  names `hal/linux/malloc-shim`.
- A ready-made heap anywhere but on Linux: elsewhere a program writes the system itself.
- A limit on what the heap takes: `memory_target` makes it give back sooner, and refuses
  nothing.
- A canary after each block, guard pages and randomized placement.
- NUMA: one provider serves every heap.
- `fork()` in a program with other threads, unless the system registers `before_fork()`
  and `after_fork()`, as `gheap-linux` does.

## Verification

What each covers is in `tests/README.md`.

- `gheap_page_test` (7 cases), `gheap_heap_test` (10), `gheap_store_test` (16): blocks
  whole and apart under churn, refusals at every provider call, the cache and its delay.
- `gheap_hardening_test` (19): a panic for each check.
- `gheap_remote_test` (5), `gheap_system_test` (17), `gheap_reentry_test` (1): threads
  freeing each other's blocks, and threads that exit.
- `gheap_model_test` (6): the interleavings of what threads share.
- `gheap_fuzz`, `gheap_fuzz_check_test` (2): any order of calls, against a model.
- `gheap_page_footprint`, `gheap_heap_footprint`: no larger than by hand.
- Mutations: `tests/mutations.json`, each killed.

## Benchmarks

`gheap_bench`: one allocation and its free of a page alone, blocks going out and back in
rounds of 64. The heap around it is measured in `hal/linux/gheap-linux`.
2026-12-22, AMD Ryzen 9 5950X (32 hardware threads, not pinned), clang 20.1.2 optimized
(linux-clang), under the measurement lock at a 1-minute load average of 0.96 to 0.99,
fastest of 5 runs. Reproduce with
`tools/bench/collect.py --preset linux-clang --runs 5 gheap_bench`.

| Benchmark | ns/op |
|---|---|
| one core, no hardening | 1.5 |
| one core, hardened | 1.9 |
| concurrent, hardened, freed by the owner | 1.9 |
| concurrent, hardened, freed by another heap (one thread, so no contention) | 4.5 |
