# Phase 12e's groundwork: test evidence, the embedding index, optimistic validation, risks

This is groundwork for [phase 12e](../plan/phase-12e-transactional-store.md), the
transactional store. It covers four things:

- item 15's survey of what other stores' test suites check, mapped to items 10 and 14;
- the published results behind the embedding index of item 11 and the "Settled by
  measurement" section;
- prior art and pitfalls of optimistic validation with read-set coarsening (Claude's
  decision 1);
- the risks in the decided design, ranked by what a test or measurement should settle
  first.

The phase's decisions are taken as settled. Section 5 lists the places where evidence
here bears on one of them.

- **Observed:** 2026-12-13, at main `71ceaaeb`. Sources and their versions:
  - "How SQLite Is Tested", <https://www.sqlite.org/testing.html> (last updated
    2026-04-21; its counts are as of 3.42.0);
  - "Atomic Commit In SQLite", <https://www.sqlite.org/atomiccommit.html>;
  - SQLite's `src/test6.c` from the GitHub mirror's master;
  - SQLite's `doc/begin_concurrent.md` on the begin-concurrent branch;
  - littlefs master: `README.md`, `DESIGN.md`, `bd/lfs_emubd.h`, `runners/test_runner.c`,
    littlefs's tests/test_exhaustion.toml (commit not recorded);
  - LMDB `mdb.master`: its libraries/liblmdb/Makefile and `mtest.c`;
  - ann-benchmarks `main`: `README.md`, `ann_benchmarks/plotting/metrics.py`, `LICENSE`;
  - big-ann-benchmarks' NeurIPS'21 and NeurIPS'23 pages;
  - CockroachDB's vector-index documentation (v26.4) and its two C-SPANN blog posts;
  - FoundationDB's developer guide;
  - Hermitage (`ept/hermitage`, master);
  - RaBitQ-Library's README;
  - the `ruvector-rabitq` 2.2.0 `rotation.rs`, the Hadamard rotator the phase file cites;
  - the papers listed under Sources, at their published versions.
- **Sources** (primary, with what is cited):
  - SQLite testing.html: §2.1–2.4 (harnesses), §3.1–3.4 (anomaly testing), §4.1–4.3
    (fuzzing, malformed files, boundaries), §6 (leak detection), §7.2, §7.6
    (`ALWAYS`/`NEVER`, mutation testing), §8.5 (journal-test VFS).
  - SQLite atomiccommit.html: §2 (hardware assumptions), §9.2 and §9.4 (incomplete flushes,
    garbage).
  - SQLite `src/test6.c`: the header comment (crash VFS, `IOCAP_ATOMIC`, `SAFEAPPEND`,
    `SEQUENTIAL`).
  - littlefs: `README.md` ("Testing"); `DESIGN.md` (metadata pairs, wear leveling, bad
    blocks); `bd/lfs_emubd.h` (`lfs_emubd_config`, `LFS_EMUBD_POWERLOSS_NOOP`/`_OOO`, the
    five `LFS_EMUBD_BADBLOCK_*`); `runners/test_runner.c` (`builtin_powerlosses`: `none`,
    `linear`, `log`, `exhaustive`; default `-Pnone,linear`); littlefs's tests/test_exhaustion.toml
    (wear-leveling and distribution asserts).
  - LMDB: the Makefile's `test:` target, and `mtest.c`.
  - The crash-consistency papers:
    - Pillai et al., "All File Systems Are Not Created Equal" (ALICE), OSDI '14: §4.2.1,
      §4.3, §4.4.2, Table 3.
    - Mohan et al., "Finding Crash-Consistency Bugs with Bounded Black-Box Crash Testing"
      (CrashMonkey, Ace), OSDI '18: the abstract and the study of 26 bugs.
    - Zheng et al., "Torturing Databases for Fun and Profit", OSDI '14: the abstract.
    - Zheng et al., "Understanding the Robustness of SSDs under Power Fault", FAST '13: the
      abstract.
    - Rebello et al., "Can Applications Recover from fsync Failures?", ATC '20: the abstract.
  - The vector-search papers:
    - Gao and Long, "RaBitQ", SIGMOD 2024, arXiv 2405.12497: §3.1.2–3.3.2, Theorem 3.2,
      Table 3.
    - Gao et al., "Practical and Asymptotically Optimal Quantization of High-Dimensional
      Vectors…" (extended RaBitQ), arXiv 2409.09913: §1, §5.2.2, §5.2.4.
    - Chen et al., "SPANN", NeurIPS 2021, arXiv 2111.08566: the abstract.
    - Xu et al., "SPFresh", SOSP '23, arXiv 2410.14452: the abstract.
    - Subramanya et al., "DiskANN", NeurIPS 2019: the abstract.
  - The concurrency-control papers:
    - Tu et al., "Speedy Transactions in Multicore In-Memory Databases" (Silo), SOSP '13:
      §4.6.
    - Yu et al., "Staring into the Abyss", PVLDB 8(3) 2014: §5.2 (the write-intensive
      workload, Figs. 9–11).
    - Kingsbury and Alvaro, "Elle", arXiv 2003.10554: the abstract.
- **Reproduced:** no. Nothing was built or measured. The numbers taken from sources are
  quoted as the sources state them. Numbers marked *estimate* are this document's own
  arithmetic. The claims not checked first-hand are collected as leads in section 6;
  until checked, they may not justify a decision.

Licenses, for what may be fetched or used as a development tool (the projects' code is
never copied):

