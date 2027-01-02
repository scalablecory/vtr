# 0113: Pools take pages on demand

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-17)
- Date: 2026-12-16
- Phase: 12h, 12g until 2026-12-17 ("Pools draw pages on demand"); extends 0014 and
  0040
- Governs: `libraries/core/allocators/`, `libraries/core/arena/`, `libraries/core/pools/`,
  `libraries/core/coro/`, `libraries/core/random/`, `libraries/io/async-io/`,
  `libraries/net/netstack/`, `libraries/io/simulation/`, `libraries/net/http/`,
  `hal/linux/allocators-hosted/`, `hal/windows/allocators-windows/`, `platforms/`,
  `examples/`, `showcases/`, `cmake/`, `design/dependency-rules.md`, `tests/consumer/`,
  `tools/check-deps/`, `tools/lint/`, `.claude/rules/`

## Context

The owner (2026-12-16, `plan/rules.md`, "Pools take pages on demand"): buffer pools,
object pools and arena sources get their memory dynamically from a page-level provider,
"akin to VirtualAlloc", not from a general-purpose heap, not from backing arrays sized at
compile time, and not from a fixed carve at boot; an idle image holds what it uses, not
its peak; pages go back to the provider when a pool can return them. The rule before it,
"Pools do not limit; protocol limits do" (2026-12-15): a pool has no ceiling of its own;
the protocol's limits (connections, streams, header and body sizes, windows) bound memory,
and a pool that runs dry is back-pressure, not a failure.

What the tree does today (measured 2026-12-16 with `nm -S` and `size -A` on main's
`build/kvm-x86_64` images):

- hello_web (kvm-x86_64): .bss 10,948,645 bytes, .text 979,137. Of the .bss, 9,263,104
  bytes are pools: the stack's `tcp_memory` 7,077,888 (48 connections of 128 KiB receive
  and 16 KiB send buffers, a static array in `start<>` of
  `platforms/web-host/uefi/include/vtr/web_host/uefi.hpp`), and the host's
  `fixed_buffer_pool`s in `platforms/web-host/uefi/src/host.cpp`: `rx_pool` 787,008,
  `conn_buffers` 655,616, `tx_pool` 524,736, `resp_buffers` 164,096, `reasm_pool` 37,120,
  `dhcp_pool` 16,640 (the fetcher's `resolver_pool` and `client_pool` too when it is
  selected). The qemu-aarch64 hello_web's .bss is 11,030,688.
- hello_minimal (kvm-x86_64, the same host with no option): .bss 7,483,428, of which
  `tcp_memory` is 4,718,592 (32 connections) and `conn_buffers` 655,616.
- The system page heap (`page_heap` in
  `libraries/core/allocators/include/vtr/allocators/pages.hpp`, decision 0040 item 2)
  serves one region and cannot grow. Each UEFI and kernel platform's `setup_memory`
  (`platforms/x86_64-uefi/src/entry.cpp`, `platforms/aarch64-uefi/src/entry.cpp`,
  `platforms/aarch64-kernel/src/entry.cpp`) carves `heap_bytes` from the platform's
  `memory_provider` at boot: 16 MiB by default (a weak definition), 4 MiB in the web
  host (`host.cpp`), 2 MiB in the kernel web app (`examples/web-app/kernel.cpp`). The
  Cortex-M and RV32 runtimes (`platforms/mps2-an505/src/runtime.cpp`,
  `platforms/riscv32-virt/src/runtime.cpp`) give it a 64 KiB static `page_region`.
- The provider concept (decision 0014, `provider.hpp`) is `allocate(n, align)` returning
  `std::expected<std::span<std::byte>, alloc_error>`, `deallocate(span, align)` and
  `page_size()`. The platforms' `memory_provider` is a `region_provider<N>` over the
  firmware's memory map: each region a `span_provider`, which carves front to back and
  takes back only its most recent allocation. Linux has `mmap_provider`
  (`hal/linux/allocators-hosted/`), the simulator `sim::faulty_provider`
  (`libraries/io/simulation/include/vtr/sim/memory.hpp`).
