# arena tests

The evidence behind the Verification summary in `../README.md`. The mutations are in
`mutations.json` (`tools/mutate.py --spec libraries/core/arena/tests/mutations.json`).

## arena_test

`tests/arena_test.cpp` (45 cases):

- The inline path's layout and alignment; zero-byte allocations; alignments above 16 and
  at run time; typed allocation (alignment, zeroing reused memory, an overflowing count).
- Pages: kept current or not; the page size read from the pool (256 B, 1000 B, 4 KiB and
  64 KiB buffers); a pool that refuses; heap pages; runs of the request's size; pages past
  `default_pool`'s first chunk on demand.
- The spare page: kept, taken, one only, given back on another size, give or heap, off, at
  the memory's end, after a pool is set or pages become too small; an empty arena's first
  request above 16 or above the spare's room.
- Refusals and what follows them, and `test_memory`'s failures.
- Rewind across pages and runs and from before the first page; a shrink below a mark;
  peaks through rewind, shrink and release; `extend` and `shrink`.
- Release and the destructor; `adopt`; an arena released from inside its own newest block.
- A caller's room: alone, with memory, emptied in place, unaligned, too small.
- Contract violations (alignment, stale positions, also at a reused block address,
  `adopt`), in forked children.

## arena_make_refused

`tests/arena_make_refused.cpp`, compiled by the tests `arena_make_refused_0` to `_2`:
`make` and `make_array` refuse a type with a destructor.