| Project | License | Source of the license statement |
|---|---|---|
| SQLite core and TCL tests | public domain | testing.html §2.1 |
| SQLite TH3, dbsqlfuzz | proprietary (not available) | testing.html §2.2, §2.4 |
| littlefs | BSD-3-Clause | `README.md`, `lfs_emubd.h` header |
| LMDB | OpenLDAP Public License | `mtest.c` header |
| ann-benchmarks | MIT | `LICENSE` |
| RaBitQ-Library | Apache-2.0 | its README |
| Hermitage | CC BY 4.0 | the repository's footer |
| BIGANN (SIFT) data | CC0 | big-ann NeurIPS'21 page |
| Yandex DEEP, Text-to-Image | CC BY 4.0 | big-ann NeurIPS'21 page |
| YFCC-10M + CLIP (filtered track) | CC BY 4.0 | big-ann NeurIPS'23 page |
| MS Turing, SPACEV | O-UDA | big-ann NeurIPS'21, '23 pages |
| MS MARCO / SPLADE | non-commercial | big-ann NeurIPS'23 page |

## 1. The survey (item 15): what the suites check, and what 12e takes

### 1.1 SQLite

SQLite runs four harnesses (testing.html §2). The TCL suite has 51,445 distinct cases and
is public domain. TH3 has 50,362 cases, reaches 100% branch and MC/DC coverage, and is
proprietary. SQL Logic Test runs 7.2 million queries, compared against other engines.
dbsqlfuzz is a libFuzzer-based fuzzer that mutates the SQL and the database file
together, and is proprietary. The techniques that apply to a store with no SQL:

- **Crash simulation, two forms (§3.3).**
  - TCL form: a child process crashes during a write. A crash VFS reorders and corrupts
    the unsynced writes. Each unsynced write is written whole, dropped, or has garbage
    written to every sector it overlaps (`test6.c`). Device flags narrow the model:
    `IOCAP_ATOMIC` never corrupts, and `SAFEAPPEND` and `SEQUENTIAL` discard everything
    after a random point.
  - TH3 form, for targets that cannot spawn a process: an in-memory VFS snapshots the
    files after N I/O operations. The loop reverts to the snapshot, applies random
    power-loss damage, reopens, and checks the result. Each snapshot is damaged several
    ways. The parent checks that each change either completed fully or was fully
    rolled back, then runs `PRAGMA integrity_check`.
- **I/O error injection (§3.2).** A VFS fails the Nth I/O. Each run is done twice: failing
  once, and failing on every I/O after the first failure. After the simulator is
  disabled, `integrity_check` must pass.
- **Out-of-memory injection (§3.1).** Fail the Nth allocation, for N = 1, 2, …, until the
  operation completes, once and persistently.
- **Compound failures (§3.4).** An I/O or OOM error during crash recovery.
- **Malformed files (§4.2).** Corrupt bytes must give `SQLITE_CORRUPT`, never an overflow
  or a null dereference.
- **Boundary values (§4.3).** Each documented limit is tested at the limit, and an error
  is checked just past it. `testcase()` marks both sides of each boundary.
- **Journal-order checker (§8.5).** A VFS asserts that nothing reaches the database file
  before the journal is written and synced.
- **`ALWAYS`/`NEVER` (§7.2).** Defensive conditions assert in debug builds and are
  constant in coverage builds, so the coverage numbers are honest.
- **Mutation testing of branches (§7.6).** Each branch in the generated assembly becomes
  an unconditional jump or a no-op; the tests must fail. Comments exclude the branches
  that only affect speed.
- **Leak detection on every run (§6).**
- **Regression rule (§5).** A bug is fixed only once a test reproduces it.
- **Optimizations off (§9).** The suite reruns with the optimizations off; the outputs
  must match.

SQLite's stated device assumptions (atomiccommit.html §2) are weaker than ours in one
place: a sector write is "linear", not atomic. They are equal in another: a flush is
trusted, with the caveat that it is "broken on some … systems" and cannot be detected
(§9.2). Decision 0051's durability rule (§5 there) is already the weaker model: blocks
torn at any byte, writes lost or reordered. `block::memory_device` implements that model,
with the keep/lose/tear/reorder choices of `power_faults`, and `fail_next`, `fail_reads`,
`fail_writes` and `flip_bit`. The device needs no new fault class for these techniques.
What it lacks is an explicit outcome (section 1.4).

### 1.2 LMDB

LMDB's own suite is small. `make test` runs `mtest` and `mdb_stat`. The `mtest*.c`
programs put random keys, scan with cursors and delete. They abort on an unexpected error
code but compare no results against a model. LMDB's crash safety rests on its design:
copy-on-write pages and two meta pages. Its known crash requirement was found from
outside. ALICE §4.2.1 says LMDB "requires that the final pointer update (106 bytes) in
the copy-on-write tree to be atomic". Table 3 lists one LMDB vulnerability, previously
known from its mailing list. LMDB's single writer is the design 12e rejects (the phase
file, "Why this shape"), so LMDB contributes:

