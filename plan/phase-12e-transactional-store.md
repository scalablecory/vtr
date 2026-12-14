# Phase 12e: a transactional store (files, ordered collections, embeddings)

One device-local database, in the role SQLite plays, over a `block_device`: a
transactional filesystem, ordered key-value collections and embedding (vector)
collections, all inside one optimistic transaction. The owner's example is the bar: read
a file, create a new file from it, add an object for it, add its embeddings, and mark
the source file as processed, in one transaction that commits or does not.

`vtr::txstore` (a new libraries/storage/txstore/), with the generic reductions it needs in
`vtr::reduce` (a new libraries/core/reduce/, accelerated in `hal/`). Added on 2026-12-13 from
a discussion with the owner. The owner's terms: performance and flexibility are the
goals, the design choices are Claude's, and it is done before hardware bring-up (phase
15). It does not gate M5; it runs after phase 13j, so it is written exception-first, and
on phase 12's block and SD work. No code exists yet; the first item is the decision
record.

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
9. **Order:** it is executed before hardware bring-up (phase 15); where else it falls is
   Claude's.
10. **The store is one component.** The views are parts of it, not libraries of their
    own.
11. **The smallest RAM target is the Raspberry Pi Zero 2 W** (512 MB, four Cortex-A53
    cores, storage on an SD card; the `rpi-zero-2w` composition). Nothing is tuned for
    less.
12. **Read-only searches are multicore.**
13. **Threading is a configuration:** the store is built single-threaded or
    multi-threaded. The page cache follows it: single-threaded with no synchronization,
    or shared, using fine-grained locking or atomics.
14. **The remaining design decisions are Claude's**, toward performance and flexibility.

## Decisions (Claude, under the owner's delegation, 2026-12-13)

Scope and model:

1. **Isolation is serializable by default.** A read set that outgrows its arena coarsens
   to whole collections (more conflicts, never a wrong commit). `nearest` and `within`
   are not validated: any nearby insert would conflict with them, and their results are
   approximate. A read-only snapshot is never validated.

   So `nearest` and `within` are not serializable, and the README says so.
   "Insert unless a near-duplicate exists" can write-skew under them
   (`research/txstore-12e.md` section 3). For that pattern, a per-call option records
   the leaf partitions the search scanned, as Silo records node sets, so that an insert
   into one of them conflicts. It is off by default.

   `run` bounds its retries (a configured count; `conflict` is returned at the bound),
   so contention cannot starve a caller forever. The default count is set by the
   starvation measurement in the research's risk 8 (item 14).
2. **A transaction reads its own writes**, `nearest` included (its private entries are
   scanned exactly and merged).
3. **Durability is per commit.** `commit()` returns when the commit is durable.
   `commit(relaxed)` returns once the commit is validated and in the log buffer; a power
   cut may lose it, never tear it or reorder it.
4. **One block device per database.** The store runs on `block_device` only (SD,
   virtio-blk, NVMe). Raw flash stays phase 12's item for the constrained targets,
   independent of this phase.
5. **Identifiers** (file, entry, partition) are 64-bit and never reused, so a dangling
   reference stays dangling.
6. **Files carry no engine-maintained timestamps**, and directories no modification
   state. Attributes are the caller's. This keeps two writers to one directory, or to
   different ranges of one file, from conflicting on a clock.
7. **Paths** are UTF-8 bytes separated by `/`, names up to 255 bytes, compared bytewise,
   not normalized.
8. **Collections are created and dropped explicitly**, inside a transaction. Opening one
   checks its declaration against the catalog (kind, key type, and for embeddings the
   dimension, element type, metric and code policy); a mismatch fails the open.
