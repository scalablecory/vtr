# Review: the allocator family and coroutine frame allocation (2026-12-09)

Index: ids `CA-`. Subject: The allocator family and coroutine frame allocation.

Fresh-session adversarial review (the `adversarial-review` skill) of the `coro-alloc`
ad-hoc branch (`plan/adhoc/coro-alloc.md`, decision 0040), commits e4cf773, 3bdef31 and
0dc427e on top of 54e0380. Nothing in library code, tests, plans or docs was changed; the
only file this review adds is this report.

Finding ids are `CA-n`. Repros are scratch programs in `build/review/` built with
`tools/probe.py`; their essential lines are quoted so the findings stand without them.

## What was read

Read in full: `allocators`' `provider.hpp`, `allocator.hpp`, `pages.hpp`, `arena.hpp`,
`pool.hpp`, `single_instance.hpp`, `std_adapter.hpp`, `tests/family_test.cpp`; `coro`'s
`frame.hpp`, `task.hpp`, `detached.hpp`, `tests/coro_test.cpp`;
`platforms/uefi-common/src/runtime.cpp`, `platforms/x86_64-uefi/src/entry.cpp` and
`smp.cpp`, `platforms/mps2-an505/src/runtime.cpp` and `startup.cpp`, the three
`cmake/toolchains/*freestanding*.cmake`; decision 0040, the branch plan, the
`allocators` README, the branch's changes to the `coro` and `mps2-an505` READMEs.
Read as diffs against 54e0380: `platforms/aarch64-uefi/src/entry.cpp` and `smp.cpp`, the
three platform headers. Read at the use sites only: `http` `server.hpp` (`server_config`,
`connection::run`, `serve`) and `detail/server_head.hpp` (`one_request`'s head), `dhcp.hpp`
(`run` and the `do_*` signatures), `mdns/responder.hpp` (`run`, `handle`'s head),
`ntp/client.hpp` (`query`, `run`); `hal/x86_64` and `hal/aarch64` `this_core()`. Only
sampled: `when_all.hpp`, the benchmarks, the example, the `http`, `dhcp`, `mdns` READMEs'
frame paragraphs, `examples/web-app/app.hpp`'s frame sizing.

Checks that found nothing wrong (kept as evidence):
- `buckets::index(n, align)` against a brute-force search for the smallest bucket that
  holds n and is aligned enough, every n from 0 to 32768 at natural, 1, 2, 4, 8, 16, 32
  and 64 (`build/review/bucket_sweep.cpp`): 0 mismatches. In the same program, every
  bucket up to `pool_max_bytes`, with its alignment padding, fits the per-CPU arena's
  shared-chunk limit at chunk sizes 2, 4, 8, 16 and 256 KiB (pool_max_bytes 896, 1792,
  3584, 7168, 32768): **no bucketed block can come from a lone chunk**, so the owner
  lookup by masking is sound. The `static_assert`s in `pool.hpp` guard the same.
- Destroying a loop coroutine while it is suspended inside a child whose frame came from
  the loop's local `single_instance_pool<frame_allocator>`, in both the
  `co_await child(...)` statement form (dhcp, http, ntp) and the `switch (co_await ...)`
  form (mdns) (`build/review/destroy_suspended.cpp`), GCC 14 -O2, Clang 20 -O2 and -O0:
  the child task temporary is destroyed (its frame freed to the pool) before the pool, so
  the pool's `VTR_ASSERT(!in_use_)` does not fire; default-pool allocations equal frees.
- Memory orderings: each of these mutants is killed by `allocator_family_test` under
  `linux-tsan` (`build/review/mutations_tsan.json`): the page heap's push CAS release to
  relaxed; the inbox push release to relaxed; the inbox exchange acquire to relaxed; the
  concurrent arena's chunk installation acq_rel to relaxed.
- Mutants killed on linux-gcc (`build/review/mutations.json`, `mutations2.json`): page
  recycling removed; the remote-free owner check removed; the inbox losing the bucket;
  thread exit not abandoning its state; no borrowed state at thread exit; allocation never
  merging the inbox; the concurrent arena reserving no padding; the single-instance
  pool's in-use fallback removed, its block never released; the two-word trailer without
  its object.
- Page heap: ABA protection (CA-8's repro shows the tag works), alignment arithmetic of
  `fresh`/`recycle`, 32-bit index/tag split (20/12) and orders (20), the 64-bit split
  (32/32); the concurrent arena's spare and retire logic (a spare never returns to
  current, a current never becomes spare, so `current_` has no ABA); the default pool's
  abandoned list (push by CAS, take-all by exchange, re-push of the remainder), thread
  exit and borrowing; `from_std`'s over-allocation arithmetic (room for the pointer,
  size given back); frame trailer encodings and the size/alignment pairs on every
  allocate/deallocate path, the single-instance pool's fallback and replacement included;
  freestanding init order (x86-64 and AArch64: `setup_cpu` sets the core block before
  `setup_memory` installs the pages, both before `.init_array`; Cortex-M: pages installed
  right after `.bss`), `max_cores <= VTR_ALLOC_MAX_CPUS` checked at compile time.
- The HTTP per-request reuse works: `http_test` "a connection's coroutine frames come
  from server_config::frames" prints 9 frames for the first request and 3 per further one;
  with the single-instance pool forced to fall back every time, 10 and 4. No test fails
  either way (CA-8).

## Confirmed bugs

### CA-1 (medium): a request near SIZE_MAX returns a live block on hosted builds
`libraries/core/allocators/include/vtr/allocators/pages.hpp:290` (`pages::round`), used at
:251, :260, :269, :281; the same expression in `untracked_pages::allocate` at :309.
`align_up(n, page_bytes)` wraps to 0 for `n > SIZE_MAX - 4095`, and
`::operator new(0, align, nothrow)` returns a valid zero-byte block. Every family member
whose large path is `pages` inherits it: `default_pool::allocate` (large path),
`bucket_pool<_, pages>`, `single_instance_pool<default_pool>`, and
`memory_resource_adapter<default_pool>::allocate`, a public pmr entry point. The concept
says nullptr means out of memory; a caller whose size came from an overflowed
multiplication gets a block it will write far past. `arena` and `from_std` refuse sizes
above SIZE_MAX / 4 and `page_heap` (freestanding) computes the order without wrapping;
`pages` hosted is the only path without the check.

Repro: `build/review/huge_size.cpp`:
```
pages::allocate(SIZE_MAX-100) = 0x56fb773d3000
default_pool::allocate(SIZE_MAX-100) = 0x56fb773d5000
bucket_pool<pages>::allocate(SIZE_MAX-100) = 0x56fb773d6000
memory_resource_adapter<>::allocate(SIZE_MAX-100) = 0x56fb773d7000
pages::allocate(SIZE_MAX/2) = (nil)
```
Test case to add (`allocator_family_test`): "family: a size near SIZE_MAX fails at every
allocator" (pages, untracked_pages, default_pool, bucket_pool, single_instance_pool,
memory_resource_adapter, `allocate<SIZE_MAX - 1>()` forms).

