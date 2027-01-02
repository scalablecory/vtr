# allocators tests

The evidence behind the Verification summary in `../README.md`.

## allocators_test

`tests/allocators_test.cpp`: the span and region providers against the provider contract
(`vtr/allocators/testing/provider_contract.hpp`, also run by `allocators-hosted` and the
simulated faulty provider), whose cases include 64 rounds of freeing the older of two
chunks first and a run of four chunks returned chunk by chunk; the span provider's free
list (a chunk freed out of order served first, a run from the bump though a chunk is free,
the chunks an alignment skips reused), its bump lowered over the chunks freed below it,
its span trimmed to chunk boundaries, and a chunk returned to its own region; a randomized
heap workload of sizes and alignments whose blocks keep their bytes and that must coalesce
back to one block; the heap's refusals (a size near `SIZE_MAX`, a block that fits but not
on the boundary) and the addresses it owns; `first_of` over a heap and the pool, over a
reference and over another `first_of`; `limited`, one over another, and with four threads
that ask at once for more than one can have; the counting allocator; `std::bad_alloc` from
a vector, a size past the largest request and a pmr resource.

The paging providers (`paging.hpp`): `page_size_set`'s queries; that a plain provider is
not a `paging_provider`; `mapped_provider` over a span of pages, over one of 2 MiB chunks
(as a platform's) and over the system pages against both contracts; the page size it says
it granted; its panics (a map that disagrees with the inner provider, a decommit of part
of a page). The same contracts run on the real identity maps in
`platforms/uefi-common/demo/paging_demo.cpp`.

## allocators_chunk_heap_test

`tests/allocators_chunk_heap_test.cpp` (decision 0113 items 3 and 4), with 64 KiB chunks
over a span provider wrapped in a recording source that can refuse or answer with an
address of its choosing; also under linux-tsan.

- Growth: the first chunk taken aligned to its size, the header page never handed out, a
  second chunk once the first is full.
- Give-back with one spare: a wholly free chunk becomes the spare, the next goes back; a
  spare used again is replaced; a current chunk wholly free when it retires goes back; a
  chunk given back and taken again serves each page once.
- Runs above half a chunk taken from the source and given back to it, aligned; untracked
  runs; a refusing source answered with a null pointer and counted, the heap serving
  freed pages after it.
- The gauge: taken, held and free page by page as single pages, a two-page run and
  untracked pages are taken and freed, past a second chunk, with a run above half a chunk
  left out; the system pages' gauge sees a four-page run held (not under the sanitizers,
  whose pages are `::operator new`).
- Indexes: a chunk below the first is served (the base is set below it); a chunk past the
  32-bit index is given back unread and counted as a refusal.
- Races: a pop whose compare-and-swap runs after a give-back of the chunk its head named
  (a deterministic interleaving) hands out no page of it; four threads allocating and
  freeing hand out no page twice, give chunks back and hold at most two at the end.

Mutations: `mutations.json` (the `chunk_heap` entries; one kept as `survives`, with its
reason).

## allocators_cold_runs_test

`tests/allocators_cold_runs_test.cpp` (decision 0113, its amendment on cold runs), with
256 KiB chunks over a source that writes over what it cools; also under linux-asan and
linux-tsan.

- What is cooled: the runs over the limit that were freed first, neighbors in one call;
  none below 16 KiB, none for a load that stays within the limit. A warm run is taken
  before a cold one, and a cold one before a new chunk. What nobody has used yet is cold.
- Waves of 500 runs cool nothing and give no chunk back from the third on, and a light
  load afterwards lets all go but what always stays; waves over their own limit are cut to
  it.
- A free that cools nothing looks at no other free run, and one that cools looks at a
  batch.
- Another core that takes all it can while runs are being cooled gets none of them, and
  one that frees a chunk's last run then doesn't leave the chunk behind.
- A run that empties the spare or the current chunk costs one pop and one push; so do two
  clients by turns, each alone in its chunk, who change the spare each time.
- 40 random loads of 6,000 steps against a list of what is held: no run is given twice,
  none that somebody has is cooled, no page is lost; the same with four threads.

## allocators_giveback_test

`tests/allocators_giveback_test.cpp` (decision 0113: the default pool's chunks given
back); also under linux-asan (where the pages are `::operator new`, so a chunk given back
too early is a use after free) and linux-tsan. Each `default_pool` case uses a bucket no
other case in the binary uses, so its free lists start empty of it.

- The counted carver over 8 KiB aligned chunks: an empty chunk kept as the spare, the next
  given back while the spare is empty, a spare with a block out again replaced, then
  given back itself; a chunk with a block out never reads empty; the current chunk counts
  one more until the bump moves on.
- The default pool grown over six chunks and emptied: at most the current chunk and a
  spare more than before, every chunk dropped counted as given back, and the system pages'
  gauge's held pages lower by exactly the chunks given back (not under the sanitizers);
  the pool serves again after.
