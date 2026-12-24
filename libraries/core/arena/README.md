# arena

Status: experimental (0.1.0). Decision 0114.

Names: target `vtr::arena`, include `<vtr/arena/...>`, namespace `vtr::alloc` (shared with
`allocators`).

The one per-request arena: a concrete class with no template parameter and no type
erasure, whose allocation inlines to a pointer bump, and whose slow path (a page from a
buffer pool, or a larger run from the general-purpose heap) is compiled once in
`src/arena.cpp`. Every allocation a request or response makes, in templates and `.cpp`
files alike, goes through one `alloc::arena&`. It is not a general heap: nothing is freed
one allocation at a time, and it runs no destructor. [USAGE.md](USAGE.md) shows it in use.

- An inline fast path: a constant alignment of at most 16 is two loads, an align, a
  compare, a branch and a store (a run-time one adds its check); a larger alignment, and
  a request the current page cannot hold, goes out of line.
- Pages on demand from an `arena_memory`'s buffer pool, whatever its buffer size (read at
  run time), or heap pages of `page_bytes`; a run of exactly the request's size from the
  heap for anything larger; no ceiling of its own.
- One spare heap page kept by the memory (`keep_spare`, decision 0113's one spare): an
  empty arena's first page is the spare and a released arena's only page becomes it,
  each in a few tens of instructions, and no page is held for an arena that holds none.
- A refused allocation is `nullptr`, counted; the arena goes on.
- Marks and rewind across pages and runs; release, which may run from inside one of the
  arena's own blocks; `adopt`, which moves a request's memory to another owner without
  moving a byte.
- `extend` and `shrink` of the newest allocation in place.
- A caller's room as the first block, kept across releases.
- `used()`, `held()` and an exact `peak()`; per-memory `arena_stats` written only off the
  fast path.
- `testing/memory.hpp`: a counting, failing, poisoning heap for tests of code that takes
  an arena; `testing/room.hpp`: a caller's room of a given size, header included.

API: `vtr/arena/arena.hpp` (`arena`, `arena_memory`, `arena_stats`),
`vtr/arena/testing/memory.hpp` (`testing::test_memory`), `vtr/arena/testing/room.hpp`
(`testing::room_for`).

Examples: `examples/arena_example.cpp` (an arena for each job), `examples/arena_guests.cpp`
(a list of unknown length, and a broken line taken back), `examples/arena_room.cpp` (a
room on the stack first), `examples/arena_late.cpp` (text kept too long) and
`examples/arena_guests_test.cpp` (a test that refuses each allocation).

Untrusted input: none.
Footprint gate: `arena_footprint`.

## Files
- `include/vtr/arena/arena.hpp`: `arena` (the inline path, typed allocation, `extend`,
  `shrink`, `mark`, accessors), `arena_memory`, `arena_stats`, `default_take` and
  `default_give`.
- `include/vtr/arena/testing/memory.hpp`: `testing::test_memory`.
- `include/vtr/arena/testing/room.hpp`: `testing::room_for`.
- `src/arena.cpp`: the slow path (blocks taken and given back), the room constructor,
  `rewind`, `release`, `adopt`, `held`, and the default heap over `default_pool`.

## Ownership, cancellation, allocation
The arena owns its blocks; whoever holds the arena object decides when they go back
(`release()`, the destructor, a rewind past them). It is neither copied nor moved: its
owner places it and keeps it in place while anything refers to it. `adopt(from)` moves
the ownership of `from`'s blocks to an empty arena over the same memory. What the arena
hands out lives until a release, a rewind to a position taken before it, or the end of
the arena that adopted it; nothing is freed one allocation at a time but the newest's
tail (`shrink`).

An `arena_memory` outlives every arena over it; its pool, when set, outlives it. A
caller's room outlives the arena and is never given back. Release reads each block's
header before giving it back and touches no field of the arena after the first give, so
an arena may live in one of its own blocks (a handler's frame that holds the request's
memory).

Allocation: per block, a buffer pool page (`try_acquire`, detached into the block's
header) or a heap block from `arena_memory::take` (`default_pool` by default), or the
memory's spare page; none on the inline path. With `keep_spare` (the default; not in
`test_memory`), the memory holds at most one heap page between arenas, given back through
the `give` it came with when the memory is destroyed or `spare.drain()` runs, or when the
next take finds it kept under other hooks or another page size, or no longer takeable (a
pool set, or `page_bytes` too small for a page). The hooks and the pool change only while
no arena over the memory holds a block: a block goes back through them as they are then.

Positions: a position names its newest block by address and serial number (from
`arena_memory::serial`), so a rewind to one whose block went back panics even when a
later block has the address. A shrink below a position leaves it usable; a rewind to a
position in the current page past where the page is keeps the page where it is.

### Errors
Nothing throws. A refusal (the pool and the heap both said no, or a size or alignment
over `alloc::max_request`) is `nullptr` from `allocate` and `make`, an empty span from
`make_array`, `std::nullopt` from `copy`, counted in `arena_stats::refusals`: exhaustion,
which the caller answers at once (a 503), never waits out (decision 0096 item 4, as
decision 0124 amends it). A refusal changes nothing in the arena. An alignment that is not a power of two,
a rewind to a position already rewound past, and an `adopt` into an arena that holds a
block or draws from other memory are contract violations: they panic.

## Limits and frames
- No ceiling of its own: the limits that bound a request (head size, body size, streams)
  bound its arena.
- `header_bytes` (six words rounded up to 16: 48 on 64-bit targets, 32 on 32-bit) at the
  start of every block; a page's room is its size rounded down to 16, less the header.
