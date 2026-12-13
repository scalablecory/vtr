# Phase 12e: a transactional store (files, ordered collections, embeddings)

**Draft, under discussion with the owner (started 2026-12-13). The owner has placed it
before hardware bring-up (decision 9); the design and the items are still a proposal.**

One device-local database, in the role SQLite plays, over a `block_device`: a
transactional filesystem, ordered key-value collections and embedding (vector)
collections, all inside one optimistic transaction. The owner's example is the bar: read
a file, create a new file from it, add an object for it, add its embeddings, and mark
the source file as processed, in one transaction that commits or does not.

Working name `vtr::txstore` (`libraries/storage/txstore/`), one component (decision 10).
It started from the owner's research synthesis "Hybrid
Filesystem Database" (not in the repository), whose architecture this keeps where the
decisions below do not replace it.

## Decisions (the owner, 2026-12-13)

1. **One transaction covers everything.** Files, ordered collections and embedding
   collections commit in a single commit record.
2. **Optimistic concurrency**, not a global write lock: several write transactions are
   open at once and are validated at commit.
3. **Not relational.** No cascading deletes, no engine-maintained secondary indexes, no
   referential integrity. The caller cascades by hand and keeps its own second lookup
   paths as further collections in the same transaction.
4. **Two key-value concepts, not one shared C++ concept:**
   - an ordered collection: any key type with a total order (int, string, guid, blob,
     double, tuples of them), with seek and scan;
   - an embedding collection: the key is a vector, with distance and nearest operations.
   In both the value is whatever the caller wants (a URL, a file name, a guid, an int).
