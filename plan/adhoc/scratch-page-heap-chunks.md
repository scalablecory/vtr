# Scratch: 12g "Pools draw pages on demand" (b), the system page heap grows by chunks

Worker plan (removed before the report). Decision 0113 items 3 to 5.

1. `chunk_page_heap<Sync, Source, ChunkBytes>` in a new header beside `pages.hpp`:
   chunks aligned to their size, header page (used-page count, side table), page indexes
   relative to a base fixed at the first install (a window of the 32-bit index around the
   first chunk), a bump word `chunk_first + offset` (offset >= 1, 0 = no chunk).
   - Growth: pop, fresh from the current chunk, else lock: retry pop and fresh, take a
     chunk, carve the request, exchange the bump (only the lock holder installs, so an
     exchange is the compare-and-swap of 0040 item 3 with no loser), recycle the old tail.
   - Runs above half a chunk and untracked memory above half a chunk: the source directly.
   - Free: decrement the chunk's used count, then push; a decrement to zero tries a
     give-back under the lock: take every order's stack (one RMW each, tag bumped), count
     the chunk's pages found (and the spare's); all found and the spare all found: drop the
     chunk's runs, push the rest back as chains, give the chunk; all found and no valid
     spare: it becomes the spare.
   - The race: a pop that read a head before the take-all reads a link in a chunk that may
     have gone back; its CAS fails (tag), so the read is harmless while the memory stays
     mapped: hosted give-back is madvise + a reuse list, never munmap of a chunk.
   - Test: threads popping/freeing one chunk's pages while another frees the rest
     (give-back racing pops), under TSan; checks no page handed out twice and every page
     back at the end.
2. Hooks `take_system_chunks` / `give_system_chunks` (pages.hpp declares); uefi-common
   runtime defines over `platform::memory()`; allocators-hosted over mmap; `cmake/` links
   allocators-hosted's hooks object into every hosted executable (`_vtr_link_common`).
3. `VTR_ALLOC_PAGE_CHUNK_BYTES` (default 2 MiB; Cortex-M and RV32 toolchains 0) in the
   config name and symbol. Chunk 0 keeps `page_heap` and `install_system_pages` until (c).
4. Sanitizer switch: one line in `pages.hpp`; 0113 F3 records it.
5. Platforms: remove `heap_bytes`, setup's carve; small `memory()` users to `alloc::pages`.
6. memory_demo checks growth; tests, mutations, footprint diffs, QEMU runs, gates.