### CA-2 (low): a const stateful allocator is mutated through const_cast
`libraries/core/coro/include/vtr/coro/frame.hpp:116-130`. The forwarding constructor
accepts a `const A&` for a stateful `A` (the `static_assert` checks only that it is an
lvalue) and stores `const_cast<T*>(&a)`; the frame allocation then calls the non-const
`allocate`. A coroutine declared `task<int> child(std::allocator_arg_t, const pool&, int)`
compiles and mutates the pool; if the object was defined `const`, that is undefined
behaviour. Repro: `build/review/const_alloc.cpp` (a `const single_instance_pool<>` whose
`allocations()` reads 1 after a frame was taken from it). A `static_assert(!std::is_const_v
<std::remove_reference_t<A>>)` in that branch would refuse it at compile time.

## Plausible bugs

### CA-3 (low): mismatched `VTR_ALLOC_*` macros between translation units are silent
`pool.hpp:49-54`, `:239-240`. `cpu_chunk_bytes` decides the mask `chunk_owner` applies on
every free and `max_cpus` the state array; both are inline variables and functions, so
two translation units built with different values link without a diagnostic (an ODR
violation), and whichever definition the linker keeps masks the other's blocks with the
wrong chunk size: the "owner" read is then an arbitrary word of a neighbouring chunk, and
the free is sent to a wild `cpu_state*`. Decision 0040 says the values must be the same in
every translation unit; inside this project the toolchain files set them globally, but a
standalone consumer of the header-only library (or a hosted target that sets one) has
nothing enforcing it. Not reproduced (needs two TUs); an inline namespace or ABI tag that
names the two values would turn the mismatch into a link error.

## Incomplete mechanisms and hazards