5. **Embedding keys** are optional ordered prefix components followed by the vector, for
   example `(file_id, vector)`. The prefix is the filter the engine enforces ("nearest
   within this file"); the value is the filter the caller applies to results. Both can be
   used at once.
6. **Embedding collections are multimaps.** A put never overwrites; identical vectors
   coexist.
7. **Distance kernels use intrinsics behind the HAL where they help meaningfully**, and
   the HAL concepts stay generic (reductions over spans, nothing that names vector
   search).
8. **It must work on embedded targets that cannot hold the data in RAM.**
9. **Order:** it is executed before hardware bring-up (phase 15). The owner has no
   opinion on where else it falls; that is Claude's (proposal 9).
10. **One component.** The views are parts of it, not libraries of their own. (The
    reductions' accelerated implementations still live in `hal/`, which the dependency
    rule requires.)
11. **The smallest RAM target is the Raspberry Pi Zero 2 W** (512 MB, four Cortex-A53
    cores, storage on an SD card; the `rpi-zero-2w` composition). Nothing is tuned for
    less.
12. **Read-only searches are multicore.** A read-only snapshot runs on any core, in
    parallel with the others and with the writers.
13. **Threading is a configuration:** the store is built single-threaded or
    multi-threaded. The page cache follows it: a single-threaded cache with no
    synchronization, or a shared one using fine-grained locking or atomics.

## Proposals (Claude; each stands until the owner changes it)

1. Serializable isolation by default, with read sets that coarsen when their arena fills
   (more conflicts, never a wrong commit). `nearest` and `within` are not validated.
2. Everything that writes lives on one executor, the engine core: read-write
   transactions, commit, checkpoint and maintenance. Parallel writers are not designed.
   Read-only snapshots run on any core in the multi-threaded build (decisions 12 and 13; "Threading" below).
3. The store runs on `block_device` only (SD, virtio-blk, NVMe). Decision 11's floor has
   an SD card, so nothing here needs raw flash: phase 12's raw-flash and
   littlefs-compatible item stays what the constrained targets use, independent of this
   phase.
4. Identifiers (file, entry, partition) are 64-bit and never reused, so a dangling
   reference stays dangling.
5. Keys of ordered collections are encoded to bytes whose bytewise order is the type's
   order, so one compiled tree serves every key type. Doubles: NaN has a fixed position
   and `-0.0` sorts before `+0.0`. Strings sort bytewise, no collation.
6. Float distance kernels fix their summation order (striped lanes, a fixed final
   reduction, no FMA) and every implementation matches the scalar reference bit for bit,
   so a database image gives the same results on every target.
7. A `nearest` cursor yields non-decreasing distances; a closer entry found after a
   farther one was yielded is skipped and counts as lost recall.
8. File copies that share extents (reference-counted extents) are deferred.
9. Order, under decision 9: not part of M5; after phase 13j, so it is written
   exception-first, and after phase 12's block and SD work it stands on.
10. Memory is still fixed arenas sized by configuration, but sized for decision 11: a
    delta and page cache of megabytes by default. No algorithm is bent to fit tens of
    KiB.

## API (draft)

It follows `exfat` and `io`: `task<result<T>>`, a library-local `error` enum,
`vtr::lease` for I/O buffers, a class templated on the device. Names are placeholders.

```cpp
// Collections are constants: name, key and value types, and for embeddings the metric.
inline constexpr ordered<guid, object_record> objects{"objects"};
inline constexpr embedding<prefix<file_id>, vec<float, 384>, chunk_ref, cosine>
    chunks{"chunks"};

template <io::block_device Device, class Config>
class database {
  task<result<transaction>> begin();      // read-write, optimistic
  task<result<snapshot>>    read_only();  // never validated, never conflicts; any core
};

class transaction {
  file_view files();
  auto operator[](const ordered<K, V>&);            // ordered view
  auto operator[](const embedding<P, Vec, V, M>&);  // embedding view
  task<result<void>> commit();            // error::conflict: run it again
};                                        // destroyed without commit: aborted
```

Ordered view:

```cpp
task<result<std::optional<V>>> get(const K&);
task<result<void>>             put(const K&, const V&);
task<result<bool>>             erase(const K&);
task<result<void>>             erase_range(key_range<K>);
task<result<cursor>>           seek(const K&, direction = forward);
// cursor: next() -> bool, key(), value()
```

Embedding view:

```cpp
task<result<void>>        put(const P&, const Vec&, const V&);
task<result<std::size_t>> erase(const P&, const Vec&);            // every match
task<result<std::size_t>> erase(const P&, const Vec&, const V&);  // matching value
task<result<void>>        erase_prefix(key_range<P>);
task<result<near_cursor>> nearest(const P&, const Vec& q, search{.effort = 16});
task<result<near_cursor>> within(const P&, const Vec& q, float radius, search);
// near_cursor: next() -> bool, distance(), key(), value()
```

File view: `open` by path or by ID, `create`, `read`/`write`/`append` taking a lease,
`truncate`, `remove`, `rename`, `mkdir`, a directory cursor, and
`get_attribute`/`set_attribute` for small named values ("processed" is an attribute, not
a content write).

The owner's example, error checks elided:

```cpp
task<result<void>> ingest(database& db, file_id source) {
  auto tx  = co_await db.begin();
  auto fs  = tx->files();
  auto in  = co_await fs.open(source);
  auto out = co_await fs.create("/derived/a.bin");
  // read from *in, write to *out
  co_await (*tx)[objects].put(new_id, {.file = out->id()});
  co_await (*tx)[chunks].put(out->id(), vector, {.offset = 0});
  co_await fs.set_attribute(*in, "processed", yes);
  co_return co_await tx->commit();
}
```

`db.run(ingest, source)` retries on `conflict`; it takes a named coroutine (no capturing
lambdas). Operations on a doomed transaction return `conflict` at once.

Contract points the documentation must state:
- A `nearest` cursor is open-ended: it keeps producing while pulled, up to the query's
  effort bound (the number of leaf partitions scanned). Unlimited effort is exact.
- A collection declared with a prefix expects queries to bind it; an unbound prefix costs
  in proportion to the number of distinct prefixes. Global search is a collection keyed
  by the vector alone, with the filter in the value.
- A value filter that rejects almost everything is slow (each rejected candidate costs an
  entry read); a filter that selective belongs in the prefix.
- A vector key matches exactly by its bits.

## The storage engine (draft)

**On storage:** two superblocks, a circular redo log, and segments holding tree pages and
data extents. Each collection is one copy-on-write B+tree. The file store's inodes,
directory entries, extent maps and attributes are such trees too.

**In RAM, all fixed arenas:** the page cache, each transaction's write set and read set,
and the delta: an ordered map of committed writes not yet folded into the trees.

A transaction:
1. **Begin** takes a snapshot: the tree roots and the commit sequence number.
2. **Reads** look in the write set, then the delta (entries up to the snapshot), then the
   tree, and record the key or range read.
3. **Writes** go to the private write set, which spills to temporary extents when it
   outgrows its arena. File data goes straight to fresh, unreferenced extents (written
   once, never through the log).
4. **Commit:**
   - flush this transaction's data extents, outside the exclusive step;
   - validate: fail if a write committed after the snapshot intersects the read set (the
     delta indexes those writes);
   - append one commit record to the log;
   - wait for a barrier shared with whoever else is committing (group commit);
   - move the write set into the delta, and mark open transactions whose reads it hit as
     doomed, so they fail at their next operation and not after more work.
5. **Checkpoint**, in the background under a budget: fold the delta into the trees by
   copy-on-write, publish the new roots in the superblock, release the log, and free old
   pages once no snapshot needs them.

**Recovery** loads the newest valid superblock and replays the log tail into the delta.
There is no undo; extents of uncommitted transactions were never recorded and are free.

Why this shape:
- The delta does three jobs: redo buffering, snapshot reads, conflict detection.
- A small commit is one sequential log write, not a path copy to the root. (A pure
  shadow-root tree, as LMDB has, makes every writer conflict at the root, so it cannot
  carry decision 2.)
- The delta's size is the scaling knob: a larger one means fewer checkpoints and less
  write amplification. Megabytes at decision 11's floor.

What conflicts, by store:

| Store | Conflict |
|---|---|
| Ordered | keys and ranges read against keys written |
| File content | byte ranges: extent-map rows are keyed `(file, offset)` |
| Directories | entries are keyed `(directory, name)`: two creates in one directory do not conflict unless a transaction listed it |
| Embeddings | inserts never conflict; searches are not validated; an erase conflicts on its entry |

Supporting rules:
- **No hot rows:** identifiers and extents are allocated outside validation (an in-memory
  reservation made durable by the commit record), and directories carry no modification
  time.
- **Snapshots are bounded:** a snapshot pins old pages and frozen deltas, so under space
  or memory pressure the oldest transaction fails with `snapshot_expired`.
- **Maintenance is ordinary budgeted transactions** (checkpoint, splits, merges,
  defragmentation); none excludes writers, and one that loses a conflict retries.
- **Optimistic cost is the caller's:** two workers that take the same file both do the
  work and one loses. Where that is likely the caller claims the file in a short
  transaction first; the engine adds no locks.

## Threading (draft, decisions 12 and 13)

The store takes a threading policy as a template parameter, `single_threaded` or
`multi_threaded`, and every synchronized part is chosen by it:

| Part | `single_threaded` | `multi_threaded` |
|---|---|---|
| Page cache | plain counters, no locks | one cache shared by all cores: atomic pin counts and reference bits, a short lock per hash bucket for insert and evict |
| Delta | plain pointer stores | single writer, lock-free readers |
| Snapshot begin, end, expiry | direct calls | a message to the engine core |
| Read-only snapshots | on the engine core | on any core |

In the multi-threaded build a read-only snapshot taken on any core sees every commit up
to the moment it was taken, and then touches the engine core only to begin and to end.
What makes that cheap is that almost everything it reads is immutable:

- **Tree pages never change in place** (copy-on-write), so their contents are read
  without locks. The shared cache synchronizes only a frame's lifecycle (find, pin, load,
  evict), never its bytes.
