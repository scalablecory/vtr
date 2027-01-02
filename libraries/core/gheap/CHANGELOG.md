# Changelog: gheap

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Without memory the program ends, with the bytes asked for (decision 0295): `allocate`
  and `reallocate` never return null, `store_stats::refusals` is gone, and an alignment
  that is no power of two panics.
- Experimental: `block_page<Sync, Hardening>` (decision 0205 items 3, 4 and 8), a page of
  equal blocks its owner allocates from and any heap frees to, with the single-core and
  unhardened shapes held to hand-written size by `gheap_page_footprint`.
- `heap` over a `segment_store`: size classes to half a segment, large blocks in runs of
  their own, `reallocate`, frees without a size, bounded `collect()`, a panic for each
  misuse the hardened policy finds; held to hand-written size by `gheap_heap_footprint`.
- `system_heap`: a heap a thread, taken over after its exit, or a heap a CPU.
- Page keys are SipHash-2-4 under a 128-bit seed (`random::key`), and every way to give up
  a block makes the same checks; a free with the size looks its page up once.
- `give_back()`: all the memory that can go back, now. `system_heap::owns()`: whether any
  address is the heap's own. `before_fork()` and `after_fork()`, for a program with
  threads.
- A thread whose first call is called back by the C library, as behind `malloc`, keeps one
  heap.
- A pointer behind a page's last block panics whichever heap frees it, and `owns()` stays
  fast for foreign addresses however many segments came and went.
- A request of up to 2 KiB finds its class in a table, and a free calls nothing unless the
  segment map has to search: a pair of calls takes a third fewer instructions.
- A thread whose request the cache serves does not wait while the provider takes back
  another thread's memory: the store holds its lock across no call of the provider's but
  the map's.
- `gheap_fuzz`: any order of calls, against a model of the blocks that are out.
- `collect()` and `segment_store::purge()` answer with a `more` in place of a `bool`:
  `now`, `later` or `none`. A `false` could be given with segments not looked at and with
  memory still in the cache, so an idle loop that stopped at it kept both. It takes 4
  bytes more per heap on 32-bit targets, 0 on 64-bit.
- A heap keeps at most as many free pages in segments still in use as it uses, or
  `store_options::heap_free_bytes` (8 MiB): with nine of ten large blocks freed, 129 MiB
  resident and not 326. A load that swings raises its bound, after some rounds that cost
  page faults. Nothing of it is compiled over a provider that never takes pages back.
- A usage guide, `USAGE.md`, and its examples, whose tests compare what they print:
  `gheap_example` (rewritten: a notebook with a bug), `gheap_cache`, `gheap_threads`,
  `gheap_system`, `gheap_misuse` (beside glibc's `malloc`) and `gheap_note_test`. The
  old example of one page alone is gone: `gheap_page_test` covers what it showed.
- `footprint()`: the bytes that the heap has from the system now, in one number.
  `heap_over<Pages, Entropy>`: a heap over a program's own pages and entropy in one line
  (decision 0256 items 24 and 25), and `pages_in<Memory>`, an array as those pages.
  Windows has a ready-made heap (`gheap-windows`), and the tests run there.
- A request that the provider refuses is refused only once the heap has given back the
  free memory that it kept for later. And a program that allocates large blocks alone
  gives back what has waited, as one of small blocks did.
- Known hazard (README): "Pages of your own must join what comes back"
- Known hazards (README): Not every misuse is found; Most blocks freed is not most memory
  back; The first swings of a load cost page faults; A free block's bytes give its page's
  key away; Remote frees wait for the owner; Not safe from an interrupt handler; A memory
  target breaks huge pages.