- Hosted, the `pages` and `untracked_pages` singletons are aligned `::operator new`.
- Every no-OS image with an MMU maps RAM by identity (x86_64: 1 GiB pages up to
  `max_mapped_ram`; AArch64: `hal/aarch64`'s tables), and DMA is identity and coherent
  (`identity_dma`, decision 0039): a buffer's virtual address is its bus address, and a
  buffer of several pages is physically contiguous because it is virtually contiguous.
- Pools: `buffer_pool` (`libraries/core/pools/include/vtr/pools/buffer_pool.hpp`) carves
  one caller span; `fixed_buffer_pool<Size, Count>` holds that span inline.
  `object_pool<T, N>` holds its slots inline (one user, an example). `fixed_frame_pool`
  and `frame_pool_set` (`coro/frame.hpp`) hold their blocks inline (the web app's mDNS
  frames). `block_arenas<A>` and `arena<Source>` already take blocks from an allocator
  of the family on each acquire (http's `default_arenas` is
  `block_arenas<default_pool>`, 33 KB blocks that go to tracked pages). `default_pool`'s
  per-CPU chunks come from `untracked_pages` on demand and are never returned.

## Alternatives

### A. The provider's interface

1. **Reserve and commit** (VirtualAlloc's two steps: reserve address space, commit
   pages in it as needed, decommit and release). It buys a contiguous virtual range that
   grows in place. With no OS here every image maps RAM by identity and DMA uses
   virtual addresses as bus addresses: a reserved range committed with scattered physical
   pages breaks DMA of any buffer larger than a page (a 16 KiB connection buffer, a
   64 KiB TSO frame) unless the drivers learn scatter lists or an IOMMU is set up.
   Building it means a second, non-identity mapping in every MMU platform's page tables,
   and page-table pages taken at run time (a fault path that today panics when the
   tables' pool is exhausted). On Linux, anonymous `mmap` already commits lazily (a page
   costs nothing until touched), so a separate commit step buys nothing there either.
   Cortex-M and RV32 have no MMU at all.
2. **Commit only** (decision 0014's concept as it is: `allocate` gives memory that is
   usable at once, `deallocate` gives it back). Every host can provide it; the
   identity map and DMA hold; growth is by taking more, not by extending a range.
3. **A concept with an optional reserve** (`reserving_provider` refining
   `memory_provider`): no user today; it would exist for a future non-identity heap.

### B. How the system page heap grows

1. **One reserved virtual range committed on demand** (follows from A1): rejected with
   A1.
2. **One fixed region, as today, sized larger**: is the fixed carve the owner rejects.
3. **A page heap over chunks taken from the provider on demand**: a fixed chunk size
   (2 MiB: the x86_64 large page, the AArch64 4 KiB-granule block), each chunk aligned to
   its size, with its side table and header in its own first page; chunks taken when the
   free stacks and the current chunk are empty, given back when wholly free.
4. **A buddy allocator over the provider's whole range**, with a side table for all of
   RAM carved at boot (Linux's `struct page` array): coalescing for free, but the table
   is a boot carve proportional to RAM (4 bytes a page: 256 KiB at QEMU's 256 MiB, 32 MiB
   at 32 GiB), and merging is not lock-free with the Treiber stacks of 0040 item 2.

### C. Giving pages back

1. **Never** (0040 today): an image holds its peak.
2. **At once**, on every free that empties a chunk or slab: a burst that frees and
   reallocates churns the provider.
3. **With one spare**: a pool or heap gives back an empty slab or chunk only when it
   already holds another empty one, so a steady load at a boundary does not churn.

### D. How a buffer pool grows

1. **A `buffer_pool` template over its page source** (`buffer_pool<A>`): every
   `buffer_pool&` parameter in the tree (stack, drivers, http, dhcp, mdns, ntp, the
   hosts) becomes a template or an erased reference.
2. **The non-template `buffer_pool` keeps its interface and grows through a pair of
   function pointers** set by a derived `paged_buffer_pool<A>` that names the source by
   type: the leases already release through a function pointer (`release_thunk`), so the
   erasure is at a boundary that exists; growth is rare (a slab at a time) and pays the
   indirect call only then.

### E. The TCP buffers

1. **A growing `tcp_memory` span**: the stack indexes connection `i`'s buffers at
   `i * (rx + tx)`, so a span cannot grow without moving live buffers.
2. **Each connection's receive and send buffers are leases from two pools the
   composition gives the stack** (`buffer_pool&`, like `tx_pool`), taken in `alloc_conn`
   and returned when the slot is freed.

### F. Hosted pages

1. **Aligned `::operator new`, as today**: the sanitizers see every run; but it is the
   general-purpose heap the owner excluded.
2. **The chunked heap over `mmap`**, the chunks from `allocators-hosted` through the
   same link-time hook as the platforms: no general-purpose heap. ASan and LSan no longer
   see each run (they see none of the pool's carving today either).
3. **2 in the Linux presets, 1 in the sanitizer presets**: one page source per preset,
   so a page-return bug that shows under 2 is not covered by the sanitizers.

## Decision

A2, B3, C3, D2, E2, F2 (F3 is an open question below). In order:

- **1. The page provider**: decision 0014's `memory_provider` concept stays the page
  provider's interface, with commit-only semantics: `allocate(n, align)` returns memory
  usable at once, `deallocate(span, align)` gives it back whole (the span `allocate`
  returned). There is no reserve step (alternative A1 and its reasons; revisit with a
  non-identity heap or an IOMMU). On a no-OS host the memory is identity mapped and
  DMA-able. Running out is `alloc_error::out_of_memory`, a value (decision 0096 item 4:
  exhaustion the caller can wait out); every layer above passes it up as a value (a null
  run, an empty lease), never a throw or a panic.
- **2. Chunk providers free what they give**: a provider used for growth takes back any
  chunk it gave, not only the most recent (`span_provider` and `region_provider` take
  back only the last). The no-OS platforms' provider becomes a chunk provider over the
  memory map's regions: a bump per region plus a free list of chunks threaded through
  the freed chunks themselves (no table). A multi-chunk run comes from a bump and goes
  back as single chunks (hazard below).
  Built (step (a)): `span_provider` itself gained the free list, and `region_provider<N>`
  stays a set of them, rather than a new type beside them. The three no-OS platforms'
  `memory_provider` is `region_provider<memory_regions_max>`, so the alias and every
  caller (the boot carve, the per-core memory, the NICs' DMA rings, the display's cells)
  stay as they are; `sim::faulty_provider` over a `span_provider` passes the contract's
  new cases unchanged; and a second type of the same shape, one that takes back only its
  last allocation, would have no user the free list harms. Each `span_provider` is one
  region: a chunk size (a constructor argument, a power of two; the page by default),
  its span trimmed to chunk boundaries, a bump, and a free list whose links live in the
  freed chunks' first bytes. Every allocation occupies whole chunks; one of up to a
  chunk, aligned to at most a chunk, pops the free list first; anything else comes from
  the bump, and the chunks an alignment skips go on the free list. A free that ends at
  the bump lowers it, and then takes off the list every chunk at its head that sits just
  below the bump (frees in order of address give a run back whole); any other free puts
  its chunks on the list one by one. A chunk goes back to the region it came from. No
  lock and no atomics: the caller serializes, as item 4's lock will. The platforms keep
  the page as their chunk until step (b) sets `VTR_ALLOC_PAGE_CHUNK_BYTES`; then each
  small allocation there (a DMA ring, the display's cells) occupies a whole chunk, which
  step (b) weighs (those could come from the page heap instead).
- **3. The system page heap grows by chunks** (`page_heap`, 0040 item 2, extended): its
  memory is chunks of `VTR_ALLOC_PAGE_CHUNK_BYTES` (2 MiB on the UEFI, kernel-board and
  hosted builds) aligned to their size, each with its side table (4 bytes a page) and a
  header (free-page count, next chunk) in its first page. Fresh pages come from the
  current chunk's bump; when it and the order's free stack are empty, the heap takes a
  chunk from the provider and installs it by compare-and-swap (0040 item 3's pattern),
  recycling the old chunk's tail onto the free stacks. Runs above half a chunk go to
  the provider directly and back to it on free. Page indexes are relative to the lowest
  address the provider can give (fixed at install), so a link or a head still packs an
  index with a version tag; a run's chunk is its address masked to the chunk size.
  Built (step (b)): `chunk_page_heap<Sync, Source, ChunkBytes>` in `chunk_heap.hpp`, a
  type beside `page_heap` (which the no-MMU builds keep, item 6) rather than a mode of
  it, so a build with `VTR_ALLOC_PAGE_CHUNK_BYTES` 0 instantiates none of it. The source
  hooks name no lowest address, so the base is fixed at the first install as the lowest
  the 32-bit index can reach from it: half the index range (8 TiB) below the first chunk,
  or 0; a chunk outside the window is given back at once and counted as a refusal (a
  hosted mmap may land anywhere in 128 TiB; a no-OS RAM map is far smaller). The header
  counts the pages callers hold (the free count's complement). The bump is one word, the
  current chunk's next fresh page, so carving stays one compare-and-swap; only the
  lock's holder installs, so the install is an exchange of that word, which a racing
  bump's compare-and-swap then fails. The links are plain words read and written
  through `atomic_ref`, so installing a chunk writes none of them. Pointers are 64 bits.
- **4. Wholly free chunks go back**: a chunk whose free-page count reaches its total is
  given back to the provider when the heap already holds another wholly free chunk (C3).
  Giving it back takes every order's stack with one exchange (0040 item 5's take-all),
  pushes back the runs of other chunks, and releases the chunk; a pop racing with it finds
  its stack empty and takes fresh pages (a transient overdraw, never a corruption).
  Provider calls (take and give back) are serialized by a spin lock held only for the
  call, never in an interrupt handler or across a `co_await`; with `VTR_ALLOC_MAX_CPUS` 1
  it is `local` and compiles to nothing. Built (step (b)): deallocate lowers the chunk's
  count before it pushes the run, and the free that brings it to zero pushes under the
  lock and tries the give-back. The give-back holds the lock for its take-all and walk as
  well as the call (two give-backs at once would each find part of a chunk and miss it);
  pops and pushes stay lock-free beside it. It counts the chunk's pages in the stacks it
  took: all of them there means no caller holds one and no pop is about to (a pop that won
  its compare-and-swap holds its run; one that lost reads only a link). The spare is known
  by its count, and replaced without a walk when it is in use again. The current chunk is
  never given back nor made the spare; when it retires (its tail recycled) it is tried. A
  pop that read a head before the take may read a link in a chunk given back, then fails
  on the tag: the source must leave such a chunk readable, which the identity-mapped
  platforms do, and the hosted source does by releasing a chunk's pages (`MADV_DONTNEED`)
  and keeping it mapped for reuse.
- **5. The page source is a link-time hook**: `pages.hpp` declares the two functions the
  system page heap takes chunks from and gives them back to; the platform defines them
  over its provider (as it defines `vtr_cpu_index()`), `allocators-hosted` defines them
  over `mmap` (2 MiB-aligned by over-mapping and trimming), and the amendment "a hosted
  program's page source comes with `allocators`" says how a hosted program links that.
  `install_system_pages(region)` and `heap_bytes` are removed. Built (step (b)):
  `take_system_chunks(bytes, align)` and `give_system_chunks(p, bytes)`;
  `platforms/uefi-common/src/runtime.cpp` defines them over `platform::memory()` for the
  three UEFI and kernel platforms, whose provider's chunk is now
  `VTR_ALLOC_PAGE_CHUNK_BYTES`. `install_system_pages` stays only where the chunk is 0,
  for step (c). The small allocations item 2 named (the NICs' DMA rings, the display's
  cells, the storage demo's rings and buffers) take `alloc::pages_provider` (the tracked
  pages as a memory provider) instead of a whole chunk of `platform::memory()`; the cores'
  stacks (one allocation under a chunk) stay on `platform::memory()`.
  `platforms/uefi-common/demo/memory_demo.cpp` (moved from x86_64-uefi, now built on both
  UEFI platforms) checks growth and give-back, and the SMP demo's short-of-memory case
  takes every chunk itself instead of a small `heap_bytes`.
- **6. Hosts without an MMU keep one region, which is all free RAM**: Cortex-M and RV32
  builds set `VTR_ALLOC_PAGE_CHUNK_BYTES` to 0, which selects today's single-region
  layout and none of items 3 and 4's code. The region is every byte from the end of
  `.bss` to the bottom of the main stack, from the linker script's symbols, not a static
  array. The macro is part of the allocators' configuration symbol
  (`VTR_ALLOC_DEFINE_CONFIG`), so translation units built with different values do not
  link.
  Built (step (c)): both scripts kept the main stack directly after .bss, so neither had
  free RAM between the two. `platforms/mps2-an505/link.ld` now places the 16 KiB main
  stack at the top of RAM (MSPLIM at its bottom) and `platforms/riscv32-virt/link.ld`
  the 512-byte PMP guard and the stack there; each defines `__pages_start` (the end of
  .bss), `__pages_end` (the stack's bottom, or the guard on RV32) and `__pages_bytes`, an
  absolute symbol whose address is the size, with a link-time assert that .bss does not
  reach the stack. `runtime.cpp` installs that region; the 64 KiB `page_region` arrays
  are gone. The constrained demos check the region against the sections' own symbols and
  drain the page heap after the run (2,076,944 bytes on `mps2-an505`, 503,808 on
  `riscv32-virt`, all but 24,848 and 28,672 handed out); the frames demos size their
  chain from the region. Cost (`footprint.py diff --symbols` against the merge base):
  .bss -81,808 on both images (the array and its alignment padding); .text +136 on
  `cm_constrained_demo` and +144 on `rv_constrained_demo`, of which the demos' own check
  is +124, `setup_pages` +12 on Cortex-M (the page heap's `init` no longer folds over a
  constant size) and `frame_pool_bytes` +2 and +6 (the absolute symbol's load).
- **7. Buffer pools grow by slabs** (D2): `buffer_pool` keeps its interface
  (`try_acquire`, leases, `pool_stats`) and gains growth through two function pointers;
  `paged_buffer_pool<A = alloc::pages>` supplies them. A slab is a run of pages from `A`:
  for a buffer of up to an eighth of 64 KiB, a 64 KiB run holding a header (the pool, the
  free count, one state byte per buffer) and the buffers; for a larger buffer, one run of
  exactly the buffer's pages rounded to a power of two, its state byte kept in the page
  heap's chunk header (a byte a page, beside the side table), so a 128 KiB receive buffer
  costs 128 KiB. A double release and a foreign pointer still panic. An empty pool takes a
  slab; `A` refusing is an empty lease and `acquire_failures` counted, as an exhausted
  pool is today. A slab with no buffer leased goes back to `A` when the pool holds another
  free slab's worth of buffers (C3). The span constructor stays for memory a caller owns
  (a test's array, a device window); `fixed_buffer_pool` stays for tests only, and no
  composition under `platforms/` or `examples/` names it (a lint). Built (step (d)):
  `paged_buffer_pool<A>` (`paged_buffer_pool.hpp`), `A` any allocator of the family
  (`alloc::pages` by default; a stateful one as `allocator_ref`). The large buffer's state
  byte: the brief for (d) first settled the open question for a small per-run tag API in
  the page heap, rather than the pool reading the chunk header's layout; at build both
  were dropped for a record per large buffer (decided by Claude under the delegation,
  2026-12-16). Neither page-heap form covers every `A` the pool takes: the sanitizer
  presets' `pages` is `::operator new` (no chunk header), the no-MMU `page_heap` has no
  such byte, runs above half a chunk come from the source with no header, and a span
  provider or a test's allocator has none; and a tag found by masking a released pointer
  reads memory the pool may not hold when the pointer is foreign. So each lease's context
  is its buffer's slab header: for a small buffer the header at its 64 KiB slab's start,
  for a large one a 56-byte record (the same header and one state byte) in a 4 KiB record
  page from `A`, 72 to a page, given back with its last record. A release checks the
  pointer against that slab's buffers and the state byte, so a foreign or misaligned
  pointer and a double release panic with no read outside the pool's own memory; a second
  release after the slab went back reads freed memory (a hazard in the README). A 128 KiB
  buffer costs 128 KiB of pages plus its 56-byte record. The base pool's free nodes carry
  the buffer's state byte and the lease context, so the acquire fast path is the same code
  for both pools and does no division (`pools_bench` under `insn.py`: a transmit frame's
  life 172.2 instructions against 223.2 before). The one spare: a slab that empties goes
  back when the pool's other free buffers fill a slab, else it is kept, and a release into
  the current slab gives the kept one back under the same rule; the current slab is never
  given back, so an idle pool holds it and at most one spare. Since 2026-12-28 a buffer of
  another slab that comes back while the current slab has none free waits on the pool's
  own list for the next acquire, one at a time; its slab counts it as leased meanwhile,
  and the last buffer to come back never waits there, so the bound holds. Measured against
  main (`footprint.py diff --symbols`), with no composition naming the paged pool yet
  (step (f)): on kvm-x86_64 hello_web .text -6,352 (symbols -6,338) and hello_minimal
  .text -1,024 (symbols -1,061), .data +128 on both (two function pointers in each pool
  object); on qemu-aarch64 hello_web .text -6,144 (symbols -5,952, .data +144) and
  hello_minimal .text +0 (symbols -340, .data +120); .bss +0 on all four: the base pool's
  acquire is shorter, and its span constructor is out of line, one copy for every static
  initializer. The paged pool's own members total about 2.4 KB in `pools_bench`
  (linux-clang; `take_slab` 1,011 with the record page inlined, `release` 446), against
  item 14's estimate of 600 bytes for slab growth and give-back. Built (step (f), the
  slab's header): every slab's header is a record, whatever the stride (decided by Claude
  under the delegation, 2026-12-17, over a header in the slab below a stride of 1 KiB and
  a record from 1 KiB up). With the header at the slab's start, a run of a power-of-two
  size held one buffer fewer than it fits when the stride divides it (31 of 32 at 2 KiB,
  15 of 16 at 4 KiB: the receive and transmit pools and the response buffers, 3 to 6% of
  each slab). A record holds the 48-byte header and one state byte a buffer (up to 1,024
  at a 64-byte stride, three such records a page), so a slab's run is exactly
  `slab_bytes / stride` buffers at any stride; one form deletes the in-slab header's fit
  loop (the 302-byte constructor) and its branch in taking and giving back a slab. Its
  cost: a pool's first slab also takes a 4 KiB record page, which a pool of small strides
  (the NTP service's 128-byte buffers) did not need before; the threshold would have kept
  that page and both code paths. In `pools_bench` (linux-clang) the members fell from
  2,271 to 2,123 bytes. Built (after step (f), small pools): a slab is sized to its
  stride, and its record comes from `alloc::default_pool` (both, approved by the lead,
  2026-12-17). A slab is the smallest power-of-two run of pages holding four buffers, a
  page at least (`slab_count`): 32 buffers of 128 bytes in a page, 4 of 2 KiB in 8 KiB, 4
  of 8 KiB in 32 KiB; a stride above 8 KiB is a run of its own. A record is one fixed size
  (`detail::slab_record_bytes`, 112 bytes: the header and a state byte for each of a
  page's 64-byte buffers), so `default_pool`'s bucket is chosen at compile time; a record
  freed on another CPU goes to its owner's inbox (a test gives a slab back on another
  thread and sees two remote frees). The two options apart, from the layouts: sizing alone
  leaves a used 128-byte pool a page of buffers and a 4 KiB record page (8 KiB, against
  the target of its old 1 KiB plus a page); records from `default_pool` alone leave it a
  64 KiB slab. Together, measured: the hosted test of a used and emptied pool holds 4,096
  bytes of buffers at 128 bytes and 8,192 at 2 KiB, and the image's memory report (now
  `/metrics`' memory gauges) at idle showed the NTP pool at 4,096 bytes and DHCPv6's and
  mDNS's at 8,192 each (the slab and its 112-byte record; at most one spare beside them).
  The pool's members in hello_web fell to 1,355 bytes on kvm-x86_64 and 1,428 on
  qemu-aarch64 (`nm`; `release` 467 and 396, `take_slab` 287 and 284), still above item
  14's 600. A slab's fixed cost fell (about 290 instructions against 321 in
  `pools_bench`), but a churn loop that takes and gives back a slab per four buffers pays
  it more often: 186.6 instructions a buffer against 132.4 with 64 KiB slabs. With doubly
  linked slab lists and a 32-bit index division, `release` is 327 bytes on kvm-x86_64 (the
  destructor 93, `give_slab` 146).
- **8. TCP buffers are leases** (E2): the stack takes a receive pool and a send pool
  (`buffer_pool&`, of the configured `tcp_rx_buffer` and `tcp_tx_buffer` sizes) instead of
  `tcp_memory`; `alloc_conn` leases both and the slot's release returns them;
  `tcp_memory_needed` is removed. No buffer for a new connection is exhaustion: the SYN is
  dropped and counted in `tcp_syn_dropped` (the peer retransmits; back-pressure), or
  answered with a SYN cookie where those are on, and an active open ends with the stack's
  existing no-slot outcome (`no_buffer_space`), as when every slot is taken. The
  connection limit stays the bound, as the rule before this one says; by item 15 it is a
  run-time value. Built (step (e)): the two pools are `net::tcp_pools` (a receive and a
  send `buffer_pool*`, `{}` for a stack without TCP; the constructor asserts their buffer
  sizes), passed where the span was. `alloc_conn` takes the slot, then the receive lease,
  then the send lease; a refusal gives the slot back and, since 2026-12-29, takes one
  place back in decision 0064's order, as a full table does: the buffers that frees go
  back to the same pools, so the one try after it is served. (Before, a refusal reclaimed
  nothing, and a flood whose half-open connections held the memory kept every real client
  out.) A slot holds each buffer as a lease's parts (`detail::held_buffer`, 24 bytes)
  rather than a 40-byte lease: two leases would make an IPv6 slot 2,076 bytes and 32 of
  them 66,432, which the page heap rounds to 128 KiB; as built 32 are 65,408 (asserted in
  `stack_tables.cpp`). Every composition's pools are `paged_buffer_pool`s over the system
  pages (the twins' and tests' too). Measured against main
  (`footprint.py diff --symbols`): hello_web .bss -7,077,888 on kvm-x86_64 and
  qemu-aarch64, .text +3,456 and +2,048 (symbols +3,760 and +3,028 besides `tcp_memory`);
  hello_minimal .bss -4,718,592, .text +3,440 and +2,048. Over item 14's 200 bytes for the
  leases: `paged_buffer_pool<>`'s members (about 2.3 KB on x86-64: `take_slab` 1,011,
  `release` 467, `give_slab` 279, its constructor 222, `grow` 178, its destructor 143),
  which no image linked before, and `alloc_conn` +628.
- **9. Object pools and frame pools**: `object_pool<T, N>` becomes a pool of `T` with no
  `N`, slabs from `A` as in item 7. Compositions stop using `fixed_frame_pool` and
  `frame_pool_set` (the web app's mDNS frames take `bucket_pool<alloc::pages>` or the
  default pool); the two types stay in `coro` over a caller's span only if a test or a
  library still needs them, otherwise they go.
  Built (step (g)): `object_pool<T, A = alloc::pages>` is a typed face over a
  `paged_buffer_pool<A>` of `sizeof(T)`-byte buffers (item 7's slabs, records from
  `default_pool` and give-back with one spare, no third slab machinery): `acquire(args...)`
  builds a `T` in a slot and returns a `pool_ptr<T>` holding the slot's release function
  and slab, so `create`, `destroy` and `capacity()` went (a slot's release needs that slab,
  which a raw pointer does not carry); a refusal is an empty handle with nothing
  constructed, and a constructor that throws gives its slot back. An acquire and release
  costs what the paged pool's does (`pools_bench` under `insn.py`, linux-clang: 65.8
  instructions, `release` 40 of them). No image names it. A separate frame pool is not
  needed at all (decided by Claude under the delegation, 2026-12-17): `default_pool`'s
  per-CPU buckets serve a frame in O(1) like any small block, grow from the pages and,
  since item 10's give-back, return empty chunks, which is everything a frame pool of
  fixed classes did except holding its peak from boot; a bounded set per composition
  would be a second sizing guess beside the protocol limits that already bound the
  frames. So the web app's `frame_pools` (every frame of the app's, not only mDNS's)
  became `web_app::frame_source`, the default pool, and `fixed_frame_pool` and
  `frame_pool_set`, left with no user, were removed; tests that counted frames through a
  set count them through `vtr::testing::counting_frames`. The twin's "coroutine frame
  classes empty" shortage went with them: a frame is refused only when the pages are,
  and that panics. `/stats`' `frames.*` is the default pool's counters (the images'
  duplicate `platform_frames` group went). Measured against the merge base
  (`footprint.py diff --symbols`): `web_app_uefi` .bss -942,080 on kvm-x86_64 and
  qemu-aarch64 (the set's blocks in `run_services`' statics), .text -1,136 and -1,804,
  .rodata -1,584, .data -32; hello_web, which used the default pool already, +0 on both.
- **10. Arena sources need no change of their own**: `block_arenas<A>` and `arena<Source>`
  take a block from their allocator on each acquire and give it back on release; with
  items 3 and 4 that reaches the provider. `default_pool` and `cpu_arena` keep their
  per-CPU chunks for the program's life (0040: a CPU's free lists hold blocks from every
  chunk, so a chunk cannot be known empty without a count per chunk); that is the one pool
  here that does not give pages back, recorded as a hazard. Built (`default_pool` gives
  its chunks back, decided by Claude under the delegation, 2026-12-16: no exception to
  memory following load): a CPU's arena chunks are tracked pages
  (`chunk_carver<pages, local>`), and each chunk's header counts its blocks carved and its
  blocks out: raised on a carve and on a pop from a free list, lowered on a push. The
  current chunk counts one more while it is current, so a block taken and freed on a
  lightly used CPU never empties it; when the bump moves on the count drops by one, and a
  chunk then at 0 is handled at once. A block freed on another CPU stays counted until its
  owner merges the inbox, so no chunk goes back while an inbox holds a pointer into it. An
  empty chunk is kept as the CPU's one spare with its blocks on the free lists (no walk,
  and no recarving when a load hovers at a chunk boundary) unless the spare is held and
  empty too; then the chunk's blocks are unlinked from the free lists (a walk that stops
  once the carved count is found; replaced by decision 0235, since the walks of a burst
  freed in a scattered order were quadratic) and it goes back to the pages. A CPU whose
  blocks are all back holds its current chunk and at most one spare. Cost,
  `allocators_bench` under `insn.py --by-function` (linux-clang) against main: allocate
  and free of 256 bytes, at either bucket path, 36.7 to 40.7 instructions (+4.0: the
  allocation's mask and increment, 18 to 20, the free's decrement and test, 18 to 20), a
  block freed on another thread, merged and reused 100.6 to 113.2, the local carver's
  allocate 53.4 to 57.4 (the two counts), the concurrent carver's 59.4 unchanged. With
  allocation's fast path inlined into each caller the first fell to 30.7, but hello_web's
  .text grew 12,064 bytes on kvm-x86_64 (coroutine ramps no longer inlined), so
  `pool_allocate` stays out of line. Made a leaf with its cold paths out of line (no
  registers saved), the three fell to 34.7, 82.6 and 29.4. hello_web
  (`footprint.py diff --symbols` against main): .text +1,888 on kvm-x86_64 and +4,096 on
  qemu-aarch64 (symbols +1,708 and +2,364: the give-back's `chunk_emptied`, `keep`,
  `unlink_within` and `give_back`, 463 and 532 bytes; the carver's allocate +183 and +156
  with the counts and tracked pages; a free site a few bytes more).
- **11. The simulator injects refusals at the pool** (*void since decision 0295*: the
  twins no longer run without memory): `sim::faulty_allocator<A>` (an allocator of the
  family that refuses with a probability or after a count, as `faulty_provider` does for
  providers) is the `A` of the twin's pools; the twin runs with it refusing and shows
  back-pressure (dropped SYNs, fewer receive buffers posted, retries), not a failure.
  `faulty_provider` stays for the provider contract. Built (step (h)):
  `sim::faulty_allocator<A = alloc::pages>` (simulation's `memory.hpp`) refuses with a
  seeded probability, after a count of runs, or beyond a number of pages held (which
  recovers by itself as runs come back), until `recover()`, and counts its refusals and
  the runs and pages it holds. It is not copied: pools take it as `allocator_ref`. Every
  simulated host (`sim_network.hpp`) has one, the source of its frame and receive pools
  (now `paged_buffer_pool`s, where they were fixed pools of 256) and its TCP pools; the
  hello-web twin's `hello_web_pages_twin` shows the back-pressure and the recovery to a
  never-refused twin's holdings. The request arenas' heap is refused through
  `arena_memory`'s take and give over a `faulty_allocator<default_pool>`. The web-app
  twins' boards (`m1_sim*`) take every pool's slabs, the TCP pools' included, from one
  `faulty_allocator` per app host (`examples/web-app/sim/host.hpp`'s `host_pages`), each
  pool through a `twin_pages` view that can also refuse that pool alone (the twin's
  `starve`, which a shared allocator cannot tell from another pool's take); the arenas'
  heap through another. Their `_application_pages` shortage shows new clients served with
  the buffers of connections that ended, `_request_arena` the 503s, and both the host back
  at its quiet point's pages after.
- **12. What stays static, and why**: the page tables (`table_pool`, built before any
  provider exists and needed to map what the provider gives), the main stack and its
  guard, the IST stacks, the IDT, the GDT and TSS (the CPU needs them before memory
  exists, and each has one fixed size), the exception slots (`cxxabi` states: four per
  core, needed when allocation itself fails), driver objects of one fixed
  size (the virtio NIC's queues, sized by the device's ring), and small fixed buffers
  that are part of an object (an mDNS name table, a TLS record header). None is a pool.
- **13. Migration order**, each step a commit that builds and passes on its own:
  (a) the chunk provider (item 2) and its contract tests; (b) the system page heap's
  growth and give-back (items 3 to 5) on the UEFI, kernel-board and hosted builds,
  `heap_bytes` and `install_system_pages` removed; (c) the no-MMU free-RAM region
  (item 6), the `page_region` arrays removed; (d) `paged_buffer_pool` and its tests
  (item 7); (e) the TCP pools (item 8), `tcp_memory` removed from every composition;
  (f) the web hosts' and examples' pools (below); (g) frame and object pools (item 9);
  (h) the twin's refusing allocator (item 11) and the lint of item 7; (i1) to (i4) the
  stack's run-time tables (item 15), (i4) after (b) and (e).
  The static arrays that go, with their files:
  - `platforms/web-host/uefi/include/vtr/web_host/uefi.hpp`: `tcp_memory`;
  - `platforms/web-host/uefi/src/host.cpp`: `conn_buffers`, `resp_buffers`, `dhcp_pool`,
    `tx_pool`, `reasm_pool`, `rx_pool`, `resolver_pool`, `client_pool`, `heap_bytes`;
  - `platforms/web-host/uefi/include/vtr/web_host/host_test_services.hpp`: `tso_pool`;
  - `platforms/web-host/uefi/include/vtr/web_host/host_ntp.hpp`: `resolver_pool_`;
  - `platforms/web-host/linux/include/vtr/web/app.hpp`: `resolver_pool`, `client_pool`,
    `conn_pool`, `resp_pool`;
  - `platforms/web-host/linux/include/vtr/web_host/host_mdns.hpp`: `pool_`,
    `events_pool_`; `platforms/web-host/linux/include/vtr/web_host/host_ntp.hpp`:
    `resolver_pool_`; `platforms/web-host/linux/src/main.cpp`: `signal_pool`;
  - `platforms/web-host/common/include/vtr/web_host/ntp_service.hpp`,
    `native_ipv6.hpp`, `native_mdns.hpp`: each `pool_`;
  - `examples/web-app/kernel.cpp`: `conn_pool`, `resp_pool`, `mdns_pool`, `dhcp_pool`,
    `tx_pool`, `reasm_pool`, `rx_pool`, `tcp_memory`, `heap_bytes`;
    `examples/web-app/linux_tap.cpp` and `examples/web-app/rpi.cpp`: their pools and
    `tcp_memory`; `examples/web-app/app.hpp`: the mDNS `frame_pool_set`;
  - `examples/multiqueue-http/uefi.cpp`: `tcp_memory`; `examples/reverse-proxy/proxy.cpp`
    and `examples/hosted-http-client/client.cpp`: their pools;
  - `platforms/mps2-an505/src/runtime.cpp`, `platforms/riscv32-virt/src/runtime.cpp`:
    `page_region`; the platforms' and demos' `heap_bytes` definitions
    (`platforms/uefi-common/demo/smp_demo.cpp`,
    `platforms/uefi-common/demo/memory_demo.cpp`, moved there at step (b), whose check of
    `heap_bytes` becomes a check of growth).
  Simulations and tests (`examples/*/sim*.cpp`, `tests/`) may keep span-backed pools.
  Built (step (f)): every pool in the list, and those of `examples/multicore-http`,
  `multiqueue-http`, `multiqueue-echo`, `https`, `sntp-tool` and the AArch64 kernel
  platform's demos, is a `paged_buffer_pool` over the system pages; the hosts' two TCP
  pools come from one helper (`net::tcp_buffer_pools<A>`). `https_server`'s TLS slots, a
  member array of `max_https_connections` (985,456 bytes of hello_web's .bss) not in the
  list, are taken from the request arenas' heap per admitted connection and given back
  when it ends (the lead's direction, 2026-12-17): the budget bounds them; a refused one
  closes the connection (`https_stats::slot_refusals`). The paged pools' constructors are
  `constexpr`, so a static pool is constant-initialized (176 bytes of .data each, no
  initializer code). The Pi twins run the image's pools (`rpi_app.hpp`), so their page
  source is the composition's parameter and the twin's refuses while it starves a pool:
  item 11's refusing allocator for those boards only. Measured against main
  (`footprint.py diff --symbols`, 2026-12-17): hello_web .bss 3,768,357 to 548,901 on
  kvm-x86_64 and 3,850,400 to 626,848 on qemu-aarch64, .text -1,184 and -2,048;
  hello_minimal .bss 2,699,329 to 516,161 and 2,781,361 to 594,097, .text -1,024 and
  -2,048. The paged pool's own members in hello_web are 2,152 bytes on kvm-x86_64 and
  1,656 on qemu-aarch64, against item 14's 600. A small pool that has been used keeps a
  64 KiB slab and its record page (the NTP service's 128-byte pool: 1 KiB fixed, 68 KiB
  once used). The request arenas keep heap pages with a spare: `http_bench`'s round trip
  is 3,365.2 instructions with them and 3,516.3 over a 4 KiB `paged_buffer_pool`, whose
  idle cost is a slab, not a page. Measured since (item 7's small pools): committed
  memory is read, not computed, from `chunk_page_heap::gauge()` (the chunks' pages taken,
  held and free, a walk of the free stacks on request, no counter on allocate or free).
  `/metrics`' memory gauges (decision 0116 amendment A3) give it and each pool's buffers,
  and `hello_web_qemu` reads them at idle; on 2026-12-17, from the console report they
  replaced: 2,048 KiB taken, 1,192 KiB held and 852 KiB free on kvm-x86_64 (1,176 and
  868 on qemu-aarch64), the device's 260 receive buffers (532,480 bytes) the largest pool.
- **14. Pay-for-use**: a program that names no `paged_buffer_pool` or growing object
  pool links none of item 7's or 9's code (templates, instantiated on use). A no-MMU
  build (item 6) links none of items 3 and 4: +0 bytes of .text, measured by the
  Cortex-M and RV32 footprint gates at step (c). On the UEFI, kernel-board and hosted
  builds the system page heap's growth is not an option but the platform's (the owner's
  direction), so every image there pays it, hello_minimal included: hello_minimal is a
  web app on the UEFI host and selects the host's pools, so it is not a program that
  "does not opt in". Estimate for hello_web and hello_minimal on kvm-x86_64, each:
  .text +1.5 to +3 KB (growth and chunk install about 500 bytes, give-back about 400,
  slab growth and give-back about 600, the TCP leases about 200, against the measured
  `page_heap<concurrent>::allocate_order` 462 bytes, `allocate_untracked` 466 and
  `stack::alloc_conn` 1,062, which the new paths resemble in shape); .bss -9,263,104
  bytes for hello_web and -6,903,808 for hello_minimal (its `tcp_memory` and six host
  pools), and the 4 MiB boot carve gone.
  An idle hello_web then holds the receive buffers posted to the device (256 of 2 KiB),
  the chunks its frames and arenas have touched, and the stack's tables (item 15). The
  estimate is checked with `footprint.py diff --symbols` at step (b) and step (e), on
  kvm-x86_64 and qemu-aarch64, and the README's .bss line is remeasured.
  Measured at step (b) (items 3 to 5 alone), symbols against the merge base: hello_web
  +2,120 bytes on kvm-x86_64 and +2,492 on qemu-aarch64, hello_minimal +2,302 and +2,652
  (.text sections +2,304, +2,048, +2,496 and +4,096, the last rounded to a page). The
  chunk heap's members total 3,586 bytes on x86-64 (`grow` 1,258, `allocate_order` 652,
  `allocate_untracked` 642, `give_back` 623, `deallocate_order` 411), against `page_heap`'s
  928 they replace, plus the two source functions (367) and `span_provider::deallocate`
  (333), less 567 of boot code and `region_provider::allocate` (134). .bss is unchanged:
  the boot carve came from `memory()`, not .bss, and the system heap object shrinks from
  288 to 136 bytes; the .bss drops are items 7 and 8's.
- **15. The stack's tables are sized at run time** (the owner, 2026-12-16, answering the
  second open question; it replaces this record's first answer, which kept them static
  as `sized_stack<Limits>`): the TCP connection table and the stack's other per-entry
  tables take their memory from the page source at run time, sized from a run-time
  connection limit, not a compile-time `Limits`. A Raspberry Pi image discovers the RAM
  it has and fills it; the library sits between embedded and general purpose, and
  sizes that depend on the machine are run-time values. A build may still fix a limit
  (a test, a small no-MMU board); the default is the machine's. Per-connection state
  stays bounded by the protocol limits. The design:
  - *The tables today.* `sized_stack<L>` derives from `stack::storage<L>`, which holds
    every table as a `std::array` sized by `stack_limits`; the base `stack` already
    reaches each through a `std::span` (`stack::tables`), so no hot path indexes a
    template array. The stack also uses `L` to pick its protocol hooks (`hooks_for<L>`: a
    zero `connections`, `reassembly` or `ipv6_addresses` links none of that protocol's
    code). hello_web's object (`start<>`'s `st`, kvm-x86_64, limits 48, 5, 8, 16, 4, 8, 4,
    4, 4, 8, 4, 2, 2, 4, 8) is 105,664 bytes: the `stack` base 2,640 (its ARP
    `neighbor_cache<16>` and state) and the storage 103,024. Entry sizes (a probe of
    `sizeof` on linux-gcc, the same on the image; total in hello_web):

    | Table | Sized by | Entry | hello_web |
    |---|---|---|---|
    | `conns` (`conn_slot`: `tcp::connection` 1,488, lent leases, waiters) | `connections` | 1,904 | 91,392 |
    | `conn_index` (4-tuple hash, `int16`) | `bit_ceil(2 * connections)` | 2 | 256 |
    | `timer_heap`, `due` (`uint16` slot numbers) | `connections` | 2 + 2 | 192 |
    | IPv6 `conns` (`conn_addrs`) | `connections` | 36 | 1,728 |
    | `listeners` (accept backlog of 8 inside) | `listeners` | 32 | 160 |
    | `udps` (receive queue inside) | `udp_sockets` | 504 | 4,032 |
    | IPv6 `udp_errors` | `udp_sockets` | 32 | 256 |
    | `pending` (frames awaiting ARP) | `arp_pending` | 48 | 768 |
    | `reasm` (IPv4) | `reassembly` | 144 | 576 |
    | `path_mtus` | `path_mtus` | 16 | 128 |
    | `groups` and IGMP state | `groups` | 24 (+128) | 224 |
    | `routes` | `routes` | 12 | 48 |
    | IPv6 addresses, neighbors, routers, prefixes, pending, groups, destinations | `ipv6_*` | 56, 48, 24, 32, 64, 48, 72 | 2,256 |
    | IPv6 `reasm`, state | `ipv6_reassembly` | 168 (+672) | 1,008 |

    A connection costs 1,952 bytes of tables (slot, IPv6 addresses, index, heap entries),
    against 147,456 of the hello_web host's TCP buffers (128 KiB receive, 16 KiB send).
  - *What becomes run-time.* Every count in `stack_limits` becomes a run-time value given
    to the constructor; the compile-time part shrinks to which protocols are linked, a
    new `stack_protocols` (TCP, IPv4 reassembly, IGMP, IPv6) that selects the hooks as
    zero limits do today, so `netstack_udp_only` and `netstack_all_protocols` keep their
    meaning. Only the connection table and its parallel arrays depend on the machine; the
    rest are counts the application's options and the link choose (listeners, sockets,
    groups, routes, IPv6 addresses, the caches, reassembly slots), each a few hundred
    bytes. These stay constants, as protocol or per-object bounds that no machine size
    changes: the accept backlog of 8 a listener (gone, 2026-12-29: it refused the SYN of
    every client past the eighth that waited, so in a burst a client tried again after a
    second; completed connections wait in their listener's list, as many as
    `connections` permits), a UDP socket's receive queue, a connection's lent
    ranges (`tcp::send_buffer::max_ranges`), the ARP cache's 16 entries (an evicting cache
    of the link's neighbors: its size bounds lookup work, not what the machine holds),
    MLD's query sources. Slot numbers are 32-bit and there is no fixed ceiling on
    connections (the owner, 2026-12-16: "16,384 connections is very small for a modern
    server. We must support any number of connections with a runtime configured
    limit"): the limit is a run-time value, and nothing in the stack's types bounds it
    below what memory allows (+6 bytes a connection of the limit in the sized-once
    arrays, against 16-bit numbers).
  - *Sized once, or grown.* The two are combined by what each table is. Sized once at
    construction, from the run-time limits, in one run of pages from the stack's page
    source: every table but the connection slots, and the connection limit's parallel
    arrays: `conn_index`, `timer_heap`, `due`, the slots' generations (moved out of
    `conn_slot`), a free-slot bitmap and the chunk directory, about 12 bytes a
    connection of the limit. Grown in chunks: the connection slots, with their IPv6
    addresses beside them, in chunks of up to 32 slots (a power of two; fewer when the
    limit is smaller) in one 64 KiB page run (32 slots: 62,080 bytes). The reasons:
    - Hot path: a span stays a span; the slots become `chunks_[i >> shift_][i & mask_]`,
      one dependent load from the directory more than `conns_[i]` on each slot lookup
      (a segment's, a handle's), estimated +2 to +4 instructions, and no rehash ever.
    - The timer heap (decision 0093): the stack's per-connection heap is sized once to
      the limit, so it still holds at most one entry a connection and arming still
      cannot fail. Growth fails only in taking a slot, which already has an outcome.
    - Generation IDs: handles are `{index, generation}`; the generations live in the
      sized-once array, so a chunk given back and taken again never restarts a slot's
      generation and a stale handle never matches a new connection.
    - Address stability: a slot never moves (waiters, `write_op` and lent leases point
      into it), which rules out growing one contiguous table by copying.
    - Memory follows load (this record's rule): a listening, idle stack holds its
      sized-once run (about 12 bytes a connection of the limit) and no chunk. A new slot
      is the lowest free bit, so the top chunks drain; a chunk whose slots are all free
      goes back when another free chunk is held (C3). Sized once at the limit instead
      would hold 1,952 bytes a connection of the limit from boot, idle (195 MB at a
      limit of 100,000).
    - Exhaustion is the existing value: a chunk the page source refuses is a full table
      (a SYN dropped, counted in `tcp_syn_dropped`, or a cookie; an active open's
      `no_buffer_space`), as item 8 does for a refused buffer. The sized-once run is
      taken at construction: refused, the constructor throws `out_of_space` (a boot that
      cannot hold its own tables is not exhaustion to wait out; decision 0096 item 4).
    - Scans: the stack walks the whole table in eight places; at thousands of slots,
      those that run per packet or per open (`alloc_conn`'s reclaim passes on every SYN
      at a full table, `ephemeral_port`'s check of each candidate port,
      `refill_backlog`, `retry_blocked_output`) become lists or indexes, or a SYN flood
      at a full table of hundreds of thousands of slots costs a pass over all of it per
      SYN; nothing per packet or per open may be linear in the limit. Walks of the
      grown chunks only remain for the rare paths (stats, abort all).
    - Pay-for-use: which protocols link stays compile-time, so a UDP-only stack links no
      chunk code. A stack with TCP pays the growth path on every host, the owner's
      direction; a fixed limit (a test, a no-MMU board) uses the same path, one code to
      test. No no-MMU image links the stack today.
  - *The limit is configured, not derived from memory* (the owner, 2026-12-16: "total
    connection count, and total request size, are the two limiting factors. there will
    be no 'connections take half of system memory' type limit: that is entirely
    unscalable with regard to balancing the entire system"; then, refining it: "rather
    than 'total request size' -- the limit is 'total request headers (including request
    line) size'. the 'total request size' (content-wise) doesn't make sense to restrict
    because we should generally not be buffering content unbounded, but processing it
    streaming-wise"). This replaces the design's first proposal, a default of half the
    discovered memory over a connection's cost. An image's memory bound is what its two
    configured limits imply: the connection count (`stack_limits::connections`, the web
    hosts' `web::connection_limit{N}`, a run-time value) and the request head's size,
    request line and header fields together (HTTP/1.1's `max_head`; HTTP/2's and
    HTTP/3's decoded header list, `SETTINGS_MAX_HEADER_LIST_SIZE`). Bodies are not a
    memory limit: they stream with flow control as back-pressure, and only a handler
    that asks for a whole body buffers one (plan/rules.md, "Bodies stream"). Pools and
    the page heap grow on demand up to what those
    limits ask and RAM gives (the earlier rule: pools are unlimited, limits live in the
    protocols); no component sizes itself as a share of RAM. The limit's default when
    the host option is absent is the host's documented value (32 connections; hello_web's
    stack table 48 with HTTPS's own 16); a
    deployment sets its own. An image prints its configured limits at boot, and the
    memory they imply at worst (connections times the table bytes, `tcp_rx_buffer +
    tcp_tx_buffer` and the head limit), so an operator sees an overcommitted
    configuration. Such a configuration is reported, not refused (decided by Claude under
    the owner's delegation, 2026-12-16): pages are taken on demand, so an image whose
    limits could ask for more than it has still serves every load its memory holds, and
    past that a refusal is back-pressure (a chunk refused is a full table, so a SYN is
    dropped or answered with a cookie; a refused arena page is a 503), which the stack
    and the servers already handle; refusing at boot would turn a limit sized for a
    larger machine into an image that does not start. Per connection, hello_web's tables are 1,952 bytes
    (IPv6 on) and its TCP buffers 147,456 at the leases' full size.
  - *The API.* `sized_stack<L>` is replaced by `net::protocol_stack<P, A = alloc::pages>`
    (the name checked with `check.py list` at step i1), `P` a `stack_protocols`, `A` the
    page source (`sim::faulty_allocator<A>` in a twin, item 11). Its constructor takes
    `stack_config`, the run-time `stack_limits`, the clock and the transmit pool (and
    `ipv6_config` with IPv6); it passes `stack` the sized-once run and two function
    pointers to take and give back a chunk (item 7's erasure, D2), so code that uses a
    stack still takes `stack&`. `stack::limits()` returns the run-time limits.
    `web_host::with_needs` adds the options' needs at run time. `web::run` takes
    `web::connection_limit` among its host options (decision 0104); absent, the host's
    documented default applies. The twin passes `web::connection_limit`;
    `basic_sim_network` and the netstack tests take `stack_limits` as a constructor
    argument, `{.connections = 4}` where a test fills the table.
  - *Estimate* (kvm-x86_64 hello_web, from the measured symbols): .bss -103,024 bytes
    (the storage; the 2,640-byte `stack` object stays where the host puts it); .text
    -4,930 for `sized_stack<L>`'s constructor (a template that zero-fills each array
    inline), +1,000 to +1,500 for growth, give-back, the directory at 35 slot-lookup
    sites and the boot report, so about -3.5 KB; an idle image commits its sized-once
    run and
    one 64 KiB chunk on its first connection. The receive path pays the directory load
    (+2 to +4 instructions a segment). Checked with `footprint.py diff --symbols` on
    hello_web and hello_minimal, kvm-x86_64 and qemu-aarch64, at the first build of
    steps i1 and i2; the receive path with `insn.py` on `netstack_bench` before and
    after; `netstack_udp_only` and `netstack_all_protocols` unchanged.
  - *Migration* (phase 12g, "Pools draw pages on demand", (i1) to (i4); each a commit
    that builds and passes): (i1) run-time `stack_limits`, `stack_protocols` and every
    table sized once from the page source, every caller converted; (i2) connection slots
    in chunks, given back with one spare; (i3) the per-SYN and per-open scans as lists or
    indexes, with a benchmark at a limit of 1,000,000 (a SYN and an open at a full
    table cost the same as at an empty one); (i4) `web::connection_limit` and the boot
    report of the configured limits and their worst-case memory, after steps (b) and
    (e) (the page heap reaching all of RAM, and TCP buffers as leases: until then a
    run-time limit would size a static `tcp_memory`).
  - *Step (i1) as built.* `stack_protocols` is `{tcp, reassembly, ipv6}`: IGMP is not in
    it, because its code is linked by a call of `join_group` (its entry points installed
    at the first join), not by a hook, so a stack with groups and no join links none of
    it; its state is in the run when `groups` is nonzero. Kept so (decided by Claude under
    the delegation, 2026-12-16): it meets pay-for-use without a hook.
    `protocols_of(limits)` derives the protocols from constant limits, as zero limits
    chose the hooks before. The tables' layout is two functions, IPv4's and IPv6's, the
    IPv6 one reached only from the templates an IPv6 stack instantiates
    (`stack::table_bytes<P>`, `build_tables<P>`), so an IPv4-only image links no IPv6
    layout. Until step (i3) the slot numbers stay 16-bit, and the constructor refuses with
    `invalid_argument` the counts they cannot hold (connections above 16,384, 32,767
    listeners, 65,535 UDP sockets or routes). Measured against main
    (`footprint.py diff --symbols`), hello_web on kvm-x86_64: .bss -102,400 (the
    105,664-byte static stack replaced by the 2,664-byte `protocol_stack` object; sections
    round to pages), .text -576; on qemu-aarch64 .bss -102,400, .text +0 (section
    rounding; symbols -104,088 in all). hello_minimal: kvm-x86_64 .bss -65,536, .text
    -336; qemu-aarch64 .bss -61,440, .text -2,048. The .text estimate held only in sign:
    the template constructor's 4,930 bytes went, but laying the tables out at run time
    (the `lay_out_*` functions, `check_limits`, the entries' constructors) costs about
    4,300 on x86-64, which the estimate did not count.
  - *Step (i2) as built.* `detail::slot_chunks<Slot>` (`slot_chunks.hpp`) holds the slots:
    the run has its directory (a slot pointer and a taken count a chunk), the bitmap (a bit
    set while a slot is taken, past the limit or in a chunk not held, so the lowest clear
    bit is the lowest free slot of a held chunk) and the generations; the slot number is
    in the slot (`conn_slot::index`) for the index, the heap and the backlog. A chunk is
    taken only when no held chunk has a free slot (the lowest chunk not held), so a
    refused chunk never hides a free slot. A release gives nothing back: it marks a trim
    due when a second chunk is wholly free and makes the next poll service the timers,
    whose TCP hook trims first (every wholly free chunk but the lowest goes back). A
    release inside a walk of the slots (`after_change` releases) so never frees the chunk
    under the walk. Slot numbers, the index, the heap and handles are 32-bit: connections
    and listeners up to 2^31 - 1 (signed: -1 is none), UDP sockets up to 2^32 - 2, routes
    unbounded. The per-connection run is 19 to 27 bytes (index entries 8 to 16, heap and
    scratch 8, generation 2, a bit, a 32nd of a 16-byte directory entry), not 12: the
    estimate counted 16-bit entries. Measured against main (`footprint.py diff
    --symbols`): hello_web .text +3,440 on kvm-x86_64 and +2,048 on qemu-aarch64
    (symbols +3,512 and +3,404), hello_minimal +3,152 and +4,096 (symbols +3,278 and
    +3,348), .bss +0 on all four (the `stack` object grew 112 bytes inside its section's
    rounding). Over the estimate's +1,000 to +1,500: the chunk's slots built and destroyed
    in `hold` and `give_back` (about 900 bytes, where the run's one constructor call stood),
    the sized-once parts' layout (+554) and the walks (an iterator step and an
    out-of-line next chunk at each of 15 sites, +50 to +100 each; inlined in full it was
    +6,464). The receive path (`insn.py` on `netstack_bench`, linux-clang): a pure ACK on
    1 connection 1,582.1 instructions against 1,572.1 (+10: `find_conn` +4, the timer
    heap's slot lookups +6), on 32 connections 1,846.1 against 1,792.1 (+54, of which
    `find_conn` +48: about +4 a probe of the 4-tuple index, whose chains in that bench
    are long).
  - *Step (i3) as built.* No work per SYN, per open or per packet is linear in the limit.
    The 4-tuple index's entry is the slot number and a 32-bit tag (the key's SipHash-1-3,
    `random::siphash13`; its home bucket is `tag & mask`), so a probe reads a slot only
    when the tags match and an erase reads none; SipHash-1-3 keys the table against chains
    an outsider aims at half SipHash-2-4's cost, and nothing secret depends on it (the
    ISNs, cookies and port offsets keep SipHash-2-4). A stronger mix would not shorten the
    chains: SipHash-2-4 on sequential ports measured like random four-tuples (1.41 and
    1.47 probes on average at 32 in 64 buckets, 1.50 at 1,024 and 65,536); the bench's
    long chain was one key's luck. The timer heap holds slot pointers, so a sift reads no
    directory. `slot_chunks` finds the lowest free slot, the lowest chunk not held and
    each wholly free chunk past the lowest through three hierarchical bitmaps
    (`detail::bit_tree`: a bit at level k+1 is set while its word at level k is all ones,
    so a search reads at most six words a level) and counts its taken slots, so take and
    trim are logarithmic and `connections_in_use` constant. Each connection is in at most
    three intrusive lists (`detail::slot_lists`, in the run): one by kind (half-open by
    when it was taken, TIME-WAIT, FIN-wait with nothing outstanding, orphans by when they
    were closed, or its listener's list of those completed while the backlog was full),
    one of silent orphans by timeouts in a row (16, the last for 15 and more, each in the
    order its members reached it) and the blocked-output list; a count of the draining
    ones replaces the walk for the drain check. `stack::classify` moves a connection
    between them after every change (`after_change`, an accept, a connect's end); an open
    connection with a handle costs one test. So `alloc_conn` at a full table takes list
    fronts, `refill_backlog` and `retry_blocked_output` pop their lists, and
    `ephemeral_port` asks the index whether a TCP open's four-tuple is taken (a lookup
    each port tried; a port then serves opens to several destinations, as RFC 6056's
    algorithm 3 intends, and a UDP bind no longer avoids the ports TCP connections use).
    The stuck-orphan tie-break (decision 0064, item 2 as amended by 0065: the longest
    closed first) becomes the first to reach that timeout count, and with none timed out,
    the longest closed when its drain limit has passed, else the first whose probe went
    unanswered: keeping "longest closed" would need each silent list sorted by close time,
    an insertion walk where a count's list is now appended (decided by Claude under the
    owner's standing delegation; the reset's conditions are unchanged). The ports of the
    UDP sockets and listeners in use are an index in the run (`detail::port_index`, open
    addressing at twice their count with backward-shift removal), which `ephemeral_port`,
    a bind's and a listen's conflict checks, a datagram's socket and a SYN's listener
    read, and closing a listener walks its waiting list and the half-open list, not the
    table (a SYN answered with a cookie +1.0% and a SYN at an empty table +0.3% in
    instructions: a hash where one or two listeners were read). Left linear, each off the
    per-packet path: `stats()` (the held chunks), the path MTU hook (the held chunks, on a
    lowered MTU), the address-loss hooks (every connection they end), taking a free socket
    or listener slot (per bind), and a datagram's walk of the sockets sharing its port.
    Measured: a pure ACK 1,506.1 instructions at 1 connection and at 32 (`insn.py`,
    linux-clang; 1,582.1 and 1,846.1 before, 1,572.1 and 1,792.1 before (i2));
    `netstack_bench` at 1,000,000 slots, a SYN at a full table 2,539 ns against 6,260 at
    an empty one and an open, abandon and SYN 4,494 against 8,878 (328,041,678 and
    475,372,743 ns at the full table before; not quiet, load 10). The per-connection run
    grows to 31 to 47 bytes (8-byte index entries, an 8-byte heap entry) and each slot by
    its three list links (48 bytes) and three bytes of list state. Code, against main
    (`footprint.py diff --symbols`): hello_web .text +3,024 on kvm-x86_64 and +4,096 on
    qemu-aarch64 (symbols +3,478 and +3,552), hello_minimal +2,288 and +2,048 (symbols
    +2,773 and +2,876), .data and .bss +0 on all four: chiefly `classify` (+1,162),
    `bit_tree` (its constructor 772, out of line in `src/bit_tree.cpp` so an image holds
    one copy: with its bodies inlined, and the IPv6 index hashing bytes, hello_web was
    +4,912 on kvm-x86_64), `lay_out_tcp` (+879) and the two SipHash-1-3 word forms (+944),
    against `alloc_conn` -801 and the timer heap's lookups gone.
  - *Step (i4) as built.* `web::connection_limit{N}` (`web_host/options.hpp`) is a host
    option on every host, read by `web_host::connection_limit_of`
    (`default_connection_limit`, 32, without it; 0 panics): the connections served at once
    over HTTP and HTTPS, the HTTPS budget's total with each port's reserve
    `reserve_for(N)` (8, or a quarter of a smaller limit). The UEFI host's
    `start<Nic, P, Host>(limits)` takes the stack's limits at run time; a service set
    gives its protocols as a constant (`stack_protocols`) and its limits from its
    arguments (`stack_limits(args...)`; `option_services`': N plus each option's own
    connections, `stack_limits_for`). The image reads no start-up configuration (no load
    options), so an image sets its limit in its `run` call; the twin passes one through
    `environment::connections`. At boot `option_services` prints the limits and their
    worst case (`print_limits` over `web_host::report_limits`): the stack's tables with
    every connection chunk held (`stack::bytes_at_limit`, each run as the page heap holds
    it, a power of two pages), every TCP connection's receive and send buffers, every HTTP
    connection's input and response buffers and its head limit, and every TLS slot the
    budget admits, beside the RAM the firmware's map gave, with a second line when the
    worst case is past it. With a body route (`router::pulls_body`) each connection's body
    pulled whole counts four times http's `max_body` (`pulled_body_bytes`: a chunked
    body's span doubles past its room and leaves its copies in the arena); a handler's
    coroutine frames and its own arena allocations are not counted, as no constant gives
    their size. A parser of the UEFI load options would be small, but the image has no
    path to them yet (both entry points would copy them before `ExitBootServices`, and the
    tests' removable-media boot passes none), so the limit stays in the `run` call. The
    request head's limit is http's `max_head`, as the application's server settings give
    it; the UEFI host's arena page size stays `default_arena_page_bytes` (no start-up
    options).
- **16. The heap is a base feature** (the owner, 2026-12-16, answering the fourth open
  question): the system page heap and its growth are part of every UEFI, kernel-board
  and hosted image, beside the specific pools, so item 14's cost in hello_minimal is
  accepted as the platform's property.

## Amendment (auto-accepted, 2026-12-24): a hosted program's page source comes with `allocators`

Item 5 had `cmake/` add the page source to each executable of this repository. A program
outside it that linked `vtr::pools` or `vtr::coro` did not link, and the installed
packages held no page source at all.

- The hosted source is a static archive, `vtr::system-pages`, which `vtr::allocators`
  links in every hosted build and installs in its package. An archive's member is taken
  only when something needs it, so a program that takes no pages has nothing of it. It has
  no dynamic initializer that would be lost with the member.
- An image has none: a no-OS build defines no such target, and its platform defines the
  functions as before.
- `allocators` stays portable: its sources name no system. The link is checked data,
  `system_pages` in `cmake/registry.json`, which `tools/check-deps/check_deps.py` holds to
  the components that call `vtr_system_pages`.
- A program's own definition in its own source files wins. In a library the first one on
  the link line wins, without a message, so the target property `VTR_OWN_SYSTEM_PAGES`
  leaves `vtr::system-pages` out (`tests/consumer/own_pages/`).

The alternative: a public target that each program links, with a linker message that names
it. It keeps the system out of `allocators`' link line, and costs every user a line that
nobody can guess.

## Amendment (auto-accepted, 2027-01-01): free runs give their memory back when hosted

Item 4 gives a chunk back when all of it is free. A server with 2,000 quiet connections
over https gave 64 KiB of each back to the page heap, and the process had as much memory
as before: each connection's 8 KiB that stay hold their chunk.

- When hosted, free runs of 16 KiB and more are **warm or cold**. A cold one has no memory
  until somebody writes to it. An allocation takes a warm one first. When more than 64 of
  a size are warm (at most 4 MiB of them, and 4 of any size), and a quarter more, the free
  that made them so cools what is over, neighbors in one call.
- **By count, with no clock:** a steady load asks the system for nothing, and a quiet
  program needs no timer to give back.
- **Waves keep their memory** (2027-01-01, with 0297's buffers that come and go): as many
  runs as lost their memory and are taken again may stay warm beyond the 64, at most 64
  MiB of a size, and no chunk goes back for a free of that size meanwhile. After twice as
  many frees as may stay, no more may stay than the load used in that time: the most free
  ones there were less the fewest, also for a load with fewer than 64. Without it 500
  connections that are answered together cost three times as much on Linux. It is the heap
  that keeps them and not each pool: what a pool keeps, no other pool can use, and an
  image, where nothing is cooled, would end for want of it.
- No lock is held during the call. The runs on their way back are popped first, so no
  other core can have them; it finds fewer free runs in that moment. The 64 freed last are
  popped before them and put back: a fixed price, however many stay.
- **The source has a third function**, `cool_system_pages`, in hosted builds alone. Linux
  takes `MADV_DONTNEED`. Windows takes `MEM_RESET` and `VirtualUnlock`, which leave the
  pages committed: `MEM_DECOMMIT` costs less in all, but its later commit can be refused
  and would be a call before each use.
- An image compiles nothing of it: nobody else there could use the memory. Cutting a
  larger free run for smaller requests, which is what helps an image, is 13i's item.
- A source over huge pages that were asked for on purpose (`provider_chunks` over
  `hugetlb_provider`) has no such function, and its chunks stay whole.
- **Item 4's walk is left out** unless a chunk can go back: not when the one that became
  free is the spare or the current one, nor when the spare is in use and it takes its
  place. One client that came and went beside 10,000 free runs paid 194 us each time, and
  two by turns could do the same.

Resident memory on Linux after the pause, 2,000 connections that came at once, KiB for
each: http 8.2 (11.7 before quiet connections gave anything back), https 20.5 (31.5). The
alternative was smaller chunks: more system calls for every program, and a header page for
each.

## Amendment (auto-accepted, 2027-01-01): item 8's buffers come with bytes

Decision 0297 replaces item 8: a slot takes no buffer when it is made. The send buffer
comes with the first byte that is copied and goes back when all is acknowledged; receive
buffers come with the bytes that nobody waits for and go back when they are read.
`tcp_rx_buffer` is gone, and what a stranger can make a connection hold is its window:
the operator's line at boot counts `io::receive_window::first_window` for each. An empty
pool ends the program (decision 0295).

## Consequences

- An image's memory follows its load: idle, it holds the chunks its live objects touch;
  a burst takes chunks and gives them back one spare at a time. The `heap_bytes`
  tuning knob and its boot-time panic disappear; an image runs out only when the
  provider (all of RAM) does, and then as back-pressure.
- A pool's growth is a page-heap call and, rarely, a provider call under a spin lock:
  latency on the first acquire after an idle period that gave pages back. The one-spare
  rule bounds how often.
- Runs are still never split or merged inside a chunk (0040), but a chunk that empties
  goes back whole, which ends the "grows the heap" hazard for workloads that come and
  go. A multi-chunk run returns as single chunks: a later multi-chunk request takes a
  fresh bump, so many large runs freed and requested again can exhaust a region whose
  free chunks are scattered. Nothing in the tree asks for more than one chunk.
- The chunk's first page costs 1/512 of memory in use (4 KiB a 2 MiB chunk).
- `default_pool` gives its chunks back with a per-chunk count (item 10, "Built"): a chunk
  goes back only when every block in it is back, so one long-lived block holds 256 KiB,
  and the frees of a burst pay for giving it back (decision 0235).
- The provider's interface does not change (0014); its implementations gain a real
  free.
- Revisit reserve-and-commit (A1) if a host needs memory that is not identity mapped
  (an IOMMU, guard pages around pools, a hosted reserve for address-stable growth).

### Open questions, decided

Decided by Claude under the delegation (2026-12-16), the owner having asked for these to
be settled "according to the spirit of my instructions":
- F3: the sanitizer presets keep `::operator new` per run
  (`VTR_ALLOC_SANITIZERS_TAKE_NEW` 1 in `libraries/core/allocators/include/vtr/allocators/
  pages.hpp`), so ASan and LSan see each run; the chunked heap is tested by its own
  tests on every other Linux preset and on QEMU.
- `default_pool` (item 10) gives its per-CPU chunks back too, with a per-chunk live
  count: memory follows load everywhere, with no exception (12g's item for it).
- Item 15's connection chunks are given back with one spare: a burst's slots are not
  held while idle, and the spare damps the churn.
- Answered (the owner, 2026-12-16): the stack's tables are sized at run time (item 15),
  and the heap's growth is a base feature of every image (item 16); no fixed ceiling on
  connections, 32-bit slot numbers and a run-time limit (item 15, replacing the
  recommended 16,384); the limit is configured, with connection count and the request
  head's size (request line and header fields; bodies stream) the two limiting factors and
  no share-of-memory default (item 15, replacing the proposed half of memory).

## Evidence

- `nm -S -C` and `size -A` on main's `build/kvm-x86_64/vtr/hello-web/hello_web.elf`,
  `build/kvm-x86_64/vtr/hello-minimal/hello_minimal.elf` and
  `build/qemu-aarch64/vtr/hello-web/hello_web.elf` (2026-12-16, at the build of
  2026-12-16 08:40): the sizes in Context and item 14.
- The identity map and identity DMA: `hal/x86_64/README.md` ("RAM is mapped up to
  `max_mapped_ram`", "DMA is identity mapped"), `platforms/aarch64-kernel/README.md`
  (`pci_dma()`, the identity domain).
- `span_provider::deallocate` takes back only the most recent allocation
  (`provider.hpp`), so growth needs item 2.
- The stack's per-slot slicing of `tcp_memory`: `stack::alloc_conn` in
  `libraries/net/netstack/src/stack_tcp.cpp`.