- the shape of the superblock test: a superblock write torn below a block must fall back
  to the other superblock (decision 12's CRC);
- a differential and performance peer on Linux (item 14).

It contributes no suite to adopt.

### 1.3 littlefs

littlefs's tests are C cases in `tests/*.toml`, run on a PC against the emulated block
device `lfs_emubd` (README, "Testing").

- **Power loss.** `lfs_emubd` counts the write operations (program and erase) and calls a
  power-loss callback at `power_cycles`. The runner `longjmp`s out and reopens.
  `powerloss_behavior` is `NOOP` (the interrupted operation does nothing) or `OOO` (out of
  order). The runner's modes, in `builtin_powerlosses`:
  - `none`;
  - `linear`: cut at write 1, 2, 3, …;
  - `log`: cut at writes 1, 2, 4, 8, …;
  - `exhaustive`: recursive. Each crash state is copied (`lfs_emubd_copy`) and power is
    cut again in the continuation, to a configurable depth;
  - an explicit list of cycles.

  The default is `-Pnone,linear`.
- **Bad blocks.** Five behaviours: `PROGERROR`, `ERASEERROR`, `READERROR`, `PROGNOOP`,
  `ERASENOOP`. Bad blocks appear when `erase_cycles` is exceeded.
- **Wear.** `test_exhaustion.toml` writes until the device is exhausted. The wear-leveling
  case asserts that a fresh device lasts more than about twice as long as one with half
  its blocks pre-worn (`run_cycles[1]*110/100 > 2*run_cycles[0]`). The distribution case
  asserts a dispersion of per-block erase counts below 8.
- **Geometries.** `--geometry` covers `default`, `eeprom`, `emmc`, `nor` and `nand`.
- **Other suites, named but not read here:** `test_evil.toml` (by its name, corrupt
  metadata), `test_compat.toml`, `test_orphans.toml`, `test_relocations.toml`,
  `test_superblocks.toml`.

Bad blocks and wear leveling do not transfer: decision 4 puts the store on a
`block_device` whose FTL does its own wear leveling. What transfers is the power-loss
methodology (linear, log, and an exhaustive mode with repeated cuts) and a wear
measurement turned into a write-amplification and hot-spot measurement (item 14).

### 1.4 Published crash-consistency tools, and what they found

- **ALICE (OSDI '14).** ALICE records an application's system-call trace and builds the
  crash states that an abstract persistence model allows: syscalls split into smaller
  writes, reordered or dropped. On each state it runs the application's checker.
  Across eleven applications it found 60 vulnerabilities (Table 3): 10 in LevelDB 1.10,
  6 in LevelDB 1.15, 1 in LMDB, 1 in SQLite's rollback mode, and 0 in SQLite's WAL mode.
  Two of its findings fit 12e directly:
  - Append atomicity: "Applications have careful mechanisms to detect and repair failures
    in the actual data, but overlook the presence of garbage content in the log"
    (§4.4.2). Three applications required appended content to be the data written, and
    zero-filled garbage still broke them.
  - Developers dismissed the ordering vulnerabilities that current file systems do not
    expose (§4.3).

  12e writes its log on a raw device whose rule (0051 §5) allows exactly that garbage, so
  this is a test target and not only a lesson.
- **B3: CrashMonkey and Ace (OSDI '18).** In a study of 26 reported crash bugs, most
  reproduce with three or fewer operations on a new file system, and all of them follow
  a persistence point (fsync). Generating every workload within such a bound found 10 new
  bugs in mature Linux file systems, plus one in the verified FSCQ. This supports item
  10's "short operation sequences", if "short" is taken as every sequence of up to two or
  three operations from the whole vocabulary.
- **Torturing databases (OSDI '14).** Simulated power faults were injected under eight
  databases by record and replay. "All 8 databases exhibit erroneous behavior", including
  commercial OLTP servers.
- **SSDs under power fault (FAST '13).** 13 of 15 SSDs failed under power faults, with bit
  corruption, shorn writes, unserializable writes, metadata corruption and dead devices.
  The decided design's checksums (decision 12), and the generation and checksum in every
  page pointer, detect the damage that a device's lies about flush leave in the store's
  own structures. They cannot recover a commit that the device acknowledged and then lost.
  For the SD card this is a phase 15 measurement; on QEMU it can only be modelled.
- **fsync failures (ATC '20).** PostgreSQL, LMDB, LevelDB, SQLite and Redis were studied
  on ext4, XFS and Btrfs. Neither the file systems nor the applications handle a failed
  fsync correctly, which leads to data loss and corruption. The file systems mark the
  failed pages clean, so a retried fsync "succeeds". 12e has no file system under it,
  but decision 0051 does not say what a backend's cache holds after a failed `flush`. The
  store must not retry a failed flush and count it as durable (section 4, risk 4).

The tools enumerate states instead of sampling them; the state a seeded cut reaches is a
random one. `memory_device` chooses each unflushed write's fate from a seed. Exhaustive
enumeration needs a power cut with an explicit outcome per unflushed write (kept, lost,
torn at a given block). That is a small addition to `block`, a component outside 12e, and
is recorded as a proposal in section 5.

### 1.5 The map to items 10 and 14

Each technique, where it lands, and the harness here. "External evidence" names what
could serve under `plan/rules.md`, "External test evidence". Rule 2 there requires a
decision record for each external suite or peer used.

| Technique (source) | 12e item | Harness here | External evidence |
|---|---|---|---|
| Power cut after every write of a short sequence (littlefs `linear`, SQLite TH3, B3) | 10 | `memory_device::cut_power_after_writes(n)` for n = 1…N, several seeds per n (TH3's "several damages per snapshot"), then mount and `check()` | none to fetch; B3's bound (≤ 3 ops) is the published standard for "short" |
| Every op sequence up to length 2 (3 for the file view) over the whole vocabulary (B3/Ace) | 10 | a generated table of sequences; *estimate*: ~15 operations give 225 pairs, each with ~5–20 persistence points | B3's workload generator is the idea; nothing to fetch |
| Exhaustive crash states for small unflushed sets (ALICE, CrashMonkey) | 10 | needs the explicit-outcome power cut (section 5); every subset of ≤ 8 unflushed writes, and each torn at one block | none |
| Repeated cuts: cut, remount, continue, cut again (littlefs `exhaustive`, SQLite §3.4) | 10 | a cut during the first checkpoint after recovery, to depth 2 | none |
| Seeded cuts in long runs, at geometric points (littlefs `log`) | 10 | cut at writes 1, 2, 4, 8, … of a seeded long workload; a ctest bounded under a minute, longer sweeps as a `measure` job | none |
| Garbage and stale records in the log tail (ALICE §4.4.2) | 6, 10 | prefill the log area with valid records from an earlier lap and with random bytes, then cut with `tear` and `reorder` | none |
| Write-order checker (SQLite §8.5) | 6, 10 | a test wrapper over `memory_device` asserting the persistence order: data extents flushed before the commit record that references them; checkpoint pages before the superblock that publishes them; no freed page overwritten before the superblock that freed it is durable | none |
| I/O error at the Nth request, once and persistent (SQLite §3.2) | 6, 7, 10 | `fail_next(n)`, `fail_writes`, `fail_reads`; afterwards `check()` passes and the store is a committed prefix | none |
| A failed flush (ATC '20) | 6, 7 | `fail_next` on the group commit's flush; every commit in the group fails, later commits are refused until remount | none |
| Arena exhaustion at the Nth allocation, once and persistent (SQLite §3.1) | 7 | arenas of decision 28 with an injection hook: write set spill, read-set coarsening, delta full, every cache frame pinned | none |
| Corrupt image (SQLite §4.2, littlefs `test_evil`) | 3, 10 | item 3's mount fuzz, extended as dbsqlfuzz does: mutate the image *and* an operation script together; `flip_bit` | none (dbsqlfuzz is proprietary; its idea is free) |
| Format compatibility (littlefs `test_compat`) | 3 | images with unknown optional and required feature bits; a checked-in image per format version | none |
| Boundary values (SQLite §4.3) | 4, 5, 8 | keys at exactly a quarter page and one byte over; values at the overflow threshold; names of 255 and 256 bytes; partitions at 128 and 129 entries and at 32 and 31 | none |
| Differential model (SQLite SLT's idea, LMDB as a peer) | 5, 8 | seeded operations against an in-memory model (item 5); on Linux only, the same script against LMDB or SQLite as a second oracle for ordered results | LMDB (OpenLDAP license) or SQLite (public domain) as a peer, with a decision record |
| Isolation anomalies (Hermitage) | 7 | one named test per anomaly: G0, G1a, G1b, G1c, OTV, PMP, P4, G-single, G2-item, G2 | Hermitage's case list (CC BY 4.0; ideas only) |
| History checking (Elle) | 7 | the serializability test records list-append histories and checks the dependency graph is acyclic (section 3.3) | Elle is a Jepsen tool; using it would need a decision record. The idea alone suffices |
| Wear and hot spots (littlefs `test_exhaustion`) | 14 | per-LBA write counts from a test wrapper device; report engine and device write amplification and the hottest LBAs (superblocks, log head) | none |
| Recall against published ground truth (ann-benchmarks, big-ann) | 11, 14 | recall@10 at fixed effort with ann-benchmarks' tie rule (§2.4) | ann-benchmarks' HDF5 files with top-100 ground truth (MIT code; each dataset's own license) |
| Streaming churn (big-ann NeurIPS'23 streaming track) | 11, 14 | a runbook of inserts, deletes and searches in about a 4:4:1 ratio over generated data, then over SIFT1M | the runbook idea; MSTuring-30M (O-UDA) is too large for the floor |
| Filtered search (big-ann NeurIPS'23 filtered track) | 11, 14 | YFCC tags as the prefix (engine filter) and as the value (caller filter) | YFCC-10M + CLIP subset (CC BY 4.0) |
| Mutation testing (SQLite §7.6) | all | `tools/mutate.py` with `tests/mutations.json`, as `exfat` does | none |
| `ALWAYS`/`NEVER` defensive lines (SQLite §7.2) | all | record unreachable defensive lines as surviving mutants with the reason (`.claude/rules/tests.md`) | none |

SQL Logic Test and TH3 do not apply: SLT is relational (owner decision 3), and TH3 is
neither available nor SQL-free.

The `exfat` sweep is the model to follow (`libraries/storage/exfat/README.md`,
Verification, and `libraries/storage/exfat/tests/exfat_test.cpp`, "crash consistency").
It cuts power at every write of a workload, with lost, torn and reordered writes, and
checks the guarantees on remount. 12e's oracle is stronger: "exactly one committed
prefix". That needs the test to record, for every commit, whether it returned and with
which durability:

- every durable commit that returned is present;
- relaxed commits and in-flight commits may be absent, but only as a suffix.

## 2. The embedding index (item 11, "Settled by measurement")

### 2.1 The published designs behind the choice

- **IVF** (inverted file over k-means centroids; IVFADC in Jégou et al., TPAMI 2011, a
  lead). It needs training, and its centroid count is fixed at build. The phase file
  rejects it for that reason, and nothing here contradicts that.
- **DiskANN** (NeurIPS 2019, abstract). A billion points on one node with 64 GB of RAM
  and an SSD: over 5,000 QPS on 16 cores, under 3 ms mean latency, 95%+ 1-recall@1 on
  SIFT1B. The paper says comparable IVF methods in the same memory plateau around 50%
  1-recall@1. The compressed vectors are held in RAM. At the floor's 512 MB and with
  per-prefix indexes this is the cost the phase file names ("every vector's code in
  RAM"). The rejection stands.
- **SPANN** (NeurIPS 2021, abstract). Centroids in memory, posting lists on disk.
  Hierarchical *balanced* clustering evens out the list lengths. Posting lists are
  augmented with points from the closure of their clusters: boundary vectors are
  duplicated. Query-aware pruning skips lists. About 2× faster than DiskANN at 90%
  recall with the same memory, and 90% recall@1 and recall@10 in about 1 ms with 32 GB.
  12e takes the tree and the balanced split, but not the duplication. Decision 6 keeps
  one partition row per entry, so the recall that SPANN's duplication buys at boundaries
  must come from effort instead. That makes the default effort a measured number
  (section 5, finding 6).
- **SPFresh** (SOSP '23, abstract). In-place updates through LIRE: split a partition and
  reassign the nearby vectors at its boundaries. "1% of DRAM and under 10% of cores at
  peak" compared with the state of the art, and better latency and accuracy than global
  rebuilds. Claude's decision 20 (reassignment both ways among the eight nearest
  siblings) is LIRE's rule with a fixed scope. Its 0.02-recall acceptance is ours; the
  paper gives no threshold.
- **C-SPANN** (CockroachDB).
  - Partitions of dozens to hundreds of vectors, fanout about 100, three levels at 1M.
    Splits by balanced k-means, merges, and background fixups that move vectors to the
    nearest partition.
  - RaBitQ codes: one bit per dimension, the query at four bits, each vector with its
    dot product and its distance to the centroid. Searches rerank from full vectors,
    with the RaBitQ bound guiding the over-fetch.
  - Prefix columns, used only when every prefix column is bound by `=` or `IN`. The
    documented defaults (v26.4) are a `min_partition_size` of 16, a
    `max_partition_size` of 128 (at least 4× the minimum), a `build_beam_size` of 8, and
    a `vector_search_beam_size` of 32 partitions per tree level.
  - The blog post that introduced it supported L2 only; the v26.4 documentation lists
    L2, cosine and inner product.
  - Neither post says whether index reads take part in serializable conflict detection.

  12e's decision 19 (128 maximum, merge below 32) is at C-SPANN's limit of the ratio of 4.
  C-SPANN's default merges below 16.

### 2.2 Codes: RaBitQ and its extension

- **RaBitQ** (SIGMOD 2024).
  - A D-dimensional vector becomes a D-bit string (§3.1.3), after rotation by a random
    orthogonal matrix sampled uniformly from all rotations (§3.1.2). The paper mentions
    no Hadamard or fast transform; that idea is from third-party implementations.
  - Error bound (Theorem 3.2): O(1/√D) with failure probability 2·exp(−c₀ε₀²), with
    ε₀ = 1.9 in practice.
  - Reranking (§4) uses the bound and no tuned candidate count. A candidate is dropped
    when its lower bound exceeds the current nearest exact distance.
  - The query is quantized to B_q = 4 bits (§3.3.1), which turns the inner product into
    four AND-plus-popcount passes; this is decision 24's integer kernel. Batches use
    FastScan-style 4-bit lookup tables (§3.3.2).
  - The datasets include SIFT (1M, 128 dimensions), DEEP (1M, 256), Msong (420),
    Word2Vec (300) and GIST (960).
  - The maximum relative error is at most 40% on all the datasets tested, while PQ's
    reaches about 100% outside SIFT and DEEP.
  - The code length defaults to the smallest multiple of 64 at least D, padded with
    zeros.
- **Extended RaBitQ** (arXiv 2409.09913).
  - B bits per dimension, with an empirical error ε < 2^(−B)·c_ε/√D. For a fixed B the
    error grows as D shrinks.
  - "4-bit, 5-bit and 7-bit quantization suffices" for about 90%, 95% and 99% recall
    *without* reranking (§5.2.2).
  - 1-bit RaBitQ "can hardly produce reasonable recall" without reranking (§1).
  - At equal bits it beats LVQ and scalar quantization. LVQ's error is 1.3× to 3.1×
    larger for B > 6; at 1–2 bits LVQ and SQ are orders of magnitude worse.
  - Its datasets start at 300 dimensions; nothing below was tested.

Two consequences for decisions 17 and 18 (section 5):

1. The `i8`-per-dimension policy below 128 dimensions is a scalar quantization: one byte
   per dimension and no published error bound in this design. An extended RaBitQ code of
   4–7 bits per dimension keeps decision 21's bound-driven rerank (and so exactness at
   unlimited effort) at lower bit cost. The extended paper claims it beats SQ at equal
   bits. Whether it holds below 128 dimensions is untested in the paper, so it is a
   measurement, not a conclusion.
2. A Hadamard transform needs a power-of-two dimension. The rotator the phase file cites
   (`ruvector-rabitq` 2.2.0, `RandomRotation::hadamard`) zero-pads to
   `dim.next_power_of_two()`, applies D₁·H·D₂·H·D₃, and *truncates the output to `dim`*.
   Padding to 512 and keeping 384 outputs is a projection, not a rotation. It does not
   preserve norms, and RaBitQ's estimator assumes an orthogonal P. Decision 18's
   acceptance test (estimate error within a tenth of a dense rotation's) would catch that,
   but the design has two sound choices:
   - keep all 512 outputs: codes of 64 bytes at 384 dimensions, not the phase file's 48;
   - an orthogonal construction for D not a power of two: FWHT on overlapping
     power-of-two windows (head and tail), with random signs and Givens/Kac mixing. Each
     step is orthogonal, so the product is too. Lance documents a port of this as
     RaBitQ-Library's `FhtKacRotator`; that is a lead, the library's source was not read.

### 2.3 Search order and exactness

The phase file claims "centroid distance minus radius is a true lower bound". That holds
for a metric.

- **L2:** squared distances must be rooted before the subtraction; a test should state
  which is compared.
- **Cosine:** 1 − cos is not a metric; it fails the triangle inequality. The bound holds
  in chord space, on normalized vectors: ‖â − b̂‖ = √(2 − 2cos), monotone in cos. So
  under cosine, centroids, radii and the bound are kept in chord space over normalized
  vectors (spherical k-means), and the yielded distance maps back. Decision 9 excluded
  the dot product as "not a metric"; cosine passes only through this mapping, and the
  decision record should say so.
- **Radius:** the bound needs the stored radius to be an upper bound on every member's
  distance after every split, merge, reassignment and erase. A radius may grow lazily
  but must never be stale-low. `check()` should verify it.
- **Ordering:** best-first search with a priority queue holding partitions and
  candidates, each keyed by a lower bound, yields exactly non-decreasing distances. An
  entry is yielded only when its exact distance is at most the smallest bound left in
  the queue. This is incremental nearest-neighbour search (Hjaltason and Samet, ACM TODS
  1999, a lead). With RaBitQ's per-candidate lower bound in the same queue, decision 21's
  "skipped as lost recall" happens only when the effort bound stops the search, never at
  unlimited effort. The recall tests should check that claim directly: at unlimited
  effort, every query equals brute force, ties included.

### 2.4 Recall methodology and datasets for the floor

- **Recall.** ann-benchmarks counts a returned neighbour as a hit when its distance is at
  most the k-th true distance plus ε = 10⁻³ (`knn_threshold`, `metrics.py`). It also
  reports ε-recall at a factor of 1.01 and 1.1, and the relative error. big-ann counts a
  tie with a ground-truth entry as a hit, using the distances in the ground-truth files.
  12e's recall tests need a tie rule because embedding collections are multimaps
  (decision 6) and generated data has exact duplicates. The proposal is ann-benchmarks'
  rule, stated in the test.
- **Exact versus approximate.** Item 11's ctest uses generated clustered data, with seeds
  and under a minute. The public sets are item 14 measurement jobs.

Datasets sized for the floor. Decision 11 puts storage on SD with 512 MB of RAM; data
larger than RAM is what decision 8 asks to be tested. The sizes are *estimates* (count ×
dimensions × 4 bytes, f32):

| Set | Dims, metric | Base, queries | Raw size | Use | License |
|---|---|---|---|---|---|
| SIFT1M (ann-benchmarks "SIFT") | 128, L2 | 1,000,000; 10,000 | ~512 MB | the one-bit threshold at 128; larger than RAM on the floor | BIGANN corpus CC0 (big-ann page); SIFT1M's own page not checked |
| GloVe-100 | 100, angular | 1,183,514; 10,000 | ~473 MB | cosine below 128, the `i8` policy | PDDL per the Stanford page (lead: the fetch was refused) |
| DEEP (ann-benchmarks 96-d) | 96, angular | 9,990,000; 10,000 | ~3.8 GB; a 1M slice ~384 MB | cosine below 128 at scale | CC BY 4.0 |
| Fashion-MNIST | 784, L2 | 60,000; 10,000 | ~188 MB | high dimensions, fits in RAM | lead |
| NYTimes | 256, angular | 290,000; 10,000 | ~297 MB | one-bit codes on text at 256 | lead |
| GIST | 960, L2 | 1,000,000; 1,000 | ~3.8 GB | high dimensions out of core (Linux only) | lead |
| YFCC-10M + CLIP (a 1M slice) | 192, uint8 | 10M; 100,000 with tags | ~1.9 GB whole | prefix and value filters | CC BY 4.0 |

ann-benchmarks has no 384-dimension set, the owner's example's dimension. Candidates are
leads with unchecked licenses: Cohere's Wikipedia embeddings (768 dimensions) and
sentence-transformer embeddings of a public corpus. A 384-dimension set with a clear
license is an open question for item 14.

### 2.5 The cost estimate, checked

The phase file estimates 100 to 150 page reads per query at a million vectors under one
prefix. Redoing the arithmetic (*estimate*):

- About 11,000 leaves at an average of about 90 entries.
- Effort 16 leaves × 2–3 code pages each gives 32–48 code reads. The interior is cached.
- A rerank of about 50–70 candidates follows. At about 1.6 KB per f32 entry at 384
  dimensions, entry rows fall about two per page and are read at random.
- Total: about 80–120 reads. That is consistent with the phase file.

On an SD card's random-read rate this is tens of milliseconds per cold query. The open
question is recall at effort 16 of about 11,000 leaves with no boundary duplication.
C-SPANN's default searches 32 partitions *per level*. Effort 16 is an unmeasured default
(section 5, finding 6).

## 3. Optimistic validation with read-set coarsening (Claude's decision 1)

### 3.1 Prior art

- **Backward validation** (Kung and Robinson, ACM TODS 1981, a lead). The read set of a
  committing transaction is checked against the write sets of transactions that
  committed since it began. 12e's commit step is this, with the delta as the index of
  those write sets.
- **Silo** (SOSP '13, §4.6).
  - It names the phantom problem: "if we scanned a particular range but only kept track
    of the records that were present during the scan, membership in the range could
    change without being detected".
  - Silo records B+-tree leaf versions (the node-set) and fails validation if any
    changed.
  - "Phantoms are also possible due to lookups and deletes that fail because there is no
    entry for the key": the node that would hold the missing key joins the node-set.
  - A transaction's own inserts update the versions it recorded, so it does not abort
    itself.

  12e validates keys and ranges against the delta, not tree nodes, so its equivalent is
  to record the *range* a read covered, absences included.
- **FoundationDB** (developer guide). Transactions track the key ranges they read and
  write. Snapshot reads add no read conflict range, and an explicit range can be added
  back. A read conflict range is not added for keys "written earlier in the same
  transaction". Transactions over five seconds fail with `transaction_too_old`, which is
  decision 29's `snapshot_expired`. `on_error` backs off before a retry, which is `run`'s
  rule ("A failure is not a spin").
- **SQLite `BEGIN CONCURRENT`** (its `begin_concurrent.md`). Conflicts are detected at
  page granularity: does any page the transaction read differ since it began? COMMIT is
  still serialized. "Writing two rows with adjacent values … probably will cause a
  conflict", and monotonic rowids "all but ensure" that every insert lands on one page.
  12e's key and range granularity avoids the false page conflicts. Its coarsening to a
  whole collection is the same trade-off, made only past an arena limit.
- **Contention** ("Staring into the Abyss", PVLDB 2014).
  - Under YCSB with skew θ above about 0.6, every scheme's throughput drops suddenly,
    approaching zero above 0.8 at 64 cores (§5.2, Fig. 11).
  - OCC "spends a large portion of its time aborting transactions" under medium
    contention. At high contention on 1024 cores OCC does best because "one transaction
    is always allowed to commit" (§5.2).
  - That is OCC's progress property: the system progresses, but a given transaction is
    not promised to.

### 3.2 Pitfalls, and the test that shows each

Item 7's serializability test catches these only if its generator produces them. Each
should also be a named test.

| Pitfall | What goes wrong | Test |
|---|---|---|
| Absent-key reads not recorded (Silo §4.6) | `get` returns empty; another transaction inserts the key; both commit, though no serial order allows it | G2-item with absent keys: T1 reads k1 (absent) and writes k2; T2 reads k2 (absent) and writes k1; exactly one commits |
| Range recorded as keys seen (Silo §4.6) | a phantom inside a scanned range | Hermitage G2 and PMP over `seek` and `next`: insert into the gap between two keys yielded |
| Cursor bounds wrong | a cursor stopped after key k covers [start, k]; one that ran to the end covers [start, end); a `seek` landing on k' covers the gap before k'; reverse cursors are mirrored | one test per boundary: an insert just past the last key yielded must *not* conflict (false positives are allowed but counted); one just before must |
| Reads hidden in writes | `erase` returns `bool` (a read); `erase(P, Vec)` returns a count (a read of the hash range); `rename` reads the source and the target's absence; `append` reads the size; `create` reads the name's absence | a G2-item test per operation that reads |
| Validation data lost at checkpoint | checkpoint folds the delta into the trees and releases the log while an older snapshot is open; validation then misses writes committed after that snapshot | conflicting pair with a checkpoint between T1's begin and commit; expected: conflict, or `snapshot_expired` if decision 29 expired T1, never a commit |
| Coarsening not a superset | the coarsened entry must cover every range dropped, including absences | a read set filled past 64 KiB, then a conflicting write in a range read before coarsening |
| Doom-early race | the engine scans read sets to doom early, and a read set changes during the scan | the multi-threaded step under TSan; commit validation remains the backstop (the phase file, "an entry it misses is caught at commit") |
| Write skew through `nearest` and `within` (decision 1 does not validate them) | T1 and T2 each run "no vector within r of q, so insert q" and both commit: a duplicate | a named test documenting this as allowed; see finding 4 in section 5 |
| Embedding erase versus maintenance | an erase computed against its snapshot's partition while a split or reassignment moves the entry: a stale partition row is deleted and the moved one dangles | the entry row records its partition and every move rewrites it, so erase conflicts with a move; test the interleavings of erase with split, merge and reassign; `check()`: every partition row names a live entry, and every entry has exactly one row |
| Starvation | a long transaction that reads a hot range never commits under a steady stream of short writers; `run` retries forever | a measurement: retries until a long reader commits, against writer rate; and a bound or escalation (finding 5) |
| Snapshot sees a relaxed commit | a read-only snapshot observes a `commit(relaxed)` that a power cut then loses, so the caller may have acted on lost data | document it; a crash test asserting it is the *only* way a snapshot sees data that recovery loses |

### 3.3 The serializability oracle

Item 7 says "seeded interleavings whose committed result equals some serial order of the
committed transactions". Two oracles fit under a minute:

- **Brute force, small.** 2–4 transactions of 2–4 operations over 3–4 keys. Enumerate
  the interleavings exhaustively, and check the final state and each committed
  transaction's reads against all k! serial orders of the committed set. *Estimate:*
  4! = 24 orders per history is cheap.
- **Elle's idea, large** (arXiv 2003.10554). Values are appended to lists, so every read
  reveals the version order; build the dependency graph and check it for cycles.
  Elle's abstract claims it detects every anomaly in Adya's formalism except predicate
  ones. 12e's range reads are predicate reads, so the brute-force oracle and the
  Hermitage G2 and PMP tests must carry those.

## 4. Risks in the decided design, ranked

Ranked by (chance the design or code is wrong) × (cost of finding it late). Each names
the test or measurement that settles it, and the item it belongs to.

1. **Validation soundness** (items 6, 7). Absences, cursor bounds, reads hidden in
   writes, coarsening, and above all validation across a checkpoint that folds and frees
   the delta. A wrong commit is silent data corruption, so it ranks above crash safety.
   Settle it with section 3.2's named tests and the brute-force oracle *before* the
   ordered view's API is fixed, plus a mutation for each read-recording site.
2. **Free-space reuse across checkpoint and crash** (items 3, 6, 10). The classic
   copy-on-write bug: a page freed by a checkpoint is reused before the superblock
   publishing that checkpoint is durable, or while a snapshot still reads it. A related
   one: after recovery, extents referenced by replayed commits must be marked in use
   before the first allocation. Settle it with the write-order checker (section 1.5), and
   crash sweeps on a *tiny* device so that reuse happens at once. `check()`'s "no extent
   owned twice, none referenced that is free" is the oracle.
3. **Log tail recognition** (items 6, 10). A circular log on a device that tears,
   reorders and loses unflushed writes; ALICE's "garbage in the log". Recovery must stop
   at the first missing record, even when a later record landed. It must not replay a
   valid-CRC record from an earlier lap, and must not stop before the true end. This is
   what "never torn, never reordered" for relaxed commits rests on. Settle it with log
   prefill and wrap tests, and cuts with `reorder` across the wrap.
4. **A failed flush** (items 6, 7). Decision 0051 is silent on the cache after a failed
   flush, and ATC '20 shows how retries lie. The decision record should say: a failed
   log flush fails every commit in its group as a device failure (decision 30). The
   database refuses further commits until remount, and recovery decides what survived.
   Settle it with a test using `fail_next` on the flush.
5. **Embedding maintenance consistency and exactness** (item 11). Entry and partition
   rows must agree under concurrent erase, insert and maintenance. The radius must stay
   an upper bound. Cosine bounds must be computed in chord space (section 2.3). Settle it
   with: unlimited effort equals brute force, ties included, after seeded churn, under
   both metrics; and `check()` invariants after every maintenance transaction.
6. **The rotation at 384 dimensions** (item 11). Padding and truncating is not
   orthogonal (section 2.2). The choice between 64-byte codes and an orthogonal
   non-power-of-two construction changes the per-page density the cost estimates assume.
   Settle it with decision 18's acceptance test, run at 384 (not a power of two) as well
   as at 128 and 512.
7. **The default effort and the one-bit threshold** (items 11, 14). Effort 16 with no
   boundary duplication, and one-bit codes from 128 dimensions, are both unmeasured.
   Settle them with recall@10 against page reads on SIFT1M (128), GloVe-100 and DEEP
   (below 128), and NYTimes (256).
8. **OCC starvation and contention collapse** (items 7, 14). A long reader never wins
   against a steady stream of short writers. Settle it with a measurement of retries
   against writer rate and skew (YCSB-like θ = 0.6–0.99), and a decision on a bound
   (finding 5).
9. **Commit cost on the engine core** (items 7, 12, 14). Validation is the read set
   against the delta; early dooming is every open read set against each write set. Both
   run on the one core that also runs the log and checkpoint. Settle it with commit
   throughput against open-transaction count and read-set size, on one core.
10. **The SD card as a device** (items 14, 16, then phase 15). Flush latency bounds the
    durable commit rate; random 4 KiB writes are slow on SD (lead: the SD application
    performance classes); FTL behaviour at power loss is unknown (FAST '13). Copy-on-write
    checkpoints should write fresh segments sequentially. On QEMU only write
    amplification and access patterns can be measured; latency and power-loss behaviour
    are phase 15's. Record them as hardware assumptions, as CLAUDE.md asks.
11. **Bit-exact float reductions** (items 2, 13). Fixed striping must have one lane width
    shared by the scalar reference, NEON (4 × f32) and AVX2 (8 × f32), or NEON pays for
    emulated width. Low risk; the contract suite settles it.

## 5. Findings that bear on a 12e decision or item

None of these edits the plan; each is evidence for the lead and the owner.

1. **Decision 18 and the "48 bytes" estimate.** The cited Hadamard rotator pads to a power
   of two and truncates, which is not a rotation (section 2.2). The decision should name
   one of the two sound constructions. If it is "keep the padded outputs", codes at 384
   dimensions are 64 bytes, not 48. Evidence: `ruvector-rabitq` 2.2.0 `rotation.rs`
   (`dim.next_power_of_two()`, output `take(self.dim)`); RaBitQ §3.1.2 (P orthogonal).
2. **Decisions 9 and 15: cosine and the lower bound.** 1 − cos is not a metric, so
   "centroid distance minus radius" holds under cosine only in chord space on normalized
   vectors (section 2.3). The decision record should state it, and item 11's exactness
   test should run under cosine.
3. **Decision 17's second policy.** Extended RaBitQ at 4–7 bits per dimension is a
   candidate to replace "one `i8` per dimension" below 128 dimensions. It keeps an error
   bound, and so the bound-driven rerank and exactness. Its paper claims it beats SQ and
   LVQ at equal bits, but tested nothing below 300 dimensions. Proposed: add "the code
   below 128 dimensions" to "Settled by measurement". Evidence: arXiv 2409.09913 §1 and
   §5.2.2.
4. **Decision 1 and `within`.** Not validating `within` leaves the "insert unless a
   near-duplicate exists" pattern open to write skew (section 3.2). That is the canonical
   embedding-store transaction. A Silo-style option would close it: record the leaf
   partitions a `within` scanned, with the versions of their state rows, so that an
   insert into one of them conflicts. It would cost only when used; whether to offer it
   is the decision record's call. At minimum, the README's contract points should say
   that `nearest` and `within` are not serializable.
5. **Starvation is unaddressed.** No decision bounds `run`'s retries or gives a
   repeatedly conflicting transaction priority. OCC guarantees system progress, not
   progress for each transaction (Abyss §5.2). Item 1's record should decide a bound and
   what happens at it: return `conflict` to the caller, or escalate. A measurement
   (risk 8) should precede any escalation mechanism.
6. **Default effort as a measured number.** `search{.effort = 16}` is unmeasured. 12e has
   no boundary duplication (unlike SPANN), and C-SPANN's default is 32 partitions per
   level. Proposed: add the default effort to "Settled by measurement", with recall@10
   ≥ a stated target on SIFT1M and GloVe-100.
7. **Item 10 needs an explicit-outcome power cut in `block`.** Exhaustive crash states
   (ALICE, CrashMonkey, littlefs's `exhaustive`) need `memory_device` to accept a chosen
   outcome per unflushed write, alongside the seeded one. That is a change to
   libraries/storage/block, outside 12e's two components. It is small, and `exfat` could
   use it too.
8. **Decision 0051's flush-failure semantics.** The contract should say what a failed
   `flush` leaves (the cache's writes may be lost, and a later flush does not make them
   durable), so that every storage library treats it alike. That is an amendment to 0051,
   or a statement in 12e's record (risk 4).
9. **Item 15's checklist.** This document's section 1.5 is a first draft of the "checklist
   beside the README" that item 15 asks for. Item 15 still has to turn each row into a
   test or a stated reason.

## 6. Leads (not checked first-hand; none may justify a decision)

- GloVe's license (PDDL), from the Stanford project page; the fetch was refused this
  session.
- The licenses of Fashion-MNIST, NYTimes (the UCI bag-of-words data), GIST and SIFT1M on
  their own pages (corpus-texmex). Also the license and venue of Elle (cited from arXiv
  as a preprint; Jepsen tools are believed to be EPL).
- The license of sqllogictest (its Fossil site refused automated access).
- Kung and Robinson, ACM TODS 1981; Hjaltason and Samet, ACM TODS 1999; Jégou, Douze and
  Schmid, TPAMI 2011; FreshDiskANN (arXiv 2105.09613); HNSW (Malkov and Yashunin, TPAMI
  2018): cited from memory, not re-read.
- Hekaton's commit-time re-scan for phantoms (Larson et al., PVLDB 5(4) 2011), and MOCC
  for hot records under contention (Wang and Kimura, PVLDB 10(2) 2016): both relevant to
  finding 5, not read.
- The SD application performance classes (A1, A2) and their random-IOPS minimums, from
  the SD Physical Layer Simplified Specification: not read in this session.
- RaBitQ-Library's `FhtKacRotator` construction for non-power-of-two dimensions: known
  only from Lance's port's comments and FoundationDB's record-layer class listing.
- Whether CockroachDB's vector-index reads take part in its serializable conflict
  detection: neither its documentation nor its blog posts say.
- A 384-dimension public embedding set with a clear license (section 2.4).