9. **Out of scope for this phase:** raw flash; several devices in one database; parallel
   committers; file copies that share extents; a dot-product metric (it is not a metric,
   so the tree's exact bound does not hold); `f16` elements; a query language.

Format:

10. **Keys of ordered collections are encoded to bytes whose bytewise order is the
    type's order**, so one compiled tree serves every key type. Doubles: NaN has a fixed
    position and `-0.0` sorts before `+0.0`. Strings sort bytewise, no collation. An
    encoded key is at most a quarter of a page.
11. **Pages are 4 KiB by default** (a configured power of two, at least the device's
    block size). A value over a quarter of a page goes to overflow extents. The format is
    little-endian, with a version and required and optional feature bits in the
    superblock; mount refuses a required feature it does not know.
12. **Everything stored is checksummed** with CRC-32C: pages, log records, superblocks,
    and by default data extents (a policy turns the last off).
13. **Values are bytes to the engine.** A codec trait turns a caller's type into them;
    the default covers trivially copyable types.

Embeddings:

14. **The index is a per-prefix k-means tree with quantized codes and an exact rerank**
    ("The embedding index" below).
15. **Metrics are L2 and cosine; elements are `f32` and `i8`.** A non-finite vector is
    refused, and a zero vector under cosine. 1 − cos is not a metric, so the index
    computes cosine as the chord distance between normalized vectors. Only there is
    "centroid distance minus radius" a true lower bound. The exactness test runs under
    both metrics.
16. **The stored key is the caller's vector, exactly as given**, with its norm kept
    beside it for cosine. A vector key matches by its bits.
17. **Two code policies:** one bit per dimension (RaBitQ), the default from 128
    dimensions up; one `i8` per dimension below that, where one-bit codes lose accuracy.
    The collection's declaration can override the default. Extended RaBitQ at 4 to 7
    bits per dimension is the candidate to replace the `i8` policy. It keeps an error
    bound, which the rerank and the exactness test rely on, and `i8` has none. Its
    paper tested nothing below 300 dimensions, so the choice is settled by measurement
    (item 11).
18. **RaBitQ's rotation is a seeded Hadamard-based one** (random signs and a fast
    Walsh-Hadamard transform, three rounds), and it must be orthogonal, as RaBitQ's
    bound requires. The Hadamard transform needs a power-of-two length, so a dimension
    that is not one (384) is padded to the next (512), and all 512 outputs are kept: a
    384-dimension code is 64 bytes, not 48. Padding and then truncating the output back
    to 384, as one published implementation does, is a projection rather than a
    rotation, and it voids the bound (`research/txstore-12e.md` section 5).

    The rotation is accepted if its distance-estimate error on the test sets is within
    a tenth of a dense random rotation's. Otherwise the dense matrix (about 590 KiB at
    384 dimensions) takes its place behind the same interface.
19. **Partitions hold at most 128 entries and merge below 32** by default (configured).
20. **After a split, reassignment looks both ways** among the eight nearest sibling
    partitions: members of the split partition that are closer to a sibling's centroid,
    and siblings' members that are closer to a new centroid. The scope is widened if an
    index built by churn falls more than 0.02 in recall below a bulk-loaded one at equal
    effort.
21. **A `nearest` cursor yields non-decreasing distances.** A closer entry found after a
    farther one was yielded is skipped and counts as lost recall.
22. **The exact-lookup hash is SipHash-2-4** (`random`), keyed from entropy at format
    time. That key and the rotation seed are format options with no default, kept in the
    superblock.

Kernels:

23. **The reductions are a component of their own, `reduce`,** because decision 7 makes
    them generic: the concept, a scalar reference and a contract suite in
    libraries/core/reduce/, accelerated implementations in `hal/` (NEON for the floor,
    AVX2 for development machines), chosen statically by the composition root.
24. **Float reductions fix their summation order** (striped lanes, a fixed final
    reduction, no FMA) and every implementation matches the scalar reference bit for
    bit, so a database image gives the same results on every target.

Threading and memory:

25. **Everything that changes shared state runs on one core, the engine core:** commit
    validation, the log, checkpoint and maintenance. In the multi-threaded build,
    read-only snapshots and the bodies of read-write transactions run on any core;
    commit is a message to the engine core.
26. **The device is driven from the engine core only.** A cache miss on another core is
    a request to it. The block contract has no cross-core or per-core-queue path today
    (decision 0051); adding one is not this phase's, and the cost is recorded as a known
    limit for NVMe.
27. **The shared page cache** has atomic pin counts and reference bits, a short lock per
    hash bucket for insert and evict, and CLOCK eviction. Whether lookups go lock-free is
    decided by a measurement on four cores.
