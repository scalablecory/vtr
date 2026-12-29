# Phase 12e: a transactional store (files, ordered collections, embeddings)

*Milestone numbers below are the ones before 2026-12-28:
[old and new](done/README.md#the-milestones-old-numbers).*

One device-local database, in the role SQLite plays, over a `block_device`: a
transactional filesystem, ordered key-value collections and embedding (vector)
collections, all inside one optimistic transaction. The owner's example is the bar: read
a file, create a new file from it, add an object for it, add its embeddings, and mark
the source file as processed, in one transaction that commits or does not.

`vtr::txstore` (a new libraries/storage/txstore/), with the generic reductions it needs in
`vtr::reduce` (a new libraries/core/reduce/, accelerated in `hal/`). Added on 2026-12-13 from
a discussion with the owner. The owner's terms: performance and flexibility are the
goals, the design choices are Claude's, and it is done before hardware bring-up (phase
15). It is part of M18, the rest of the libraries (`plan/milestones.md`, "The milestones
after M4"); it runs after phase 13j, so it is written exception-first, and on phase 12's
block and SD work. No code exists yet; the first item is the decision
record.

The design (the owner's numbered decisions, Claude's, the API, the storage engine,
threading, the embedding index, what measurement settles, known limits, references and
the log) is in [design/txstore.md](../design/txstore.md), moved there on 2026-12-14.

## Items

In order. The `reduce` track (items 2 and 13) is independent of the engine track and can
run beside it. The single-threaded build is finished whole (items 3 to 11) before the
multi-threaded one starts. Every test stays under a minute; long runs are measurement
jobs (the `measure` skill), not ctest.

- [ ] 1. Decision record (the next free number; `- Governs:` the new directories): the
      model, both decision lists in `design/txstore.md`, the on-disk format, and the relation to decision
      0051's durability contract. The optimistic model's precedents (FoundationDB's
      conflict ranges, SQLite's `BEGIN CONCURRENT`, LevelDB's memtable) are checked
      against their sources here; this file cites them from memory.
- [ ] 2. `reduce`: the concept, the scalar reference with its fixed summation order, the
      contract suite (every implementation equals the reference bit for bit; accuracy
      against a `long double` reference), a benchmark with first numbers. The
      `new-library` gates.
- [ ] 3. `txstore` skeleton (the `new-library` layout) with the format: superblocks,
      segments, the extent allocator, checksums, `format` and `mount`, and the
      single-threaded page cache with pins. A fuzz target for mount on a damaged image,
      with seeds, in the same commit.
- [ ] 4. The byte-comparable key encoding for every key type and tuples of them, with
      its fuzz target and an order test against the types' own comparison.
- [ ] 5. The copy-on-write B+tree: get, put, erase, range erase, forward and reverse
      cursors, bulk load, overflow values. Differential tests against an in-memory
      model under seeded random operations.
- [ ] 6. The redo log, the delta, checkpoint under a budget, and recovery.
- [ ] 7. Transactions: write sets with spill, read sets with coarsening, validation,
      group commit, both durabilities, early dooming, the snapshot bound, `run`. A
      serializability test: seeded interleavings whose committed result equals some
      serial order of the committed transactions.
- [ ] 8. The ordered view, with create and drop and the catalog check.
- [ ] 9. The file view: directories, files, sparse I/O, attributes, open by ID.
- [ ] 10. `check`, and crash testing on `block::memory_device`: a power cut after every
      persistence event of short operation sequences, and seeded cuts in long ones. Each
      image remounts to exactly one committed prefix, with no extent owned twice and
      none referenced that is free. Item 15's technique table
      (`research/txstore-12e.md` section 1.5) is the checklist. Most crash bugs need
      three or fewer operations after a flush, so the exhaustive sequences go that deep.
  - [ ] First, in libraries/storage/block (`exfat` can use it too): `memory_device` takes
        an explicit outcome for each unflushed write (kept, lost or torn), not only a
        seeded one, so the crash states can be enumerated exhaustively.
  - [ ] The log-tail cases: garbage after the last record, a record from an earlier lap
        of the circular log, and records landed out of order.
  - [ ] A serializability oracle for the concurrency tests: brute force for small
        histories, and an Elle-style list-append check for large ones.
- [ ] 11. The embedding view: the partition tree, both code policies, the rotation and
      its acceptance test (Claude's decision 18), insert, search, split, merge,
      reassignment, exact erase, read-your-writes. Recall tests against exact search on
      generated clustered data: recall at fixed effort, and after churn (Claude's
      decision 20).
- [ ] 12. `multi_threaded`, in three steps, each under TSan: the shared page cache and
      the device requests; the lock-free-read delta with read-only snapshots on any
      core; read-write transaction bodies on any core. A footprint gate shows the
      single-threaded build has no atomics, locks or messages from it.
- [ ] 13. The accelerated reductions in `hal/`: NEON and AVX2, each passing `reduce`'s
      contract suite, each kept only where its benchmark shows a meaningful gain over
      the reference (the numbers recorded in the README).
- [ ] 14. Benchmarks with first numbers and the machine: against SQLite and LMDB on
      Linux at equal durability, against `exfat` for file I/O, recall and page reads per
      query on public embedding sets, write amplification at the engine and at the
      device, scaling of cached searches from one to four cores.
- [ ] 15. External evidence: a survey of what SQLite's, LMDB's and littlefs's test
      suites and the ANN benchmark methodology check, as a checklist beside the README;
      each idea that applies becomes a test of ours (ideas, never code).
- [ ] 16. The store in the `rpi-zero-2w` composition on QEMU, on its SD card, with its
      simulated twin (fixed seeds, device faults). On the board itself it is phase 15's.
- [ ] 17. The README (API, ownership and cancellation contract, the contract points
      in `design/txstore.md`, `Untrusted input:`, the numbers), a standalone example that runs the
      owner's example, the pay-for-use tests (an image using only files links no
      embedding code; `sizeof` of the hot types), `check.py gate` for both components,
      and the adversarial review with its findings fixed or carried.

Exit criteria: the owner's example runs as one transaction on Linux, in the simulated
twin and in the `rpi-zero-2w` image on QEMU; the crash tests, the serializability test
and the recall tests pass; the single-threaded and multi-threaded builds both pass, the
latter under TSan; the benchmarks have their first numbers; both components pass their
gates and the adversarial review is clean or its findings are carried.
