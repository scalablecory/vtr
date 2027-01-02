# Changelog: arena

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Changed (decision 0295): an arena without memory ends the program, with `out of memory:
  arena, <n> bytes`, and no call says no. `copy` returns a `std::string_view` and
  `make_array` a `std::span<T>`; `arena_vector`'s `push_back`, `append` and `reserve`
  return nothing; `make` and `allocate` are never null; `arena_allocator` throws nothing.
  `arena_array` is gone. `arena_from` and `pages_from` refuse a heap with a limit when
  they are compiled (`arena_heap`).
- New hazard in the README: "A stranger who fills an arena of fixed size ends the
  program."
- New: `arena_allocator<T>`, by which the standard's containers take their memory from an
  arena, and `arena_std_vector<T>`, a `std::vector` with it: for elements that have a
  destructor, which `arena_vector` refuses.

- An arena says that it belongs to one core (`for_one_core`), so `net::run_on_every_core`
  refuses to give one to all.
Usage guide unchanged: a program does not write it.
- `arena_from` and `pages_from` (decision 0251): the line that makes an arena says what it
  draws from, and what follows when the pool is empty: `then_heap`, `only`, or a heap.
- `page_supply` is the name of what `arena_memory` was; the old name stays as an alias.
- When the pool refuses a page, the arena takes a heap page of the buffers' size and serves
  the next small pieces from it. Each piece was a heap block of its own.
- `arena_vector<T>`: a list that grows in an arena.
- `make_array` returns an `arena_array<T>`, a `std::span<T>` with an `if (!x)` for "no
  memory", as `make` and `copy` have.
- A Debug build (`CMAKE_BUILD_TYPE=Debug`) overwrites with 0xdd what goes back. It costs
  that build, in instructions (`arena_bench` with `insn.py`, linux-gcc at `-Og`): a page
  taken and given back 483 to 4643, an 8 KiB run 463 to 8706, and a rewind of 16 pieces 178
  to 215. Other builds have no code for it.
- `rewind` to a mark of another arena, empty or not, panics where the header says so.
- A usage guide (`USAGE.md`) and eight examples whose output is tested. The per-test list
  moved from the README to `tests/README.md`.
- Known hazards, now in the README:
  "What the arena handed out dangles silently after a release."
  "An `arena_vector` does not know that its pieces went back"
  "A growing pool is no limit." and "Not every mark of another arena is noticed." The one
  about hooks and pool is now "Changing a `page_supply`'s hooks or pool while an arena
  holds a block".
- `rewind` takes its position by `const&` and checks the serial, restores the fields and
  only then hands the newer blocks to an out-of-line give-back; `release` has short paths
  for a heap page kept as the spare, a room held alone and a single block, and no second
  function. `arena_bench` (linux-clang): rewind alone 108.1 to 92.1 instructions, a page
  taken and given back 273.1 to 248.1, a run 322.7 to 292.7.
- Each block's header carries a serial number from `arena_memory::serial`, and a position
  records its newest block's: a rewind to a position whose block went back panics even
  when a later block reuses its address. A rewind to a position in the current page past
  where the page is (a shrink below it) keeps the page where it is, so a shrink no longer
  ends a mark. A spare that can no longer be taken (a pool set, pages too small) goes back
  at the next block taken. The header states that a zero-byte allocation at an alignment
  up to 16 moves the position to it, and that the hooks and pool change only while no
  arena over the memory holds a block. `allocate_slow` drops a zero-size test no request
  reaches. Known hazards gain "Changing an arena_memory's hooks or pool while an arena
  holds a block" and "The 32-bit sizes are checked by reading only".

- Experimental. The one per-request arena (decision 0114): `alloc::arena`, a concrete
  class whose allocation inlines to a pointer bump; its slow path in `src/arena.cpp`
  takes pages from an `arena_memory`'s buffer pool (or heap pages) and larger runs from
  the heap (`default_pool` by default). Marks and rewind across pages and runs,
  `release` (safe from inside one of the arena's own blocks), `adopt`, `extend` and
  `shrink` of the newest allocation, a caller's room kept across releases, `used`,
  `held`, `peak` and per-memory `arena_stats`. `testing::test_memory`: a counting,
  failing, poisoning heap for tests.
- `arena_memory` keeps one heap page an arena gives back as its spare (`keep_spare`,
  `spare_page`), and an empty arena takes it first: a request's page take and give on
  the slow path's short paths (`first_from_spare`, `release()`'s). A run-time alignment
  of at most 16 is served inline.
- `release()` of an arena holding only a caller's room empties it in place (a short
  path before `release_more`), so a scratch arena over a room costs its constructor and
  a few instructions to give back. `testing::room_for<Bytes>` (`testing/room.hpp`): a
  room with space for the block header and `Bytes` bytes.
- `arena_bench` drops its `span_arena` and `arena_ref` cases, removed from allocators
  (decision 0114 item 9.6); the typed allocation is no longer mirrored there.
- Known hazards (README): a page that leaves less room holds its request alone; the
  inline path needs the inliner; adopting an arena over a caller's room takes the room.
