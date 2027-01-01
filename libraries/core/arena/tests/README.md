# arena tests

The evidence behind the Verification summary in `../README.md`. The mutations are in
`mutations.json` (`tools/mutate.py --spec libraries/core/arena/tests/mutations.json`).

## arena_test

`tests/arena_test.cpp` (46 cases):

- The inline path's layout and alignment; zero-byte allocations; alignments above 16 and
  at run time; typed allocation (alignment, zeroing reused memory, an overflowing count).
- Pages: kept current or not; the page size read from the pool (256 B, 1000 B, 4 KiB and
  64 KiB buffers); an empty pool; heap pages; runs of the request's size; pages past
  `default_pool`'s first chunk on demand.
- The spare page: kept, taken, one only, given back on another size, give or heap, off, at
  the memory's end, after a pool is set or pages become too small; an empty arena's first
  request above 16 or above the spare's room.
- The program's last line, in a child process: without memory for a page, for a run and
  past a caller's room; for a size and an alignment over `max_request`, where the heap is
  not asked; and for a count whose bytes wrap.
- Rewind across pages and runs and from before the first page; a shrink below a mark;
  peaks through rewind, shrink and release; `extend` and `shrink`.
- Release and the destructor; `adopt`; an arena released from inside its own newest block.
- A caller's room: alone, with memory, emptied in place, unaligned, too small.
- Contract violations (alignment, stale positions, also at a reused block address,
  `adopt`), in forked children.

## arena_from_test

`tests/arena_from_test.cpp` (11 cases): an empty pool with `only`, which ends the program,
with `then_heap` and with a heap of the caller's, with state and without; a heap with a
limit, which does not compile; small pieces after an empty pool
sharing heap pages of the buffers' size; every block back where it came from, at a rewind
and at the end; a heap alone, with the page size asked for; the spare page and the counts
of several arenas over one supply; buffers of 48 to 63 bytes that panic, and of 64 that
give a page; an object's bytes as the first room.

## arena_vector_test

`tests/arena_vector_test.cpp` (14 cases): elements in order, growth in place and by
moving; the program's last line when the arena is full, and for a count no memory could
hold; each kind of text, with zeros inside it;
elements added from the list itself, also over their own old place; at most four times the
bytes held; `reserve`, `truncate`, `pop_back`, `clear`, moves, and alignments up to 64.

## arena_allocator_test

`tests/arena_allocator_test.cpp` (5 cases): a `std::vector` of elements that count
themselves, all gone with it; its newest piece free again at once, and an older one only
with the arena; the program's last line for a list that does not fit, and for a count too
large; elements aligned to 64; and moves and swaps between vectors of two arenas.

## arena_late_test

`tests/arena_late_test.cpp` (6 cases): marks of another arena, empty or not, that panic in
every build; those of an arena that is gone, which only a Debug build notices (other
builds check that they pass); and what a Debug build overwrites at a release and a rewind,
and what not. The overwriting is checked on linux-gcc and linux-asan, and on linux-clang
that the bytes stay.

## arena_make_refused

`tests/arena_make_refused.cpp`, compiled by the tests `arena_make_refused_0` to `_3`:
`make`, `make_array` and `arena_vector` refuse a type with a destructor.