28. **Memory is fixed arenas sized by configuration,** with defaults for the floor: a
    64 MiB page cache, an 8 MiB delta, a 256 KiB write set before it spills and a 64 KiB
    read set before it coarsens, per transaction. Benchmarks tune the defaults. The
    arenas stay, even though 13i makes a heap available on no-OS: they bound the store's
    memory on the Pi Zero 2 W floor and keep the hot path free of allocator calls. Page
    and node buffers come from the page cache and the arenas, never from a coroutine
    frame (the owner's frame rule, `plan/rules.md`). Each coroutine's frame has a budget
    test, as http's does.
29. **A snapshot is bounded by what it pins.** When pinned log space, frozen deltas or
    deferred frees pass their configured limit, the oldest transaction is expired.

Errors:

30. **Errors follow phase 13j's taxonomy.** These stay values, because the caller is
    expected to act on them: `conflict` (run the transaction again), `snapshot_expired`
    (likewise), `no_space`, `too_large`, and "not found" as an empty optional. A device
    failure and a corrupt structure are failures and throw. If work starts before 13j
    lands, those two are `error` values and move with 13j's migration.
31. **A failed flush is fatal to the mount.** Decision 0051 does not say what a device's
    cache holds after a failed flush, and a retried flush can falsely succeed
    (`research/txstore-12e.md`, the ATC '20 study). So a failed log flush fails every
    commit in its group, and the store refuses further commits until it is remounted,
    when recovery reads what actually landed. A test injects the failure at each flush.

## API

It follows `exfat` and `io`: `vtr::lease` for I/O buffers, a class templated on the
device. Names may still change in the decision record.

The signatures below are written in today's `task<result<T>>` style. Item 1's decision
record restates them in phase 13j's conventions (`research/exceptions-api-conventions.md`):
- the plain names throw a device failure and a corrupt structure;
- decision 30's outcomes stay values: `conflict`, `snapshot_expired`, `no_space`,
  `too_large`, and an empty optional for "not found";
- `try_` keeps its non-blocking meaning.

Where 13j's E1 has not landed when item 1 starts, item 1 waits for it rather than
writing the API twice.

```cpp
// Collections are constants: name, key and value types, and for embeddings the metric.
inline constexpr ordered<guid, object_record> objects{"objects"};
inline constexpr embedding<prefix<file_id>, vec<float, 384>, chunk_ref, cosine>
    chunks{"chunks"};

template <io::block_device Device, class Config>   // Config: threading, arenas, policies
class database {
  static task<result<void>> format(Device&, format_options);  // keys from entropy
  task<result<void>>        mount();
  task<result<void>>        unmount();
  task<result<transaction>> begin();      // read-write, optimistic; any core
  task<result<snapshot>>    read_only();  // never validated, never conflicts; any core
  task<result<void>>        run(F, Args...);  // a named coroutine, retried on conflict
  task<check_report>        check();      // walks everything; what the crash tests use
};

class transaction {
  file_view files();
  auto operator[](const ordered<K, V>&);            // ordered view
  auto operator[](const embedding<P, Vec, V, M>&);  // embedding view
  task<result<void>> create(const Collection&);
  task<result<void>> drop(const Collection&);
  task<result<void>> commit(durability = durable);  // error::conflict: run it again
};                                        // destroyed without commit: aborted
```

`snapshot` has the same views without the mutating operations.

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
static float              distance(const Vec&, const Vec&);       // the metric itself
// near_cursor: next() -> bool, distance(), key(), value()
```

File view: `open` by path or by ID, `create`, `read`/`write`/`append` taking a lease,
`truncate`, `remove`, `rename`, `mkdir`, a directory cursor, `stat`, and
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

Contract points the README must state:
- An operation on a doomed transaction returns `conflict` at once. A cursor's `key()`
  and `value()` are valid until its next call.
- A `nearest` cursor is open-ended: it keeps producing while pulled, up to the query's
  effort bound (the number of leaf partitions scanned). Unlimited effort is exact.
- A collection declared with a prefix expects queries to bind it; an unbound prefix costs
  in proportion to the number of distinct prefixes. Global search is a collection keyed
  by the vector alone, with the filter in the value.
- A value filter that rejects almost everything is slow (each rejected candidate costs an
  entry read); a filter that selective belongs in the prefix.
- Two workers that take the same file both do the work and one loses. Where that is
  likely the caller claims the file in a short transaction first; the engine has no
  locks to offer.

## The storage engine

**On storage:** two superblocks, a circular redo log, and segments holding tree pages and
data extents. Each collection is one copy-on-write B+tree, found through a catalog tree.
The file store's inodes, directory entries, extent maps and attributes are such trees.

**In RAM:** the page cache, each transaction's write set and read set, and the delta: an
ordered map of committed writes not yet folded into the trees.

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
   - wait for a flush shared with whoever else is committing (group commit);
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
  carry the owner's decision 2.)
- The delta's size is the scaling knob: a larger one means fewer checkpoints and less
  write amplification.

What conflicts, by store:

| Store | Conflict |
|---|---|
| Ordered | keys and ranges read against keys written |
| File content | byte ranges: extent-map rows are keyed `(file, offset)` |
| Directories | entries are keyed `(directory, name)`: two creates in one directory do not conflict unless a transaction listed it |
| Embeddings | inserts never conflict; searches are not validated; an erase conflicts on its entry |

Supporting rules:
- **No hot rows:** identifiers and extents are allocated outside validation (an in-memory
  reservation made durable by the commit record).
- **Maintenance is ordinary budgeted transactions** (checkpoint, splits, merges,
  defragmentation); none excludes writers, and one that loses a conflict retries.
- **A failure is not a spin:** `run` suspends before it retries a conflict, and a full
  arena or device suspends its caller or returns, never loops.

## Threading

The store takes a threading policy, `single_threaded` or `multi_threaded`, and every
synchronized part is chosen by it:

| Part | `single_threaded` | `multi_threaded` |
|---|---|---|
| Page cache | plain counters, no locks | one cache shared by all cores (Claude's decision 27) |
| Delta, read sets | plain pointer stores | single writer, lock-free readers |
| Begin, commit, end, expiry | direct calls | a message to the engine core (`sync::mpsc_ring`, a reply and a doorbell) |
| Device I/O | direct | a request to the engine core |
| Transactions and snapshots | on the engine core | on any core |

In the multi-threaded build a transaction or snapshot on any core sees every commit up
to the moment it began, and touches the engine core only to begin, to commit and to end.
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
  LevelDB's memtable is this structure. A transaction's read set is the same structure,
  written by its own core, so the engine core can scan it to doom the transaction early;
  an entry it misses is caught at commit.
- **Write sets are private** until commit hands them to the engine core.
- **Expiry needs an acknowledgement.** The engine marks a remote transaction expired;
  its core sees that at its next operation and acknowledges, and only then is a frozen
  delta's arena reset. Tree pages can be freed at once, since a stale read fails its
  generation check and returns `snapshot_expired`.

Two limits:
- **The device decides how far cold reads scale.** An SD card runs one command at a
  time, so on the floor parallel searches gain on cached pages and on the arithmetic
  (code scans, the rerank), not on cache misses.
- **The single-threaded build carries none of this:** the atomics, the bucket locks and
  the messages exist only under `multi_threaded`, and a footprint gate proves it.

## The embedding index

A per-prefix hierarchical k-means tree that grows by splitting (a B-tree for vectors),
with quantized codes in the partitions and an exact rerank. The closest precedent is
CockroachDB's C-SPANN (SPANN's tree, SPFresh's incremental updates, RaBitQ's codes,
prefix columns, on a transactional key-value store).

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
  interior partitions hold child centroids;
- entries: `(prefix, entry_id) -> full vector, norm and value`;
- exact lookup: `(prefix, hash of the vector's bits) -> entry_id`.

Partition state (`centroid, radius, level, count`) is a row per partition; the root is
implicit, so a small prefix pays for no state rows. Everything of one prefix is a
contiguous range in each tree, so the caller's cascade is three range erases.

Operations:
- **Insert:** descend to the nearest leaf, compute the code against its centroid, put
  three rows. The only read dependency is the leaf's state row. If a split changed that
  leaf first, the engine re-derives the placement at commit; the caller's transaction is
  not aborted for it.
- **Split:** balanced 2-means on an overfull partition, held in RAM; two partitions
  written, a centroid added to the parent (which may split in turn), then the
  reassignment of Claude's decision 20.
- **Merge:** an underfull partition's entries go to siblings and it is removed.
- **Search:** best-first from the root with a bounded frontier; scan a partition's codes,
  keep candidates by estimated distance, rerank the best against full vectors. "Centroid
  distance minus radius" is a true lower bound, which is what makes unlimited effort
  exact.

One-bit codes: 48 bytes for a 384-dimension vector, about 50 in a 4 KiB page, with an
error bound that says which candidates need a rerank read. Their hot kernel is
AND-plus-popcount over bit planes (integer, so identical on every target).

The reductions `reduce` provides: `f32` dot product and squared L2; `i8`/`u8` dot product
and squared L2 widening to `i32`; popcount of XOR and of AND; CRC-32C.

Costs, estimated and not measured: a query at 384 dimensions holds about 13 KiB of
working state. A million vectors under one prefix cost roughly 100 to 150 page reads per
query, half of them rerank reads, when the trees' interior pages are cached, which the
floor's cache affords.

## Items

In order. The `reduce` track (items 2 and 13) is independent of the engine track and can
run beside it. The single-threaded build is finished whole (items 3 to 11) before the
multi-threaded one starts. Every test stays under a minute; long runs are measurement
jobs (the `measure` skill), not ctest.

- [ ] 1. Decision record (the next free number; `- Governs:` the new directories): the
      model, both decision lists above, the on-disk format, and the relation to decision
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
      above, `Untrusted input:`, the numbers), a standalone example that runs the
      owner's example, the pay-for-use tests (an image using only files links no
      embedding code; `sizeof` of the hot types), `check.py gate` for both components,
      and the adversarial review with its findings fixed or carried.

Exit criteria: the owner's example runs as one transaction on Linux, in the simulated
twin and in the `rpi-zero-2w` image on QEMU; the crash tests, the serializability test
and the recall tests pass; the single-threaded and multi-threaded builds both pass, the
latter under TSan; the benchmarks have their first numbers; both components pass their
gates and the adversarial review is clean or its findings are carried.

## Settled by measurement

Each has a default now and a number that changes it:

- The rotation: Hadamard unless its estimate error exceeds a dense rotation's by more
  than a tenth (item 11).
- Reassignment scope: eight siblings unless churn costs more than 0.02 recall (item 11).
- Cache lookups: locked buckets unless four-core scaling of cached searches shows the
  locks (item 14).
- The arena defaults of Claude's decision 28 (item 14).
- The search's default effort (16 now), against the recall target on the test sets. The
  index has no boundary duplication (unlike SPANN), and CockroachDB's C-SPANN searches
  32 partitions per level by default (item 11).
- The code below 128 dimensions: extended RaBitQ at 4 to 7 bits, or `i8` (decision 17,
  item 11).
- `run`'s retry bound, from the starvation measurement (decision 1, item 14).
- Which accelerated reductions stay (item 13).

## Known limits

- Cold reads do not scale across cores on a single-queue device, and on NVMe every miss
  from another core pays a hop to the engine core (Claude's decision 26).
- Commit throughput is one core's.
- An unbound prefix costs in proportion to the number of prefixes.
- A long transaction can be expired (Claude's decision 29).

## References

- C-SPANN: <https://www.cockroachlabs.com/blog/cspann-real-time-indexing-billions-vectors/>,
  <https://www.cockroachlabs.com/blog/distributed-vector-indexing-cockroachdb/>,
  <https://docs.cockroachlabs.com/docs/stable/vector-indexes.md>
- SPFresh (SOSP 2023): <https://arxiv.org/html/2410.14452v1>
- RaBitQ (SIGMOD 2024): <https://arxiv.org/html/2405.12497v1>; a Hadamard rotator:
  <https://docs.rs/crate/ruvector-rabitq/2.2.0/source/src/rotation.rs>

## Log

- 2026-12-13: drafted from the discussion with the owner. No code.
- 2026-12-13: the owner set the order (before hardware bring-up), one component, and the
  Pi Zero 2 W as the smallest RAM target. The microcontroller tuning left the design:
  megabyte arenas, an in-RAM split, block devices only.
- 2026-12-13: the owner: read-only searches are multicore; threading is a configuration,
  with a shared page cache when multi-threaded.
- 2026-12-13: the owner delegated the remaining design decisions. The open questions
  were decided (Claude's decisions 1 to 30) and the file was rewritten as a phase ready
  to start: ordered items, exit criteria, what measurement settles, known limits.
