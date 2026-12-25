# 0205: The general heap

- Status: auto-accepted (decided by Claude under the owner's delegation of 2026-12-13;
  items 1 to 6 are that day's decisions; implemented before the owner could accept it,
  2026-12-23)
- Date: 2026-12-22
- Phase: 13i
- Governs: `ARCHITECTURE.md`, `CLAUDE.md`, `plan/rules.md`, `.claude/rules/`,
  `libraries/core/allocators/`, `libraries/core/gheap/`, `hal/linux/allocators-hosted/`,
  `hal/linux/gheap-linux/`, `hal/linux/malloc-shim/`, `hal/windows/gheap-windows/`,
  `libraries/io/simulation/`, `platforms/uefi-common/demo/`

## Context

The allocator family (decisions 0040 and 0113) serves coroutine frames, buffers and
per-request scratch. It has no free without the size, no `realloc`, no service between a
pool's largest class and a power-of-two page run, and no checks against heap corruption.
The owner (2026-12-13) asked for a general-purpose heap: huge pages used where the CPU
supports them, the no-OS images' general allocator too, done before any hardware work,
its design choices Claude's. The survey, the alternatives and the figures quoted here are
in `research/general-purpose-allocator.md` (sections 4 and 5; 5.3a is huge pages).

Three records written after or beside that research bind the design:

- 0113: memory comes from a commit-only page provider, natively through the system page
  heap's chunks, over an identity map that DMA relies on. Nothing is carved at boot.
- 0124: nothing has a ceiling or compile-time size of its own that load can reach, and
  exhaustion is answered at once, never waited out.
- 0096: exhaustion is a value where the caller can answer it, a broken contract panics,
  and `operator new` throws `std::bad_alloc`.

## Alternatives

### Where the heap sits
1. **Beside `default_pool`** (chosen): nothing existing changes. Cost: a second per-core
   size-class cache in a program that uses both.
2. Under `default_pool` from the start: one class layer, but every coroutine frame's
   free gains a mask and a load to find its page, and every image changes before the heap
   is proven.

### Remote frees
1. **Per-page lists with a sender-side chain** (chosen): one compare-and-swap for each
   chain; no flush the program must remember, so it works for a thread that never idles.
2. Batched message queues (0029 item 11, `core-cache`): one atomic a batch, but memory
   waits in the sender, a bounded ring needs a full policy, and a foreign thread under
   the `malloc` shim never flushes. A bounded ring is also a cap 0124 would refuse.

### Hosted heaps
1. **One heap a thread** (chosen): vtr's executors are pinned threads, so it is a heap a
   core.
2. One a CPU over restartable sequences: every operation must end in one store, a page
   owned by a heap no longer fits, and glibc owns the registration. Revisit on a measured
   need.

### Huge pages in the provider's interface
1. New members in the `memory_provider` concept: every provider must change at once.
2. A flag on `allocate`: changes an existing member, and its result cannot say what
   backing was granted.
3. **A refining concept, `paging_provider`, with members of its own** (chosen): existing
   providers and their users compile unchanged, and code that does not name it pays
   nothing.
4. New members on `span_provider` and `region_provider`: neither knows how the platform
   maps its memory, and a field to hold that would grow every image. An adapter that
   takes the map's page sizes as a template argument (`mapped_provider`) costs nothing
   until it is used, and serves any no-OS provider.

## Decision

- **1. Beside `default_pool`, not under it.** The heap, `gheap`, is a component of
  its own. Whether `default_pool` is later re-based on the heap's size classes is decided
  by the frame-churn benchmark, not before.
- **2. The Linux `malloc` shim is a test and benchmark vehicle.** It is built last, in
  `hal/linux`, and is never a default.