- A zero-byte allocation takes no bytes, but at an alignment of at most 16 it moves the
  page's position to that alignment, as any allocation does.
- A size or alignment above `alloc::max_request` is refused.
- Seven words per arena (56 bytes on 64-bit targets, 28 on 32-bit), checked by a test.
- No coroutine frames.

## Known hazards
- **What the arena handed out dangles silently after a release.** The page is usually the
  spare and is used again, so an old view reads the next request's bytes, and
  AddressSanitizer sees nothing. `testing::test_memory` frees and poisons it.
- **An empty span is not a refusal.** `make_array<T>(0)` succeeds with one: a refusal is a
  null `data()`.
- **A page that leaves less room holds its request alone**: when a request does not fit
  the current page and a fresh page would leave less room than the current one, the
  fresh page holds that request and the current page stays current, so at most one
  page's tail is unused per such request until the arena is released.
- **The inline path needs the inliner**: where `VTR_ALLOC_FORCE_INLINE` is empty (under
  AddressSanitizer) or nothing inlines (`-O0`), every allocation takes the out-of-line
  path. The results are the same; only the cost differs.
- **Adopting an arena over a caller's room takes the room**, which must then outlive the
  adopter.
- **Changing an arena_memory's hooks or pool while an arena holds a block** sends that
  block to the new ones when it goes back: change them only between arenas.
- **The 32-bit sizes are checked by reading only**: no hosted 32-bit preset runs
  `arena_test` (the freestanding ones skip `vtr_test`).

## Not supported
- Use from more than one core, or from an interrupt handler: an arena has one owner.
- Destructors: `make<T>` and `make_array<T>` refuse a type with one (a compile error,
  `arena_make_refused_1` and `_2`).
- Freeing an allocation other than the newest's tail (`shrink` returns false and changes
  nothing).

## Verification
`arena_test` (45 cases): the inline path's layout and alignment, zero-byte allocations,
pages kept current or not, runs of the request's size, the page size read from the pool
(256 B, 1000 B, 4 KiB and 64 KiB buffers), a pool that refuses, heap pages, `default_pool`
as the heap, the spare page (kept, taken, one only, given back on another size, give or
heap, off, at the memory's end, after a pool is set or pages become too small; an empty
arena's first request above 16 or above the spare's room), pages past `default_pool`'s
first chunk on demand, refusals and what follows them, alignments above 16 and at run
time, rewind across pages and runs and from before the first page, a shrink below a mark,
contract violations (alignment, stale positions, also at a reused block address, `adopt`)
in forked children, release and the destructor, `adopt`, an arena released from inside its
own newest block, peaks through rewind, shrink and release, a caller's room (alone, with
memory, emptied in place, unaligned, too small), `extend`, `shrink`, typed allocation
(alignment, zeroing reused memory, an overflowing count), and `test_memory`'s failures.
`arena_make_refused_0` to `_2` check that `make` and `make_array` refuse a type with a
destructor. The mutation spec is `tests/mutations.json`. `arena_footprint` checks the
example links nothing outside the arena's dependencies; the freestanding link probe links
it on the no-OS presets.

## Benchmarks
`arena_bench` runs decision 0114's probe cases
(`research/arena-fast-path/arena_probe.cpp`) against the real class: each operation makes
8 field entries (32 bytes, alignment 8) and 8 text copies (run-time sizes, alignment 1),
then goes back to where it began. Instructions per allocation, counted under callgrind
(`tools/perf/insn.py build/<preset>/vtr/arena/arena_bench --iterations 20000`: valgrind
3.22, 2026-12-16, Intel Core i7-4810MQ; a count the load does not change). The arena's
cases subtract "rewind alone" (the loop with the arena's mark and rewind, 92.1
instructions an operation on clang, 2026-12-17; the linux-gcc column was taken against
its rewind before `rewind` was reworked), the others "loop alone" (37.1), each over 16:

| Case | linux-clang (-O2) | linux-gcc (-Og) | the probe, clang-20 -O2 |
|---|---|---|---|
| `alloc::arena` allocate | 11.81 | 13.94 | 12.00 |
| `alloc::arena` make<field> (zeroes the entry) | 14.38 | 17.94 | 15.06 |
| bare offset bump | 15.25 | 16.38 | 15.25 |

The bare bump matches the probe exactly on clang. The probe's other two forms, an arena
over a span inlined (18.75) and the same through an erased reference (35.44), were removed
with the types (decision 0114 item 9.6; the CHANGELOG's 0.1.0 entry). The arena's own
cases count 0.2 and 0.7 fewer: the probe's stand-in reset its bump with one store each
operation and was subtracted against the loop alone, where the class rewinds through
`rewind` (out of line) and is subtracted against that rewind. The linux-gcc preset builds
at -Og, not the probe's -O2: the adapters are not inlined into the loop there, which adds
calls to every case; the arena's allocate is still inlined into them and its constant
alignment folded.

The inlined code (`llvm-objdump-20 -d` of the benchmark's loop). A 32-byte entry at
alignment 8 is, on gcc, two loads, an add, an and, a subtract, a compare, a branch, an
add (`lea`) and a store: 9 instructions, as 0114 counted; clang has the same with one
register copy more (10), keeping the page's end for the text that follows. Text at
alignment 1 with the fields in registers is a subtract, a compare, a branch, an add and a
store: 5 on clang, as 0114 counted; gcc, which loads them in each adapter call, adds the
two loads (7).

The slow path, per operation (one allocation and a release): a page taken from a
`buffer_pool` and given back, 289.1 instructions on clang (460.1 on gcc); an 8 KiB run
from `default_pool`, 298.4 (421.2).

Nanoseconds per operation (`tools/bench/collect.py`) wait for a quiet machine.
