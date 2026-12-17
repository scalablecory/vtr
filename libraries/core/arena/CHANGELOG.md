# Changelog: arena

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Experimental. The one per-request arena (decision 0114): `alloc::arena`, a concrete
  class whose allocation inlines to a pointer bump; its slow path in `src/arena.cpp`
  takes pages from an `arena_memory`'s buffer pool (or heap pages) and larger runs from
  the heap (`default_pool` by default). Marks and rewind across pages and runs,
  `release` (safe from inside one of the arena's own blocks), `adopt`, `extend` and
  `shrink` of the newest allocation, a caller's room kept across releases, `used`,
  `held`, `peak` and per-memory `arena_stats`. `testing::test_memory`: a counting,
  failing, poisoning heap for tests.
- Known hazards (README): a page that leaves less room holds its request alone; the
  inline path needs the inliner; adopting an arena over a caller's room takes the room.