- Remote frees in flight: a thread's blocks freed on another thread wait in its inbox,
  counted out: no chunk goes back and the held count is unchanged until `collect()`, which
  merges them all and gives chunks back. A block an allocation takes from the blocks it
  has just merged is counted out again.
- A current chunk emptied while current is kept; when the bump moves on, with an empty
  spare held, it goes back and its blocks leave the free list.
- Two threads, one allocating and stamping blocks, the other freeing them, while the first
  merges and gives chunks back: no stamp overwritten, at least one chunk given back.
- The pool's stats on a thread of its own at `default_pool::max_bucketed`: a block carved
  counts one `carved` and sets `largest` to the size; the same block taken again from the
  free list counts an allocation and no carve.

Mutations: `mutations.json` (the `giveback` entries).

## allocators_poison_test

`tests/allocators_poison_test.cpp`: what AddressSanitizer sees of the default pool's free
blocks, over the chunked page heap also under linux-asan. In other builds the same cases
show that nothing is hidden.

- A block freed on its own thread is hidden from the first byte to the last, its
  neighbours are not, and it is shown when it is taken again.
- One freed on another thread is hidden but for the two words that its owner reads, then
  wholly once the owner has merged it, and shown when it is taken, also by the allocation
  that merged it.
- 24,000 blocks, every other one freed, so that the pool sorts them by chunk, and taken
  again; then all freed, and the pages of the chunks that went back taken by somebody
  else: none hidden.
- In a child process, a read of a freed block and a second free: both are reported.

Mutations: `mutations.json` (the `poison` entries, on linux-asan).

## allocators_burst_test

`tests/allocators_burst_test.cpp` (decision 0235: what giving a burst back costs), counted
in blocks looked at (`default_pool::chunks().steps`), never in time; also under linux-asan
and linux-tsan. Each `default_pool` case runs on threads of its own.

- The counted carver's count in two parts: a recount asked for once in `count_step` frees
  and at the last, the blocks out right throughout, and a parked block taken again not
  putting the next recount off. Chunks given back from the middle, the end and the front
  of the carver's list, the destructor finding the rest.
- Parked blocks taken by bucket, and gone with their chunk from the middle and the end of
  a bucket's list.
- 100,000 blocks of 64 bytes, 20,000 of six sizes and 1,000 of the two largest, each freed
  in the order taken, reversed, shuffled and strided: at most 1.125 blocks looked at a
  free (2 for the last), at most `max_free_steps` in one, at most two chunks left, and the
  pool's count of its listed blocks equal to a walk's. The code before 0235 looked at 12.6
  a free for the first, shuffled, and 99,000 in one.
- The same for 50,000 blocks freed on another thread and merged in one `collect()`.
- 4,500 and 40,000 blocks of 64, 160, 224, 640, 8192 bytes and the largest, freed on the
  owner and merged, in order and shuffled: at most 6 chunks left of the smaller burst and
  3 of the larger.
- A level load, 400 blocks up and down over 6,000 held, at 300 levels: none looked at. The
  same for 4,000 blocks freed on another thread and merged, 50 times, and, after a burst
  whose chunks are held, for waves of 2,000 once the first has taken parked blocks.
- Waves of 1,000 blocks of 640 bytes, a chunk past the spare: each gives a chunk back, and
  only blocks of the chunks that went back leave the lists.
- One block left in each chunk holds them all; the same load again takes no chunk and
  carves no block, and no block is handed out twice.
- A current chunk with all its blocks parked goes back when the carver moves on.

Mutations: `mutations.json` (the entries whose test is `allocators_burst_test`).

## allocator_family_test

`tests/allocators_family_test.cpp`, also under linux-asan and linux-tsan.

- Every size's bucket.
- The page heap's orders, reuse, alignment, exhaustion, and four threads allocating and
  freeing runs (no page handed out twice); its aligned runs and recycled gaps.
- Arenas' chunks, lone chunks, out of memory, aligned chunks naming their owner, and four
  threads allocating at once (no byte handed out twice, every chunk returned).
- Bucket pools; the default pool's reuse at both bucket paths, a block freed on another
  thread merged by allocation and by `collect()`, a thread's state adopted with its inbox
  by the next thread, allocation in a thread-local destructor after the pool's exit hook,
  and four threads trading blocks.
- The single-instance pool's reuse (run-time and compile-time sizes), growth, failure and
  recovery, natural block alignment (a block taken for a small explicit alignment still
  natural for its size) and realignment, one block at a time through the alignment
  sweep.
- The standard and pmr adapters, over-aligned types included.
- Every allocator against sizes 1 to 40000 at alignments natural, 1 to 64 KiB (each block
  aligned, none overlapping, each freed with its size and alignment, which a recording
  source checks); natural alignment keeping small blocks inside one cache line; the
  compile-time and run-time forms picking the same bucket; `create`/`destroy`.
