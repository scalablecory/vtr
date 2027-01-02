# Changelog: pools

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- Changed (decision 0295): a fixed pool with every buffer lent ends the program, with
  `out of memory: buffer pool, N bytes`, where `try_acquire` gave an empty lease. Ask
  `available()` first where a stranger decides how many are out. A growing pool refuses
  only when its allocator has a limit, and `acquire_failures` and `refusals` count that
  alone. Known hazard (README): "An empty fixed pool ends the program".
- New: `can_lend()`, false when every buffer of a fixed pool is lent, for code that takes
  either kind of pool and has another place to go (`arena`).
- A buffer pool says that it belongs to one core (`for_one_core`), so
  `net::run_on_every_core` refuses to give one to all.
Usage guide unchanged: a program does not write it.
- Quicker with many buffers or objects alive that go back in any order: one that comes back
  to a full `paged_buffer_pool` is the next one lent, and no slab changes its list for it.
  An `object_pool` with 1000 alive takes 108 instructions for each pair instead of 152
  (GCC 14 at `-O2`, objects of 20 bytes), 13 ns instead of 18. hello_web's image is 226
  bytes larger on kvm-x86_64 and 232 on qemu-aarch64. Not cured: 100,000 alive in any
  order, and a long queue of large objects. The known hazard is now "An object pool is slow
  with 100,000 objects alive."
- `buffer_pool::in_use()`: how many buffers are lent.
- A Debug build (`CMAKE_BUILD_TYPE=Debug`) overwrites what comes back with 0xdd, and the
  free list's node in a buffer that is lent (decision 0251). It costs that build, in
  instructions (`insn.py`, linux-gcc at `-Og`): a buffer taken and given back 170 to 330
  from a fixed pool and 168 to 333 from a paged one, an object 224 to 273. The fill itself
  is a `memset` of the whole buffer. Other builds are unchanged.
- A pool made with a buffer size of 0 panics; it divided by 0 later.
- A usage guide (`USAGE.md`) and five examples whose output is tested. The per-test list
  moved from the README to `tests/README.md`.
- Known hazards, now in the README; the code is as it was:
  "A buffer comes back with its old bytes." and "An object pool is slow in random order."
- Removed (decision 0124: nothing waits for a free buffer): the notifying fixed and paged
  providers (`notifying_buffer_pool.hpp`, `pools_notifying_test`) and
  `paged_buffer_pool`'s protected constructor and `release_owner` hook they used.

- `paged_buffer_pool`'s slab lists are doubly linked (each slab holds the link that points
  to it), so a slab leaves its list without a walk and `give_slab` unlinks it; `release`
  computes the buffer's index with one 32-bit division. In hello_web on kvm-x86_64
  `release` 467 to 327 bytes, the destructor 143 to 93, `grow` 178 to 161, `give_slab` 114
  to 146.
- `object_pool<T, N>` is `object_pool<T, A = alloc::pages>` (decision 0113 item 9): its
  slots are the buffers of a `paged_buffer_pool<A>`, so it takes nothing until the first
  `acquire`, grows by slabs and gives empty ones back with one spare; `A` refusing is an
  empty handle. `create`, `destroy` and `capacity()` are removed (a slot's release needs
  the slab its handle carries); `stats()`, `slabs()`, `slots_per_slab()` and `source()`
  are new, and a constructor that throws gives its slot back. `pool_ptr<T>` holds the
  slot's release function and slab.
- `paged_buffer_pool`: a slab is the smallest power-of-two run of pages holding four
  buffers, a page at least (`slab_count`; a stride above 8 KiB is a run of its own), and
  its record (`detail::slab_record_bytes`) comes from `alloc::default_pool`, freed across
  CPUs through its inbox: a used 128-byte pool keeps a page, not 64 KiB and a record page
  (decision 0113 item 7). `slab_bytes`, `record_page_bytes` and `record_bytes()` are
  removed; `slab_stats::refusals` also counts a record the default pool refused.
- `paged_buffer_pool<A = alloc::pages>` (`paged_buffer_pool.hpp`, decision 0113 item 7): a
  `buffer_pool` that grows by 64 KiB slabs from an allocator of the family (a buffer above
  8 KiB is a slab of its own) and gives an empty slab back with one spare; `A` refusing is
  an empty lease, counted. Every slab's header is a record in a record page, so a slab's
  run holds exactly `slab_bytes / stride` buffers (32 of 2 KiB, 16 of 4 KiB). `slab_stats`;
  `source()`. The constructor is `constexpr` (constant initialization for a static pool).
  The library now depends on `allocators`.
- `buffer_pool`: a free buffer's node carries its state byte and its lease's context, so
  `try_acquire` does no division (fewer instructions per acquire and release); a derived
  pool sets a grow and a release function (two pointers more in every pool object).
  `count()` is the buffers held now; `owns()` is false for a paged pool's buffers.
- Known hazards (README):
  - a second release after the slab went back;
  - a paged pool's count and owns.

## 0.4.0 (2026-12-09, milestone M2)

- Preview: meets the [M2 definition](../../../plan/milestones.md#m2-definition); the M1c definition still holds. Moved to `libraries/core/` (decision 0024).
- Known hazards (README): none listed.

## 0.3.0 (2026-12-08, milestone M1c)

- Preview: meets the [M1c definition](../../../plan/milestones.md#m1c-definition) (M1, hardened). No interface changes; phase 6c added tests and documented limits and hazards.

## 0.2.0 (2026-12-07, milestone M1b)

- Preview: meets the M1b release criteria ([milestones](../../../plan/milestones.md#m1b-definition)): standalone build, tests on GCC, Clang and ASan, example, benchmark, README, footprint gate.

## 0.1.0 (2026-12-06, milestone M1)

- First version, on the M1 path.