- **No lock is held across a suspension.** A bucket lock covers a lookup or an insert and
  nothing that awaits. A page being read from the device is a frame in a `loading` state
  with a list of waiters, not a held lock.
- **A pointer to a page carries that page's generation and checksum**, and a page that
  does not match is refused. That catches a location freed and reused under a stale
  reader, as well as corruption.
- **The delta is a single-writer ordered map that other cores read without locks**: the
  engine core links a node with one atomic store, readers skip entries newer than their
  snapshot, and nodes are freed only by resetting the whole arena after a checkpoint.
  LevelDB's memtable is this structure.
- **Begin and end are one message each to the engine core**, which records what the
  snapshot pins (the roots, the sequence number, the delta generation). Reclamation
  waits for every core's snapshots, not only the engine core's.
- **Expiry needs an acknowledgement.** Under pressure the engine marks a remote snapshot
  expired; the reader sees it at its next operation and acknowledges, and only then is a
  frozen delta's arena reset. Tree pages can be freed at once, since a stale read fails
  its generation check and returns `snapshot_expired`.

Searches inside a read-write transaction stay on the engine core.

Two limits:
- **The device decides how far cold searches scale.** An SD card runs one command at a
  time, so on decision 11's floor parallel searches gain on cached pages and on the
  arithmetic (code scans, the rerank), not on cache misses. NVMe has queues per core.