### CA-4 (medium): single-core images now carry the multi-core path and atomic instructions
`cmake/toolchains/x86_64-freestanding.cmake:19`, `aarch64-freestanding.cmake:24`,
`platforms/uefi-common/src/runtime.cpp:13-16`, `pool.hpp:242`, `:424-440`;
`pages.hpp:233-236`. The project rules ("Single core first": the single-core profile stays
free of cross-core queues and atomics beyond the interrupt handoff; "Strict pay-for-use")
are broken in two ways:
- x86-64 and AArch64 UEFI: `VTR_ALLOC_MAX_CPUS` is set for every image by the toolchain
  (16 and 8, and `runtime.cpp` requires it to cover `max_cores`), so `cross_cpu` is true
  in single-core images too. In the M1 image `web_app_uefi.elf` (kvm-x86_64, which never
  calls `start_cores`), `default_pool::deallocate` calls `vtr_cpu_index()` out of line,
  masks the block to its chunk header, compares owners and contains the inbox push's
  `lock cmpxchg`; `with_state<pool_allocate>` and `allocate_large` also call
  `vtr_cpu_index()`. Before the branch a single-core image linked the weak single-core
  `vtr_frame_allocate`, and only an image that called `start_cores` pulled in
  `core_frames.cpp`.
- Every freestanding image, Cortex-M included: `system_page_heap()` is a
  `page_heap<concurrent>`, so the single-CPU Cortex-M image has `ldrex`/`strex` in
  `page_heap::push`, `page_heap::fresh` and `default_pool::allocate_large`
  (`cm_constrained_demo.elf`: 7 `ldrex`/`strex`/`dmb` in all, the others in `app_main`
  and `vtr_cm_irq`, not attributed).
- With `cross_cpu` false, `cpu_state` still has the `inbox` and `next_abandoned` fields
  (`pool.hpp:259-260`), unused.
Evidence: `objdump -d` of the two images (`build/review/webapp.dis`, `cm_demo.dis`):
`awk '/^[0-9a-f]+ </{f=$2} /cmpxchg/{print f}'` lists `default_pool::deallocate`,
`default_pool::deallocate_large`, `new_cpu_state`, `page_heap::allocate_order` and
`page_heap::allocate_untracked`. The footprint gates did not flag it. Options for the
owner: a per-image `VTR_ALLOC_MAX_CPUS` (set by the composition that starts cores, as
`core_frames.cpp` was linked), and `page_heap<local>` as the system pages when there is
one CPU.

### CA-5 (low): a secondary core out of pages panics instead of not being started
`platforms/x86_64-uefi/src/smp.cpp:49-53`, `platforms/aarch64-uefi/src/smp.cpp:57-60`.
Before the branch `start_cores` set up each core's frames before starting it and, short of
memory, printed "no memory for core i's coroutine frames" and started fewer cores. Now a
core's state (a page and a 256 KiB arena chunk, 16 MiB of system pages in all) is made
lazily at its first frame; with the pages exhausted, that core's first frame allocation
panics the image. Plausible only when `heap_bytes` is small or the boot core used most of
it; not reproduced.

### CA-6 (low): the default pool is not interrupt-safe, and the hazard is not listed
`pool.hpp:404-440`. Each CPU's state is unsynchronized (that is the design), so an
interrupt handler that allocates or frees from the default pool (a coroutine frame
included) while the interrupted code is inside `pop`/`push`/`carve` on the same CPU
corrupts the free lists. Nothing allocates in an interrupt handler today. The README's
hazard "single-owner types ... from an interrupt handler" names `bucket_pool`,
`single_instance_pool`, local arenas and heaps but not `default_pool`, which the README
calls thread-safe.

### CA-7 (low): an abandoned hosted state keeps whatever is freed to it
`pool.hpp:296-303`, `:317-330`. Remote frees to a state whose thread exited go to its
inbox, which is merged only when another thread adopts the state. In a process whose
thread count shrinks and never grows again, blocks freed to the exited threads' states
are held until the process ends while the remaining threads carve new memory. Covered in
spirit by the README's "Pool memory is never returned to pages"; the inbox case (memory
freed *after* the thread exited, not just its peak) is not said.

### CA-8 (medium): tests that pass anyway
Three mutants survive:
- `pages.hpp:153` `tag_one = word{1} << index_bits` to `0` (no ABA tag on any Treiber
  stack): `allocator_family_test` "page heap under four threads" still passes; nothing
  else tests the tag. A deterministic repro exists: `build/review/aba.cpp` gives the page
  heap a `Sync` policy whose head compare-and-swap first runs a hook (another "thread"
  pops A, pops B, pushes A between the outer pop's read of A's link and its CAS). With the
  tag the outer CAS fails and retries; with `-DNOTAG` (a scratch copy of `pages.hpp` with
  the mutant, `build/review/pages_notag.hpp`) it prints
  `next pop 0x...2000 ... BUG: a page handed out twice`. Test case to add:
  "family: page heap pop survives an A-B-A between its read and its compare-and-swap".
