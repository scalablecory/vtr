# Changelog: arena

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- A usage guide (`USAGE.md`) and six examples whose output is tested. The per-test list
  moved from the README to `tests/README.md`.
- Known hazards, now in the README; the code is as it was:
  "What the arena handed out dangles silently after a release."
  "An empty span is not a refusal."
  "A fixed pool of pages is no limit." and "A mark of another arena is not noticed."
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