- **The single-threaded build carries none of this:** the atomics, the bucket locks and
  the registration messages exist only under `multi_threaded`, and the one-core
  footprint gate proves it.

## The embedding index (draft)

A per-prefix hierarchical k-means tree that grows by splitting (a B-tree for vectors),
with one-bit-per-dimension codes (RaBitQ) in the partitions and an exact rerank. The
closest precedent is CockroachDB's C-SPANN (SPANN's tree, SPFresh's incremental updates,
RaBitQ's codes, prefix columns, on a transactional key-value store).

Why, against the alternatives:
- Flat IVF needs training and a centroid count that goes stale as the collection grows.
- Graphs (HNSW, DiskANN) want every vector's code in RAM, an insert rewrites many
  neighbour lists (write amplification and conflicts), and a graph per prefix fails for
  small prefixes.
- The tree needs no special case for prefix size: 50 vectors are one root partition,
  searched exactly; five million are three levels.
- Partitions have a maximum size, so every maintenance step is bounded work.

Three internal ordered trees per collection, each led by the prefix, none visible to the
caller:
- partitions: `(prefix, partition_id, entry_id) -> code`; leaves hold entry codes,
  interior partitions hold child centroids; 64 to 256 codes each, a few pages;
- entries: `(prefix, entry_id) -> full vector and value`;
- exact lookup: `(prefix, hash of the vector's bits) -> entry_id`.

Partition state (`centroid, radius, level, count`) is a row per partition; the root is
implicit, so a small prefix pays for no state rows. Everything of one prefix is a
contiguous range in each tree, so the caller's cascade is three range erases.

Operations:
- **Insert:** descend to the nearest leaf, compute the code against its centroid, put
  three rows. The only read dependency is the leaf's state row. If a split changed that
  leaf first, the engine re-derives the placement at commit; the caller's transaction is
  not aborted for it.
