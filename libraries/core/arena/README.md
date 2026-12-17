# arena

Status: experimental (0.1.0). Decision 0114.

Names: target `vtr::arena`, include `<vtr/arena/...>`, namespace `vtr::alloc` (shared with
`allocators`).

The one per-request arena: a concrete class with no template parameter and no type
erasure, whose allocation inlines to a pointer bump, and whose slow path (a page from a
buffer pool, or a larger run from the general-purpose heap) is compiled once in
`src/arena.cpp`. Every allocation a request or response makes, in templates and `.cpp`
files alike, goes through one `alloc::arena&`. It is not a general heap: nothing is freed
one allocation at a time, and it runs no destructor.

- An inline fast path: a constant alignment of at most 16 is two loads, an align, a
  compare, a branch and a store; any other alignment, and a request the current page
  cannot hold, goes out of line.
- Pages on demand from an `arena_memory`'s buffer pool, whatever its buffer size (read at
  run time), or heap pages of `page_bytes`; a run of exactly the request's size from the
  heap for anything larger; no ceiling of its own.
- A refused allocation is `nullptr`, counted; the arena goes on.
- Marks and rewind across pages and runs; release, which may run from inside one of the
  arena's own blocks; `adopt`, which moves a request's memory to another owner without
  moving a byte.
- `extend` and `shrink` of the newest allocation in place.
- A caller's room as the first block, kept across releases.
- `used()`, `held()` and an exact `peak()`; per-memory `arena_stats` written only off the
  fast path.
- `testing/memory.hpp`: a counting, failing, poisoning heap for tests of code that takes
  an arena.

API: `vtr/arena/arena.hpp` (`arena`, `arena_memory`, `arena_stats`),
`vtr/arena/testing/memory.hpp` (`testing::test_memory`).

```cpp
static vtr::fixed_buffer_pool<4096, 64> pages;        // per core, made by the composition
vtr::alloc::arena_memory memory{.pages = &pages};
vtr::alloc::arena arena(memory);                       // one per request
auto* entries = arena.make_array<entry>(count).data(); // nullptr: answer 503
auto name = arena.copy(text);                          // std::nullopt likewise
arena.release();                                       // the request ended
```

Example: `examples/arena_example.cpp` (a memory over a page pool, an arena per request
with typed entries, text, a rewound step and a run, and the stats after both releases).

Untrusted input: none
Footprint gate: `arena_footprint`

## Files
- `include/vtr/arena/arena.hpp`: `arena` (the inline path, typed allocation, `extend`,
  `shrink`, `mark`, accessors), `arena_memory`, `arena_stats`, `default_take` and
  `default_give`.
- `include/vtr/arena/testing/memory.hpp`: `testing::test_memory`.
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
header) or a heap block from `arena_memory::take` (`default_pool` by default); none on
the inline path.

### Errors
Nothing throws. A refusal (the pool and the heap both said no, or a size or alignment
over `alloc::max_request`) is `nullptr` from `allocate` and `make`, an empty span from
`make_array`, `std::nullopt` from `copy`, counted in `arena_stats::refusals`: exhaustion
the caller can wait out, since memory comes back as other requests end (decision 0096
item 4). A refusal changes nothing in the arena. An alignment that is not a power of two,
a rewind to a position already rewound past, and an `adopt` into an arena that holds a
block or draws from other memory are contract violations: they panic.

## Limits and frames
- No ceiling of its own: the limits that bound a request (head size, body size, streams)
  bound its arena.
- `header_bytes` (48 on 64-bit targets, 32 on 32-bit) at the start of every block; a
  page's room is its size rounded down to 16, less the header.
- A size or alignment above `alloc::max_request` is refused.
- Seven words per arena (56 bytes on 64-bit targets, 28 on 32-bit), checked by a test.
- No coroutine frames.

## Known hazards
- **A page that leaves less room holds its request alone**: when a request does not fit
  the current page and a fresh page would leave less room than the current one, the
  fresh page holds that request and the current page stays current, so at most one
  page's tail is unused per such request until the arena is released.
- **The inline path needs the inliner**: where `VTR_ALLOC_FORCE_INLINE` is empty (under
  AddressSanitizer) or nothing inlines (`-O0`), every allocation takes the out-of-line
  path. The results are the same; only the cost differs.
- **Adopting an arena over a caller's room takes the room**, which must then outlive the
  adopter.

## Not supported
- Use from more than one core, or from an interrupt handler: an arena has one owner.
- Destructors: `make<T>` and `make_array<T>` refuse a type with one (a compile error,
  `arena_make_refused_1` and `_2`).
- Freeing an allocation other than the newest's tail (`shrink` returns false and changes
  nothing).

## Verification
`arena_test` (29 cases): the inline path's layout and alignment, zero-byte allocations,
pages kept current or not, runs of the request's size, the page size read from the pool
(256 B, 1000 B, 4 KiB and 64 KiB buffers), a pool that refuses, heap pages,
`default_pool` as the heap, refusals and what follows them, alignments above 16 and at
run time, rewind across pages and runs and from before the first page, contract
violations (alignment, stale positions, `adopt`) in forked children, release and the
destructor, `adopt`, an arena released from inside its own newest block, peaks through
rewind, shrink and release, a caller's room (alone, with memory, unaligned, too small),
`extend`, `shrink`, typed allocation (alignment, zeroing reused memory, an overflowing
count), and `test_memory`'s failures.
`arena_make_refused_0` to `_2` check that `make` and `make_array` refuse a type with a
destructor. The mutation spec is `tests/mutations.json`. `arena_footprint` checks the
example links nothing outside the arena's dependencies; the freestanding link probe
links it on the no-OS presets.

## Benchmarks
