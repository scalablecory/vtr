# 0235: The frees of a burst pay for giving its memory back, a bounded part each

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-24)
- Date: 2026-12-24
- Phase: 12l (a defect its guide for `allocators` found)
- Governs: `libraries/core/allocators/`

## Context

Decision 0113 item 10 gives a chunk of `default_pool` back when all its blocks are free,
and first took them off the CPU's free lists by walking the lists until they were found.
Blocks freed near each other in the order they were taken are found at once. Blocks freed
in a scattered order are not: every list holds the blocks of every chunk, so each chunk
given back walked most of what the burst had freed. The cost grew with the square of the
burst: destroying a `std::map` of 1,600,000 nodes with random keys took 21 s, glibc's
malloc 0.14 s. One free could walk every block the CPU held.

What must hold: freeing n blocks costs O(n); one free has a bound; the fast paths of
allocate and free keep their instructions; the single-core profile gets no atomics;
memory still goes back after a burst (0113 item 3).

## Alternatives

- **A free list per chunk** (as `gheap` keeps its runs, and mimalloc its pages). No walk
  at all, but the fast path must find a chunk with a free block of the bucket, and keep
  the lists of such chunks on each free: more instructions on every operation, for a cost
  only a burst has.
- **Leave empty chunks in place, count them, and walk once when they hold a fixed share of
  the free blocks.** The simplest, and linear: with a share of one half, 1.0 block looked
  at a free. But the walk is one pause: 1,599,872 blocks in one free of a burst of
  1,600,000. Cut into bounded pieces it does not finish: in a scattered order all chunks
  empty within the last few thousand frees, and no frees come after to do the rest.
  And 105 (scattered) to 391 (in order) of 391 chunks stayed until the next burst.
- **One threshold.** With 512 blocks, 2 chunks stay after any burst, but a level load
  pays: a thread that takes 4096 blocks another freed pays 7 to 10 ns a block, not 3, and
  a wave of 1000 blocks a quarter more than before. With 4608 neither pays, but up to 18
  chunks stay, since sorting stops while 4608 blocks still wait. Two thresholds (item 3)
  have neither cost.
- **Start sorting only above the threshold, not when a chunk empties.** 14,000 blocks of
  160 bytes left all their 12 chunks: such a chunk has more blocks than the 1024 one free
  parks, so the lists grew by a few hundred a chunk and stayed under the threshold.
- **Never give back while the load is there, only on a call or a timer.** The pool has no
  timer, and nobody would make the call.

## Decision

- **1. Free blocks are sorted by chunk while the burst is freed.** The chunk's count of
  blocks out is in two parts, so that the test a free makes already (did the count reach
  0?) also holds once in `count_step` (128) frees of the chunk. That free moves blocks
  from the CPU's lists to lists in their own chunks' headers: they are parked. A chunk
  that is empty and has all its blocks parked goes back with them, with no search.
- **2. One free has a bound.** It looks at 256 blocks when a chunk's count comes round,
  and at 1024 when a chunk is empty (`default_pool::max_free_steps`). Sorting goes twice
  as fast as freeing, so in a large burst the lists are short by the time chunks empty,
  and 1024 is more than they hold. Outside a burst, while they hold no more than twice the
  emptied chunk's blocks, only that chunk's are moved: the rest are the next wave's, and
  parked they would come back one by one (0.7 to 1.3 ns each). The bound is on the pool's
  own work: a chunk's return to the page heap is not in it (Consequences).
- **3. A load that comes and goes pays nothing up to 4608 blocks.** Sorting starts when
  the lists hold more than 4608 blocks, or when a chunk empties that is not kept as the
  spare of 0113 item 3. It then goes on while they hold more than 512, until an allocation
  takes a parked block: the load is growing again. So a thread that takes what another
  frees, in batches of 4096, sorts nothing. A pool may keep what it needs for its usual
  load; what it keeps after a burst must not grow with the burst (Consequences).
- **4. The most recently freed blocks stay on the lists**: the first 16 of each are passed
  over, since they are the next to be taken and the likeliest to be in the cache. Only an
  empty chunk takes those too.
- **5. Parked blocks are used before new ones are carved**, after the CPU's inbox.
- **6. The cost is tested as a count**, never as a time: `default_pool::chunks().steps`.

## Consequences

- A chunk's header is 1040 bytes, not 64: 0.4% of 256 KiB, about 2.5% of the 16 KiB of
  Cortex-M.
- What a CPU holds once a burst is all back does not grow with the burst: 2 or 3 chunks of
  256 KiB after one of 7000 blocks or more, whatever their size. A smaller burst can leave
  up to 7 chunks (1.75 MiB) when its blocks are of 256 bytes or less. Larger blocks leave
  2 or 3 chunks at any count, since each chunk that empties has fewer of them than the
  1024 its free parks (Evidence).
- A load that goes up and down by more than 4608 blocks pays for the sorting each time.
  One that fills a chunk past the spare gives that chunk back each time, as before; its
  frees cost 0 to 1.3 ns more than before, its allocations 0 to 0.4 (Evidence).
- A block another thread freed costs 0.2 to 0.4 ns more to merge and reuse in batches of
  up to 4096, and one of a large burst freed in order 0.7 ns more.