- **3. Remote frees use per-page lists with a sender's chain.** Each page has a list
  other cores push to by compare-and-swap; the freeing core links consecutive blocks of
  one page into a chain and hands it over with one operation. This amends 0029 item 11
  for this heap only: `core-cache` keeps its batched queues, and 0029's other items hold
  (a provider for each NUMA node, no atomics on a local path, item 12's teardown order).
  (`core-cache` was removed on 2026-12-24: 0040's second amendment.)
- **4. Hardened by default.** The hardened policy is the default template argument and
  `none` is the opt-in. It encodes free-list links with a key drawn from entropy (the
  key's field has no default, so forgetting it does not compile), and detects a double
  free and a pointer the heap never gave out; each of these panics. On a no-OS host it
  uses canaries, not guard pages: a guard page splits the huge mapping around it.
- **5. The native coalescing page-frame allocator is part of the phase**, as its last
  implementation item, with an adversarial review of its own.
- **6. The heap in no-OS images, and when to choose it.**
  - Global `operator new` and `delete`, `malloc` and `free` route to the heap in no-OS
    images. An image that allocates nothing links none of it, which a footprint gate
    shows.
  - `operator new` throws `std::bad_alloc`; code that can degrade uses a form that
    returns null.
  - Interrupt handlers never allocate.
  - The choosing rule is performance and determinism: the heap where a size or lifetime
    is irregular or rare; a pool or an arena where it is per request, per packet, per
    connection or hot.
- **7. Layout.** A segment is 2 MiB aligned to 2 MiB where the target has huge pages, so
  one segment can be one TLB entry, and a smaller configured power of two on Cortex-M and
  RV32. Its header holds the owner and an array of page descriptors, apart from the
  blocks; a block's segment is its address masked. A page is 64 KiB (less on the small
  targets) and holds blocks of one size class. The classes are `allocators::buckets` up
  to 32 KiB, then four a power of two to 1 MiB in runs of pages. Anything larger is a
  segment of its own, a whole number of huge pages when it is at least one.
- **8. The local path has no atomic instruction.** An allocation pops the page's free
  list. When that is empty it takes the list local frees went to, then the remote list,
  then carves a block never used. So a freed block waits until the list before it is used
  up, which also gives the hardened heap longer to find a second free of it or a write to
  it; handing the last one freed out first would shorten that. A page descriptor's fields
  for the unselected remote list and the unselected link key do not exist; neither does the
  owner check in a single-core build (`alloc::local`), where every free is local.
  - A descriptor split over two cache lines with more cores than one, what the owner writes
    at every call and what another heap's free reads, was tried and is not in. On a quiet
    machine, three builds in turn for 9 rounds (2026-12-22, a Ryzen 9 5950X), it made
    blocks freed by another thread 10 to 17% faster: `handoff` to 1, 4 and 8 threads 44.0
    to 39.7, 51.5 to 46.5 and 70.0 to 61.5 ns; `exchange` on 2, 4, 8 and 16 threads 46.3 to
    40.9, 66.4 to 55.9, 77.3 to 64.1 and 176 to 154 ns. But blocks freed where they were
    allocated paid for the second line: 5.67 to 6.09 ns at 64 bytes and 5.70 to 6.24 at
    256. The most that was to cost, set before the run, was 0.4 ns. Look at it again, with
    item 3, if a program of ours frees across threads in a hot path.
- **9. The remote protocol.** The block's segment names its owner. A push publishes with
  release; the owner takes the whole list with one acquire exchange, so there is no ABA.
  A hosted thread's heap is abandoned at its exit and adopted, remote lists included, by
  another thread. The sender holds at most one chain, handed over when the next remote
  free is for another page, at a fixed length, on the allocation slow path and at
  `collect()`. That length bounds memory in transit; it is not a limit on load.
- **10. Memory goes back at a bounded cost a call.** The slow path and `collect()`, which
  an executor calls at its idle point, purge a bounded number of pages whose delay has
  passed. There is no background thread. The heap fills its fullest segments first so that
  whole ones empty, returns whole huge pages, and breaks one only past the bound below,
  under a configured memory target or in `give_back()`, a program's request for all that
  can go back, now: the cache whatever its delay, and the free pages inside segments in
  use. That call alone is not bounded, and it reaches the caller's heap and those without
  a thread, not the heaps other threads are using.
  - A page run whose last block comes back goes to its segment at once, unless no other of
    its class has a block to give. Keeping up to eight empty pages a heap was tried: a 4 KiB
    pair takes a third fewer instructions, 195. But the pages kept hold their segments, 33 MiB
    after `gheap_compare`'s `burst` where 9 stay now, and refusing to keep a segment's last
    page did not change that; another class cannot use them, so the heap grows sooner; and
    the heap on one core got 72 bytes of code over its bound. A form that keeps pages in one
    segment only would bound the first of these; it is not tried.
  - `collect()` answers `now`, `later` or `none` (2026-12-24). It said whether it had found
    something, so an idle loop that stopped at `false` left the segments it had not come to
    and the cache. `now` holds until a whole round has found nothing, and ends, because each
    call finds something or moves the round on; `later` is a delay or a kept empty page, and
    the owner needs to wake for it. The alternative, a `bool` that is true while anything is
    left, makes a loop spin for the whole delay; a time to wake at would say more, but the
    store without a clock has none to give.
  - A heap bounds the free pages it keeps in segments still in use (2026-12-24): as many as
    its pages in use, or `heap_free_bytes`, 8 MiB. With nine of ten blocks of 1 to 300 kB
    freed it kept 276 MiB resident where glibc keeps 78; now 115, and on eight threads 703
    where it was 1904 (glibc 720). Past the bound a page that empties sends back the free
    pages of one segment that has the average or more. Returning on to a margin below the
    bound, to be called less often, was tried and takes more calls, since the pages are
    wanted again: in the test's 100 slow waves 397 with half the bound as margin, 190 with a
    quarter and 82 with none, before the raise's halving was right; with it, 107 with none,
    and the margins were not counted again. The average matters where segments are unevenly
    empty; with blocks freed at random, returning any segment's takes up to 7% more calls.
  - A page returned and wanted again within the delay raises the bound by one, and each
    delay that has passed halves the raise, whatever happened meanwhile; `give_back()` ends
    it. So a program that swings pays at first and then keeps its peak, never more than the
    heap without a bound does. Twenty swings to a tenth and back take 19 to 23% longer than
    without the bound and 10 to 23% less time than with glibc's `malloc`; two hundred, 9%
    longer. Accepted for the memory. A swing to a half, or a steady load, returns nothing.
  - The bound acts at a call: a page of the heap's own that empties, or `collect()`, which
    also takes in what other heaps freed and answers `later` while the raise holds memory. A
    program that makes no call keeps what it has. A thread for it, or a timer, is refused:
    the heap has none, and an executor's idle point is the place (phase 13i).
  - Freeing everything takes 497 calls for 2,000 blocks, where one `give_back()` returns the
    same: 3 ms more, once.
- **11. The provider contract gains page sizes, a huge request and `decommit`**, as the
  concept `alloc::paging_provider`, which refines `memory_provider`:
  - `page_sizes()` says which sizes the provider can back memory with now. It is a hint
    for choosing a request, not a promise.
  - `allocate_huge(bytes, align, page)` returns memory aligned to `page` whatever backs
    it, and the page size granted. Lacking huge pages is never a failure: the provider
    falls back to a smaller size and says so. `bytes` is a whole number of `page`.
  - `decommit(span)` lets the system take back the pages behind part of a live
    allocation. The span stays the caller's and usable, its contents unspecified. It
    returns whether the pages went back, so that a heap's accounts are true; a false is
    not a failure.
  - A provider whose `decommit` never returns true may say so when it is compiled
    (`takes_pages = false`, read by `alloc::may_take_pages`), as `mapped_provider` does. A
    heap over it has no bound on free pages: no field, no clock read and no code. Without
    this the bound cost an image that cannot use it 720 bytes of `.text` and 384 of heap
    objects (`gheap_demo`, kvm-x86_64).
  - 0113 item 1 stands: a provider stays commit-only. `decommit` keeps the address range
    and the next touch commits it again, so there is still no reserve step and no
    `reserving_provider`. The user 0113 did not have for more than give and take is this
    heap.
- **12. Each provider's answer.** Linux: transparent huge pages through
  `MADV_HUGEPAGE`; the reserved pool (`MAP_HUGETLB`, 2 MiB and 1 GiB) is an opt-in type
  of its own (`hugetlb_provider`), falling back to transparent pages and then the base
  page. A no-OS host: `mapped_provider` over the platform's provider or the system pages,
  told the map's page sizes at compile time; `decommit` returns false and changes no
  mapping, since the identity map stays whole (0113, alternative A1) and unused memory
  goes back by `deallocate`. Simulated: `sim::faulty_provider` refuses a huge request, a
  decommit or the whole allocation on a schedule.
- **13. Natively the heap's segments come from the system page heap** (`alloc::pages`),
  not from `platform::memory()`: a run above half a chunk goes to the platform's provider
  directly, aligned to its size, under the page heap's lock (0113 item 3). The platform's
  provider has no lock of its own.
- **14. Exhaustion and misuse** (0096 item 4, 0124). Every allocating operation of the
  heap returns null at once when the provider refuses, leaves the heap as it was, and is
  counted; nothing waits or retries. No table has a compile-time size load can reach: the
  map of the heap's own segments, which the foreign-pointer check reads, grows from the
  provider, and a refusal there fails the one segment being added. The cache of freed
  large segments is bounded because it is a cache: past its bound memory goes back.
  Misuse panics. No operation throws but `operator new`.
- **15. The API** is the family's `allocator` concept plus `deallocate(p)`,
  `usable_size(p)`, `reallocate`, `collect()`, `give_back()` and `stats()`. The standard
  and `pmr` adapters and `create<T>` work over it unchanged.
- **16. A heap is abandoned and adopted whole** (refines item 9). At a thread's exit its
  heap object goes on a list, and the next thread that needs a heap takes it with its
  segments, pages and remote lists. A segment's owner therefore never changes, so the
  field needs no atomic and a free under way during a handover needs to know nothing of
  it. mimalloc's way, adopting single segments, spreads a dead thread's memory over the
  living ones sooner, at the price of an owner that changes under a concurrent free.
  - Heap objects are never freed. Their number is bounded by the threads at a time, and
    one more for each of them in `collect()`, not by the threads there ever were.
  - The list is under a spin lock and first in, first out. It is touched at a thread's
    start and exit and once a `collect()`, so a lock-free stack, with its reuse problem,
    buys nothing; and in turn is how repeated `collect()` calls reach every heap on it.
  - A thread whose exit hook has run, or for whose heap there is no memory, borrows a
    listed heap for an allocation, and frees straight to the page's remote list with no
    heap at all: a free never fails.
- **17. What `hardened` writes and finds** (refines item 4). A free block holds its
  encoded link and, after it, a mark made from the page's key and the block's address;
  both are cleared when the block is handed out. So a free or a reallocation of a marked
  block whose link leads into its own segment is a double free, and a block handed out
  without its mark was written to since its free. That mark is item 4's canary. There is
  none after a live block: an overflow into a live neighbour is not found, since a trailer
  would push every power-of-two request into the next class. `hardened` also records every
  segment in the map, which is what refuses a foreign pointer before its header is read;
  `no_hardening` records only large blocks.
  - A page's key is SipHash-2-4, under a 128-bit seed from the host's entropy, of its
    heap's number in the store and of how many keys that heap drew before. No pair comes
    twice in a store: a heap's address would, since a new heap often stands where the last
    one stood. `random` has the function and its key type, and needs only `core`. It costs
    about 180 instructions a page run taken, which shows only where a run holds one block or
    a few. A key kept while its page is retired would not save it: such blocks empty whole
    segments, whose pages are all new when they come back.
  - A free block's two words still give its own page's key, and no other's. What shows them
    is a read of a block after its free, and a new block's bytes its caller never wrote,
    where a retired page or a cached run left the words of the blocks it held: clearing
    those would cost a write of the whole run.
  - One private function, `run_given`, turns a caller's small block into its page run, and
    every way to give a block up goes through it, so that none lacks a check:

    | Entry point | Not ours | Inside a block | Free already | Never handed out | Size |
    |---|---|---|---|---|---|
    | `deallocate(p)`, `reallocate` | yes | yes | yes | own heap's | - |
    | `deallocate(p, bytes, align)` | yes | yes | yes | own heap's | yes |
    | `deallocate_unowned`, both forms | yes | yes | yes | no | the form with one |
    | `usable_size`, both forms | yes | yes | no | no | - |
    | any, of a large block | yes | yes | yes | yes | that it is large |

    What is left over behind a run's last block counts as inside a block. Another heap's
    block is not checked for "never handed out": that count is its owner's and may move
    meanwhile. `usable_size` looks at the address alone and answers for a free
    block. Whoever gives a block up has it to itself, but a size may be asked by one thread
    while another writes to the block, and reading its mark then would be a data race.
- **18. Large blocks have no header.** Only a large block starts a segment, so a free tells
  it by its address, and the map holds its size and alignment. They belong to the store,
  not to a heap: any thread frees one directly. The map is open addressing, read without
  a lock and written under the store's. It doubles at half full and keeps its old tables
  until the store goes, since a reader may be in one: together they are no larger than
  the current one. A search for an address that is not there, one for each `free` of
  another allocator's block behind `malloc`, looks no farther than any entry was ever put:
  removals use up the unused places it would otherwise stop at.
- **19. The bounds of work.** A chain is at most 32 blocks or a page's worth of bytes. A
  slow path looks at 8 full pages for blocks others freed, in turn, before it takes a new
  page: with every full page looked at in vain moving to the end, all are looked at before
  their number has grown by about an eighth. The cache holds 16 runs and 64 MiB, for one
  second where the policy has a clock. A page that empties over the bound on free pages has
  at most 8 segments looked at and one's pages returned.
- **20. What heaps share is under a spin lock, the provider under another**, since a
  provider has none (item 13). Neither is held for the other's work, but that the map asks
  for a larger table while its own is held. So a call that the cache can serve does not
  wait while the system takes back another thread's memory, which for a block of 2 GiB is 6
  ms; one that needs the provider then does. A provider that said several threads may call
  it at once would not end that wait: on Linux 6.18 one thread's `mmap` and `munmap` of 2
  MiB, with no heap about, take the same 6 ms while another unmaps 2 GiB. A sync policy
  may have a `relax()`, called while waiting: a hosted one yields the CPU, because the
  holder may be a thread that is not running. With `alloc::local` there is no lock.
- **21. Behind `malloc`, the heap is called back and forked.** A thread's first call
  registers its exit hook, for which glibc allocates; that inner call finds the thread
  barred from a heap of its own and borrows one, as an exiting thread does. `fork()` runs
  handlers (`pthread_atfork`, registered at the heap's first use) that hold the store's locks
  and the list's, so no lock is taken in the child by a thread it does not have. The heaps
  of those threads stay as they were: what a thread was doing to its heap when the fork
  came is not known to be whole, so the child never adopts one.

## Consequences

- An image that does not name the heap is unchanged. `memory_provider`, `span_provider`,
  `region_provider` and the page heaps are not edited.
- The default costs a key a page descriptor and an exclusive-or a link, plus the checks.
  mimalloc and snmalloc report under 5% for theirs; ours is measured by the phase's
  benchmark.
- A program using frames and the heap has two size-class caches a core until item 1's
  benchmark says otherwise. It does now: `gheap_compare`'s `frames` takes 9.3 ns with this
  heap hardened, 5.7 unhardened and 10.4 with `default_pool` (hosted, one thread;
  2026-12-22). Re-basing the pool is work of its own, not begun. Until then the tree has
  two remote-free protocols to keep correct (`default_pool`'s inbox and this one;
  `core-cache`'s rings were a third until 2026-12-24).
- Before item 5's page-frame allocator, a multi-chunk run returned on a no-OS host goes
  back as single chunks (0113 item 2), so a large block's memory serves segments again
  but not another large block of its size.
- A page size granted hosted is what the provider asked for: the kernel may still back a
  transparent request with 4 KiB pages. Only `/proc/self/smaps` shows what it did.
- Threads that free each other's small blocks pay for item 3. tcmalloc keeps such a block
  in the freeing thread's cache and hands it out again there; here it goes home to its page,
  a compare-and-swap on a line that all of them write to. In `gheap_compare`'s `exchange`
  tcmalloc is about three to four times faster from 2 to 16 threads; mimalloc, whose blocks
  also go home, is close to this heap. What the trade buys is memory that comes back whole,
  with nothing of others' in a thread's hand but one chain.
- Revisit item 3 if a program of ours frees that way in a hot path; the hosted choice if
  threads far outnumber CPUs in a real user of the shim.

## Evidence

- `research/general-purpose-allocator.md`, observed 2026-12-13: the survey, and the
  sources of the quoted costs.
- `hal/x86_64/src/machine.cpp`, `split`: a 4 KiB change inside the identity map breaks a
  1 GiB entry into 2 MiB ones and one of those into 4 KiB ones.
- Linux 6.18, `madvise(2)` and `mmap(2)`: `MADV_DONTNEED` keeps the mapping, and
  `MAP_HUGETLB` without `MAP_NORESERVE` reserves its pages at the call, so a pool that is
  short fails the `mmap` rather than a later touch.
