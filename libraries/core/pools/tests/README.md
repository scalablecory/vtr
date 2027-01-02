# pools tests

The evidence behind the Verification summary in `../README.md`. The mutations are in
`mutations.json` (`tools/mutate.py --spec libraries/core/pools/tests/mutations.json`).

## pools_test

`tests/pools_test.cpp` (15 cases): the program's end at an empty pool, with its message;
reuse and accounting, `in_use()` included;
leases moving without double release; double, foreign and misaligned releases and a buffer
size of 0 panic. In a Debug build a buffer that was used is lent with 0xdd in all of it,
and no address of the free list; in others the case checks that the old bytes are there.

## pools_object_test

`tests/pools_object_test.cpp` (8 cases): the object pool constant-initialized, built with
its arguments, growing past a slab and giving slabs back with one spare, slots aligned, a
pool at its allocator's limit (an empty handle, then served), handles destroying and
moving, a throwing constructor's slot given back, and a pool destroyed with objects live
panics.

## pools_paged_test

`tests/pools_paged_test.cpp` (31 cases):

- A pool with static storage constant-initialized.
- `can_lend()` of a fixed pool, full and not, and of a growing one before its first slab
  and with every buffer lent.
- Growth past the first slab and give-back with one spare (a spare taken again as the
  current slab, a spare the destructor gives back) over the hosted pages, a span provider
  and a counting allocator.
- A buffer that comes back to a full pool is the next one out, leaves the current slab
  current, and goes home when another comes or when it was the last. In random order, for
  slabs of 32 buffers, 4 and 1 and with the pool emptied again and again: no buffer is out
  twice, the counts agree with a plain set, and an idle pool holds two slabs at most.
- Each stride's slab size, a run holding exactly its buffers, and records that do not
  overlap; the web host's small pools used and emptied keep one slab; large buffers as
  slabs of their own; a record given back on another thread.
- A Debug build overwrites a buffer that comes back, in the current slab and in others.
- A limit's refusal (slab, large run) and recovery; an allocator without memory ends the
  program.
- Leases through `buffer_pool&` detached and released as the arena does; double, foreign,
  misaligned and out-of-range releases panic.