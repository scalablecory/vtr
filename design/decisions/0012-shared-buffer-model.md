# 0012: Shared buffer model

- Status: accepted
- Date: 2026-12-06
- Phase: 1
- Governs: `libraries/core/buffer/`

## Decision
- `vtr::lease` (40 bytes): exclusive owner of storage with an active region, headroom and
  tailroom, and a release function pointer + context (no virtual dispatch, no allocation).
  A null release function means borrowed static storage.
- `basic_slice<Counter>` (16 bytes): retained immutable sub-range of shared storage.
  `share<Counter>(lease&&)` converts a lease in place: the control block lives in the
  lease's headroom, so sharing never allocates. `local_count` is a plain integer (one
  core); `atomic_count` uses acquire/release atomics for cross-core sharing.
- `chain<Slice, N>`: bounded segment list with find, copy-out and consume across
  boundaries. (Decision 0256 took out the scatter/gather list that stood here, which had
  no user, lets `share()` use the room behind the bytes too, and adds `line_reader`.)
- `buffer_pool`: fixed-size buffers carved from caller memory, LIFO reuse, per-buffer state
  byte catching double release, live/cached/reserved accounting.
- DMA and registered memory are hooks only (`dma_mapper` concept, `device_address`); the
  platform implements them.

## Consequences
- A slice's retained cost is its backing capacity (`backing_capacity()`), which retention
  budgets must charge.
- `share()` requires headroom; pools for shareable data reserve it.