- **Split:** balanced 2-means on an overfull partition, two partitions written, a
  centroid added to the parent (which may split in turn), then boundary vectors that now
  sit closer to a neighbouring centroid are moved (SPFresh's reassignment). The split
  holds the partition's vectors in RAM (about 384 KiB for 256 entries at 384 dimensions),
  which decision 11's floor affords; a streaming 2-means that re-reads them is not built.
- **Merge:** an underfull partition's entries go to siblings and it is removed.
- **Search:** best-first from the root with a bounded frontier; scan a partition's codes,
  keep candidates by estimated distance, rerank the best against full vectors. "Centroid
  distance minus radius" is a true lower bound, which is what makes unlimited effort
  exact.

Quantization: 48 bytes for a 384-dimension vector, about 50 codes in a 4 KiB page, with
an error bound that says which candidates need a rerank read. The hot kernel is
AND-plus-popcount over bit planes (integer, so identical on every target). The rotation
RaBitQ needs is a seeded Hadamard-based one (no stored matrix; a dense one is about
590 KiB at 384 dimensions); the seed comes from entropy and has no default.

HAL reductions (generic, decision 7): float dot product and squared L2; `i8`/`u8` dot
product and squared L2 widening to `i32`; popcount of XOR; popcount of AND.

Memory, estimated and not measured: a query at 384 dimensions holds about 13 KiB (the
rotated query, its bit planes, a 64-slot frontier, a 128-slot candidate heap, two pinned
pages) plus the tree's working pages. The data need not fit in RAM (decision 8): cache
buys speed, and at decision 11's floor the trees' interior pages stay cached for
collections of millions of vectors, so a lookup is about one read.

## Items (proposed; none accepted)

- [ ] Decision record: the store's model (decisions 1 to 8 and the accepted proposals),
      and its relation to decision 0051's durability contract.
- [ ] The byte-comparable key encoding, with its fuzz target.
- [ ] The storage layer: superblocks, segments, the extent allocator with checksums, the
      page cache with pins, on the block contract.
- [ ] The copy-on-write B+tree: get, put, erase, range erase, forward and reverse
      cursors, bulk load.
- [ ] The redo log, the delta, checkpoint and recovery.
- [ ] Transactions: write sets with spill, read sets with coarsening, validation, group
      commit, early dooming, the snapshot bound.
- [ ] The threading policy, with the single-threaded build first and whole. Then
      `multi_threaded`: the shared page cache, the lock-free-read delta, cross-core
      snapshot registration and expiry, read-only snapshots on any core; run under TSan
      and in a multicore simulated twin, with a footprint gate showing the
      single-threaded build has no atomics or locks from it.
- [ ] The ordered-collection view.
- [ ] The file view: directories, files, sparse I/O, attributes, open by ID.
- [ ] The generic reductions: the portable reference and contract suite, then the `hal/`
      implementations (NEON for decision 11's floor, AVX2) where a benchmark shows a
      meaningful gain.
- [ ] The embedding view: the partition tree, RaBitQ codes and the rotation, insert,
      search, split, merge, reassignment, exact erase.
- [ ] Crash testing on `block::memory_device`: a power cut after every persistence
      event of short operation sequences; each image remounts to exactly one committed
      prefix, with no extent owned twice and none referenced that is free.
- [ ] A simulated twin and the three-implementation contract for whatever I/O
      abstraction this adds.
- [ ] Recall and cost measurements against exact search: recall at fixed effort, recall
      after churn (many splits), page reads per query, on SIFT- and text-embedding-shaped
      data.
- [ ] Benchmarks against SQLite and LMDB on Linux with equal durability, and against
      `exfat` for file I/O; write amplification reported at the engine and at the device.
- [ ] The store in the `rpi-zero-2w` composition on QEMU, on its SD card. (On the board
      itself it is phase 15's.)

## Open questions

1. Whether a Hadamard-based rotation keeps RaBitQ's error bound. Implementations use
   one; the paper proves the bound for a dense random rotation. To be tested. (At
   decision 11's floor a dense matrix, about 590 KiB at 384 dimensions, is affordable if
   the test fails.)
2. Collections under 128 dimensions: one-bit codes lose accuracy and may need more bits
   per dimension.
3. How much boundary reassignment keeps recall from eroding under churn.
4. Error reporting once phase 13j lands: `conflict` and `snapshot_expired` are expected
   outcomes and stay values; which failures become exceptions follows 13j's taxonomy.
5. Cosine collections: whether the stored key is the caller's vector or its normalized
   form (it decides what "matches exactly by its bits" means there).
6. How a reader core reaches the device on a cache miss. The block contract does not say
   whether a device may be called from a core other than its own. Either each miss is a
   message to the device's core, or the contract gains a statement (and multi-queue
   devices a per-core path). Needs a look at decision 0051 and the multicore executor.
7. Inside the shared cache, where locking ends and atomics begin (decision 13 allows
   either): the draft has a short lock per bucket with atomic pins. Whether lookups go
   lock-free is a measurement on the four-core floor, after the locked version exists.
8. Read-write transactions on other cores in the multi-threaded build. Their bodies
   could run anywhere (write and read sets are private), with only the commit step on
   the engine core; early dooming would then reach across cores. Not designed; decision
   12 asks only for read-only searches.

Closed: the RAM floor (decision 11), the component split (decision 10), the order
(decision 9, proposal 9), the relation to raw flash (proposal 3), the other cores
(decision 12).

## References

- C-SPANN: <https://www.cockroachlabs.com/blog/cspann-real-time-indexing-billions-vectors/>,
  <https://www.cockroachlabs.com/blog/distributed-vector-indexing-cockroachdb/>,
  <https://docs.cockroachlabs.com/docs/stable/vector-indexes.md>
- SPFresh (SOSP 2023): <https://arxiv.org/html/2410.14452v1>
- RaBitQ (SIGMOD 2024): <https://arxiv.org/html/2405.12497v1>; a Hadamard rotator:
  <https://docs.rs/crate/ruvector-rabitq/2.2.0/source/src/rotation.rs>
- The optimistic model follows FoundationDB (conflict ranges, snapshot reads that opt
  out, a transaction age limit) and SQLite's `BEGIN CONCURRENT`; cited from memory, to be
  checked for the decision record.

## Log

- 2026-12-13: drafted from the discussion with the owner. No code.
- 2026-12-13: the owner set the order (before hardware bring-up), one component, and the
  Pi Zero 2 W as the smallest RAM target. The microcontroller tuning left the design:
  megabyte arenas, an in-RAM split, block devices only.
- 2026-12-13: the owner: read-only searches are multicore. Added "Multicore reads":
  writers stay on one core, read-only snapshots run on any.
- 2026-12-13: the owner: threading is a configuration, and the cache is single-threaded
  or shared with fine-grained locking or atomics. "Multicore reads" became "Threading";
  the per-core page caches were replaced by one shared cache.
