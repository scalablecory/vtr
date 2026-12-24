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
- **Sort less while merging an inbox**, since the caller is about to take those blocks
  again: nothing below 1536, 4608 or 8704 listed blocks, not 512. Merging and allocating
  4096 blocks again falls from 7 or more ns a block to 3.3 with either of the larger two,
  and the counts stay linear, but memory stays behind: 3 to 6 chunks after a burst, not 2,
  as the last frees find more unsorted blocks than one free may sort (item 2).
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
  as fast as freeing, so by the time a chunk is empty 1024 is more than the lists hold.
  The bound is on the pool's own work: a chunk's return to the page heap is not in it
  (Consequences).
- **3. A level load pays nothing.** Nothing is sorted while the lists hold 512 blocks or
  fewer. The spare chunk of 0113 item 3 stays.
- **4. The most recently freed blocks stay on the lists**: the first 16 of each are passed
  over, since they are the next to be taken and the likeliest to be in the cache. Only an
  empty chunk takes those too.
- **5. Parked blocks are used before new ones are carved**, after the CPU's inbox.
- **6. The cost is tested as a count**, never as a time: `default_pool::chunks().steps`.

## Consequences

- A chunk's header is 1040 bytes, not 64: 0.4% of 256 KiB, about 2.5% of the 16 KiB of
  Cortex-M.
- A load that goes up and down by far more than 512 blocks over a level one pays for the
  sorting each time: 2.5 to 3 ns an allocate and free at 1000 blocks (9.3 before). A
  server meets it whose connections come and go by more than 512 blocks a CPU at a time.
- A chunk is still held by one block in it (0113).
- Merging an inbox still takes all that waits there in one call. When far more than 512
  wait, they are sorted and taken one by one: 4.6 ns a block more (Evidence). A thread
  that allocates what another frees meets it when it falls that far behind.
- The page heap's give-back of a 2 MiB chunk walks its free runs. For the pool's chunks
  that stays under 0.12 runs looked at a free up to 800 MB, so it is left as it is. For
  single pages freed in a scattered order it is quadratic, 27, 101 and 202 runs a free at
  100, 400 and 800 MB. It is open.

## Evidence

2026-12-23, Intel PC under WSL2, the machine shared (load 3 to 5), g++ 14 -O2 unless said.
Counts do not depend on the load; the times are to be compared with each other only.

Blocks looked at a free, 64-byte blocks (before: links followed), and the most in one:

| Burst | Shuffled, before | Shuffled, now | In order, reversed, or one in 1000 kept to the end, now |
|---|---|---|---|
| 25,000 | 3.4 | 1.06, 988 | at most 1.07, 526 |
| 100,000 | 12.6 | 1.06, 1024 | at most 1.07, 549 |
| 400,000 | 49.3 (399,583 in one) | 1.07, 1024 | at most 1.07, 496 |
| 1,600,000 | not run | 1.07, 1024 | at most 1.07, 552 |

Two chunks are left in every case, of up to 3353, also with mixed and large blocks.

A `std::map` of random keys destroyed, ms: 100,000 nodes 13 before and 1.5 to 2.7 now
(malloc 1.7 to 2.1), 400,000 700 and 16 to 17 (malloc 24 to 31), 1,600,000 21,000 and 95
to 100 (malloc 140 to 168).

The orders that were fast stay so. Freed in order, ns a free, before and now, for bursts
of 16 to 24 MB: 64-byte blocks 20.2 to 21.7 and 20.1 to 22.7 (clang 19.6 to 22.0 and 19.6
to 21.6); 640-byte blocks 180 to 199 and 167 to 188. Most of that is the system calls: a
burst whose larger headers take it over one more 2 MiB page chunk costs one more, 0.6 ms.

A level load, ns an allocate and free with 3000 other blocks held: 100 up and down 9.4
before and 9.0 now, 200 9.3 and 9.0, 1000 9.3 and 11.9. Merging 4096 blocks that another
thread freed and allocating them again: 2.6 to 2.8 before and 7.2 to 7.3 now, a block.
Putting 8 to 64 parked blocks back on the list at once saved 19 instructions a block there
and no time (7.4 to 7.9 ns), so an allocation takes one.

`insn.py` (linux-clang, `allocators_bench`): allocate and free of 256 bytes 34.0
instructions before and now, at either bucket path; a block freed on another thread,
merged in batches of 4096 and reused, 58.2 and 95.7.

`footprint.py diff --symbols`, `hello_minimal` and `hello_web`: .text +1,520 and +1,504 on
kvm-x86_64, +2,048 on qemu-aarch64 for both (symbols +1,482 and +1,500). `park_blocks` is
605 and 552 bytes, `count_ran_out` 329 and 348 (the old `chunk_emptied` and
`unlink_within` were 196 and 240), the parked take in `allocate_slow` +199 and +208, the
new per-CPU lists' constructor +169 and +68; the rest is the carver's new chunk and lone
chunk, now out of line, with the larger header to clear.