- A chunk is still held by one block in it (0113).
- Merging an inbox still takes all that waits there in one call. When more than 4608 wait,
  they are sorted and taken one by one, and the blocks cost more (Evidence).
- The page heap's give-back of a 2 MiB chunk walks its free runs. For the pool's chunks
  that stays under 0.12 runs looked at a free up to 800 MB, so it is left as it is. For
  single pages freed in a scattered order it is quadratic, 27, 101 and 202 runs a free at
  100, 400 and 800 MB. It is open.

## Evidence

2026-12-24, Ryzen 9 5950X under WSL2, g++ 14 -O2 unless said. The times of level loads,
merges and waves are from a quiet machine (load 1.4 to 1.2), the fastest of 3 to 5 runs;
the maps' and the bursts of 16 to 24 MB are from a shared one (load 3 to 12), to be
compared with each other only. Counts do not depend on the load.

Blocks looked at a free, 64-byte blocks (before: links followed), and the most in one:

| Burst | Shuffled, before | Shuffled, now | In order, reversed, or one in 1000 kept to the end, now |
|---|---|---|---|
| 25,000 | 3.4 | 1.06, 988 | at most 1.07, 1024 |
| 100,000 | 12.6 | 1.06, 1024 | at most 1.07, 1024 |
| 400,000 | 49.3 (399,583 in one) | 1.07, 1024 | at most 1.07, 1024 |
| 1,600,000 | not run | 1.07, 1024 | at most 1.07, 1024 |

Bursts whose blocks are few to a chunk may look at up to 2 a free (item 2).

Chunks of 256 KiB left after bursts of 4, 25 and 100 MB (up to 476 chunks), of blocks of
16, 64, 640, 8192 and 32,768 bytes, freed on the owner, merged from an inbox at once or
1000 at a time, or merged but for 20: 2 in every case. The most left by a burst of any of
the pool's 40 block sizes, freed on the owner or merged, in order, reversed or shuffled: 7
for 4000 to 6500 blocks, 3 for 7000 to 15,000, 2 for 20,000 to 60,000; of more than 256
bytes 2, and 3 once at 1200 blocks.

A `std::map` of random keys destroyed, ms: 100,000 nodes 13 before and 1.5 to 2.7 now
(malloc 1.7 to 2.1), 400,000 700 and 16 to 17 (malloc 24 to 31), 1,600,000 21,000 and 95
to 100 (malloc 140 to 168).

The orders that were fast stay so. Freed in order, ns a free, before and now, for bursts
of 16 to 24 MB: 64-byte blocks 20.2 to 21.7 and 20.1 to 22.7 (clang 19.6 to 22.0 and 19.6
to 21.6); 640-byte blocks 180 to 199 and 167 to 188. Most of that is the system calls: a
burst whose larger headers take it over one more 2 MiB page chunk costs one more, 0.6 ms.
The sorting itself shows in a burst with as many chunks before and now: 100,000 x 64
bytes, allocated and freed in order, 11.4 before and 12.1 now a block (clang).
`allocators_bench` has it, and the same burst freed shuffled: 158 to 162 and 16.2 to 16.5.

A level load, ns an allocate and free with 3000 other blocks held, before and now: 100 up
and down 9.0 and 8.5, 1000 8.9 and 8.6, 2000 11.3 and 10.6, 4000 13.9 and 13.3, 8000 17.6
and 15.7.

Blocks that another thread freed, merged and allocated again, ns a block:

| Batch | Before | Now | glibc's malloc |
|---|---|---|---|
| 256 | 3.0 | 3.2 | 6.1 |
| 512 | 2.8 | 3.2 | 6.1 |
| 1024 | 2.9 | 3.2 | 5.7 |
| 2048 | 2.8 | 3.1 | 5.8 |
| 4096 | 2.8 | 3.2 | 5.8 |
| 8192 | 4.3 | 3.5 | 5.8 |

None is looked at up to 4096. Waves of 1000 blocks of 640 bytes, one chunk past the spare,
ns to allocate and to free, before and now: in order 4.5 + 4.7 and 4.5 + 4.7, reversed
4.5 + 4.1 and 4.6 + 5.0. With clang, on the shared machine, 5.1 + 4.7 and 5.4 + 5.3, and
reversed 5.1 + 4.2 and 5.4 + 5.5.

`insn.py` (linux-clang, `allocators_bench`): allocate and free of 256 bytes 34.0
instructions before and now, at either bucket path; a block freed on another thread,
merged in batches of 4096 and reused, 57.6 and 58.6.

`footprint.py diff --symbols`, `hello_minimal` and `hello_web`: .text +1,808 and +1,792 on
kvm-x86_64, +2,048 on qemu-aarch64 for both (symbols +1,755 and +1,720). `park_blocks` is
724 and 640 bytes, `count_ran_out` 446 and 464 (the old `chunk_emptied` and
`unlink_within` were 196 and 240), the parked take in `allocate_slow` +210 and +216, the
new per-CPU lists' constructor +195 and +76; the rest is the carver's new chunk and lone
chunk, now out of line, with the larger header to clear.