- `frame.hpp:181` default-pool frames allocated with alignment 16 instead of natural
  (deallocate left natural, so the bucket pairs also mismatch): `coro_test` "frames are
  aligned naturally, from every source" still passes, because its frames (`wide`, a
  200-byte buffer) are over 256 bytes, where every bucket is 64-aligned anyway. Test case
  to add: a default-pool frame of 65 to 128 bytes (and one of 129 to 192) is 64-aligned
  and reused from the same bucket.
- `single_instance.hpp:43` the in-use check forced true (every allocation falls back):
  `http_test` passes (10/4 frames instead of 9/3). Already recorded as untested in the
  branch plan for http, dhcp, mdns and ntp; an exact per-request frame count in
  `http_test` (3, GCC) or a check on the pool's `acquisitions()` would test it.

## Performance

### CA-9 (low): `from_std` over-allocates every request over 16 bytes
`std_adapter.hpp:97-100`. With the default `natural` alignment, every size above 16 bytes
resolves to 32 or 64 and takes the over-allocation path: count(n + a) units plus the
stored pointer. Repro `build/review/from_std_overalloc.cpp`: `allocate(17)` asks the
standard allocator for 64 bytes, `allocate(32)` 64, `allocate(100)` 176, `allocate(1000)`
1072; `allocate(100, 8)` 112. A frame or an arena chunk taken through `from_std` pays it.
Where the standard allocator's alignment is already enough (`alignof(unit)` is 16;
`__STDCPP_DEFAULT_NEW_ALIGNMENT__`, or the allocator over-aligning large blocks), the
extra bytes buy nothing the caller asked for explicitly.

### CA-10 (low): frames on UEFI do not get the compile-time bucket
`pool.hpp:10-13` says `allocate(n, a)` picks the bucket at compile time "once inlined where
both are constants (a coroutine frame's size ... is one in the generated code)". In
`web_app_uefi.elf` (Clang 20 -O2) `default_pool::deallocate` is out of line and calls
`buckets::index(unsigned long, unsigned long)` and `vtr_cpu_index()` at run time on every
frame free (`build/review/webapp.dis`, at `default_pool::deallocate`). Not measured on the
image; the hosted benchmark (5.0 ns either way) does not exercise this path.

## Documentation that disagrees with the code

### CA-11 (low): "no atomic instruction" on one CPU
`platforms/mps2-an505/README.md` ("the default pool (one CPU: no atomic instruction)") and
`libraries/core/allocators/README.md:73-74` ("1, the default, compiles no atomic
instruction into the pool"): the pool's own code has none, but the image does, through
the concurrent system page heap (CA-4). Decision 0040's "Consequences" (frames cost "no
atomic instruction") is true of the hot path only.

### CA-12 (low): the platform frame counters changed meaning
`platforms/uefi-common/src/runtime.cpp:19-23`, `platforms/mps2-an505/src/runtime.cpp:26-32`,
the three platform headers, `platforms/mps2-an505/README.md`. `frame_counters` now
report the running core's default-pool statistics: `fallbacks` is the count of blocks too
large for a bucket (before: frames that found no fixed block, the sizing signal the
web-app telemetry key `platform_frames.fallbacks` was read as); `allocations`/`in_use`
count every default-pool block, not only frames, and `in_use` (allocations less frees *on
this core*) is wrong for a block freed on another core (it counts on the freeing core);
`largest` is the largest bucket carved or large request, not "the largest frame asked
for" as the mps2-an505 README says.

### CA-13 (low): "a stateful one is held by reference"
`std_adapter.hpp:35-36` (`std_allocator`) and `:126-127` (`memory_resource_adapter`): both
store `A` by value. A non-copyable stateful allocator (`arena`, `bucket_pool`,
`single_instance_pool`) does not compile as `A`; a copyable one (`frame_allocator`,
`counting_ref`) is copied. "Held by reference" is true only when the caller passes
`allocator_ref<A>`, which the comments should say.

### CA-14 (low): decisions still describe the retired frame hooks
`design/decisions/0018-platform-abstraction.md:35-37` ("coroutine frame hooks backed by
`alloc::free_list_heap`") is not annotated; 0013, 0016, 0037 and 0038 have status notes
pointing to 0040, 0018 does not.

## Status changes for the owner

- `plan/adhoc/coro-alloc.md` "Freestanding platforms" (ticked): `partial: single-core
  images carry the cross-core path and atomics (CA-4)`.
- "Alignment" (ticked): `partial: default-pool frame alignment under 256 bytes untested
  (CA-8)`.
- "`allocators`" (open, partial): add CA-1 (fix with its test), CA-8 (the ABA test).
- "Every coroutine in the libraries" (ticked, already `untested` for the reuse): CA-8's
  survived http mutant confirms it.

Every finding above goes into the branch plan's open items (or, at the branch's close,
the next phase's carried items) with this report's path and its id.
