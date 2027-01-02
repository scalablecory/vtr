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
- `arena_from(buffers, alloc::then_heap)` makes an arena and says at that line what it
  draws from: a buffer pool and then the heap, or `alloc::only` the pool, or a heap.
  `pages_from` makes the same source once for many arenas.
- Pages on demand from a `page_supply`'s buffer pool, whatever its buffer size (read at
  run time), or heap pages of `page_bytes`. When the pool has no buffer to lend, a heap
  page of its buffers' size; for anything larger than a page, a run of exactly the
  request's size from the heap. Each goes back to where it came from. No ceiling of its
  own.
- `arena_vector<T>`: a list that grows in an arena, its elements side by side.
- `arena_std_vector<T>`: a `std::vector` in an arena, for elements with a destructor, and
  `arena_allocator<T>` for the standard's other containers.
- One spare heap page kept by the memory (`keep_spare`, decision 0113's one spare): an
  empty arena's first page is the spare and a released arena's only page becomes it,
  each in a few tens of instructions, and no page is held for an arena that holds none.
- Every call gives what it was asked for. Without memory the program ends, with
  `out of memory: arena, <n> bytes` as its last line (decision 0295).
- Marks and rewind across pages and runs; release, which may run from inside one of the
  arena's own blocks; `adopt`, which moves a request's memory to another owner without
  moving a byte.
- `extend` and `shrink` of the newest allocation in place.
- A caller's room as the first block, kept across releases.
- `used()`, `held()` and an exact `peak()`; per-memory `arena_stats` written only off the
  fast path.
- A Debug build (`VTR_DEBUG_FILL`, from `pools`) overwrites with 0xdd what a release or a
  rewind takes back. Other builds have no code for it.
- `testing/memory.hpp`: a counting, poisoning heap for tests of code that takes an arena;
  `testing/room.hpp`: a caller's room of a given size, header included.

API: `vtr/arena/arena.hpp` (`arena`, `page_supply`, `arena_stats`),
`vtr/arena/arena_from.hpp` (`arena_from`, `pages_from`, `then_heap`, `only`,
`default_heap`), `vtr/arena/arena_vector.hpp` (`arena_vector`),
`vtr/arena/arena_allocator.hpp` (`arena_allocator`, `arena_std_vector`),
`vtr/arena/testing/memory.hpp` (`testing::test_memory`), `vtr/arena/testing/room.hpp`
(`testing::room_for`). `arena_memory` is an older name of `page_supply`.

Examples: `examples/arena_example.cpp` (a server's notes, in its packets' pool),
`examples/arena_large.cpp` (a piece larger than a buffer), `examples/arena_pieces.cpp` (a
struct, its text and its list), `examples/arena_guests.cpp` (a list of unknown length over
`gheap`, and a broken line taken back), `examples/arena_room.cpp` (a room on the stack
first), `examples/arena_order.cpp` (limits on what strangers take),
`examples/arena_late.cpp` (text kept too long) and `examples/arena_guests_test.cpp` (a
test that counts what an arena holds).

Untrusted input: none.
Footprint gate: `arena_footprint`.

## Files
- `include/vtr/arena/arena.hpp`: `arena` (the inline path, typed allocation, `extend`,
  `shrink`, `mark`, accessors), `array_bytes`, `page_supply`, `arena_stats`,
  `default_take` and `default_give`.
- `include/vtr/arena/arena_from.hpp`: `arena_from`, `pages_from`, the names of what
  follows an empty pool, and `arena_heap`, what may: a heap with a limit
  (`alloc::can_refuse`) does not compile.
- `include/vtr/arena/arena_vector.hpp`: `arena_vector`.
- `include/vtr/arena/arena_allocator.hpp`: `arena_allocator`, a standard allocator, and
  `arena_std_vector` (hosted).
- `examples/guest_list.hpp`: the reader of a line that an example and its test share.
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

A `page_supply` outlives every arena over it; its pool, when set, outlives it. An arena
from `arena_from` holds its own, so two of them never `adopt` each other. A
caller's room outlives the arena and is never given back. Release reads each block's
header before giving it back and touches no field of the arena after the first give, so
an arena may live in one of its own blocks (a handler's frame that holds the request's
memory).

Allocation: per block, a buffer pool page (when the pool's `can_lend()` says that there is
one; detached into the block's header) or a heap block from `page_supply::take`
(`default_pool` by default), or the memory's spare page; none on the inline path. A heap
page that stands in for a buffer the pool has not counts in `runs_taken` and goes back to
the heap, never to the pool or the spare.
With `keep_spare` (the default; not in `test_memory`), the memory holds at most one heap
page between arenas, given back through the `give` it came with when the memory is
destroyed or `spare.drain()` runs, or when the next take finds it kept under other hooks
or another page size, or no longer takeable (a pool set, or `page_bytes` too small for a
page). The hooks and the pool change only while no arena over the memory holds a block: a
block goes back through them as they are then.

Positions: a position names its newest block by address and serial number (from
`page_supply::serial`), so a rewind to one whose block went back panics even when a later
block of the same supply has the address. With no block, it carries the arena's address,
so another arena's panics too. A shrink below a position leaves it usable; a rewind to a
position in the current page past where the page is keeps the page where it is.

### Errors
Nothing throws, and nothing says no. When neither the pool nor the heap has memory, for a
size or an alignment over `alloc::max_request`, and for an array whose bytes no size can
count, the program ends with `out of memory: arena, <n> bytes` (decision 0295), or with
the line of the heap that it asked. So a size that a peer or a file names is compared with
a limit before the arena is asked for it. An alignment that is not a power of two, a
rewind to a
position whose block the arena does not hold, an `adopt` into an arena that holds a block
or draws from other memory, and a pool of buffers under 64 bytes (48 on a 32-bit target)
in `arena_from` are contract violations: they panic.

## Limits and frames
- No ceiling of its own: the limits that bound a request (head size, body size, streams)
  bound its arena.
- `header_bytes` (six words rounded up to 16: 48 on 64-bit targets, 32 on 32-bit) at the
  start of every block; a page's room is its size rounded down to 16, less the header.
- A zero-byte allocation takes no bytes, but at an alignment of at most 16 it moves the
  page's position to that alignment, as any allocation does.
- A size or alignment above `alloc::max_request` ends the program.
- Seven words per arena (56 bytes on 64-bit targets, 28 on 32-bit), checked by a test. One
  from `arena_from` holds its supply too: 26 words.
- An `arena_vector` that moves at each growth holds up to four times its elements' bytes
  until the arena is released; `reserve` avoids it.
- No coroutine frames.

## Known hazards
- **What the arena handed out dangles silently after a release.** The page is usually the
  spare and is used again, so an old view reads the next request's bytes, and
  AddressSanitizer sees nothing. A Debug build overwrites it, so it reads garbage until
  the next use; `testing::test_memory` frees and poisons it. A file compiled without
  `VTR_DEBUG_FILL` in a program that has it elsewhere only loses that diagnostic.
- **An `arena_vector` does not know that its pieces went back**, at a release or at a
  rewind past its last growth. `clear()` is no cure: it keeps the old place. After an
  `adopt` its elements stay, and it still grows from the arena that was emptied.
- **A stranger who fills an arena of fixed size ends the program.** That is one over a
  caller's room without memory behind it, or from `arena_from(pool, alloc::only)`. Use
  them where the program's own limits bound what goes in, each alignment's padding and the
  header of every block counted, or give the arena a heap.
- **A growing pool is no limit.** `arena_from(pool, alloc::only)` over a
  `paged_buffer_pool` goes on until the machine's memory ends. A `page_supply` whose
  `pages` are set by hand goes on to its `take`.
- **Not every mark of another arena is noticed.** One of an arena that is gone passes, but
  in a Debug build, when this one has the same first buffer and a supply of its own, or
  the same room. In every build, so does one within a page that an earlier rewind went
  back past, and one of an empty arena that stood at this one's address.
- **A page that leaves less room holds its request alone**: when a request does not fit
  the current page and a fresh page would leave less room than the current one, the
  fresh page holds that request and the current page stays current, so at most one
  page's tail is unused per such request until the arena is released.
- **The inline path needs the inliner**: where `VTR_ALLOC_FORCE_INLINE` is empty (under
  AddressSanitizer) or nothing inlines (`-O0`), every allocation takes the out-of-line
  path. The results are the same; only the cost differs.
- **Adopting an arena over a caller's room takes the room**, which must then outlive the
  adopter.
- **Changing a page_supply's hooks or pool while an arena holds a block** sends that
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
[tests/README.md](tests/README.md) has the evidence, case by case.

- `arena_test` (46 cases): layout and alignment, pages, runs and the spare, the end
  without memory, marks and rewind, release, `adopt`, a caller's room, contract
  violations.
- `arena_from_test` (11 cases): each source, an empty pool, and where each block goes
  back.
- `arena_vector_test` (14 cases): growth, the end without memory, texts, alignment.
- `arena_allocator_test` (5 cases): a `std::vector` in an arena, the end without memory,
  moves.
- `arena_late_test` (6 cases): marks of other arenas, and a Debug build's overwriting.
- `arena_make_refused_0` to `_3`: a type with a destructor is refused.
- The examples' output, compared line for line.
- Mutations: `tests/mutations.json`.
- `arena_footprint`: the example links nothing outside the arena's dependencies. The
  freestanding link probe links the arena on the no-OS presets.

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
`buffer_pool` and given back, 247.1 instructions on clang; an 8 KiB run from
`default_pool`, 293.4 (2026-12-24, Ryzen 9 5950X).

Time per operation: 2026-12-25, Ryzen 9 5950X (32 hardware threads, WSL2, not pinned),
linux-clang, the fastest of 5 runs under the machine lock, 1-minute load 0.93 to 1.06
(`tools/bench/collect.py arena_bench`). The first five are for the loop above, with its 16
allocations, and nothing is subtracted:

| Case | ns |
|---|---|
| loop alone | 2.2 |
| rewind alone | 4.4 |
| bare offset bump | 19.0 |
| `alloc::arena` allocate | 19.8 |
| `alloc::arena` make<field> | 20.9 |
| a page taken and given back | 11.3 |
| an 8 KiB run taken and given back | 14.6 |
