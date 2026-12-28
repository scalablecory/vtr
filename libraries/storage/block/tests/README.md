# block tests

The evidence behind the Verification summary in `../README.md`. The mutations are in
`mutations.json` (`tools/mutate.py --spec libraries/storage/block/tests/mutations.json`).

## block_test

`tests/block_test.cpp`:

- The contract suite (`vtr/io/testing/block_contract.hpp`: geometry, write then read,
  multi-block transfers, reads appending to a lease, writes from a lease whose data
  starts 4 KiB into its storage, every invalid request refused with the lease returned,
  flush, FUA, flushed and FUA data surviving a cut that loses every unflushed write,
  concurrent operations, cancellation before and in flight) on write-back and
  write-through devices, 4096-byte blocks with alignment and a 3-block transfer limit,
  shuffled completions, a device whose cancel does not abort, and a slice.
- Faults: flushed and FUA writes survive power cuts over 64 seeds (a FUA write over an
  unflushed write to the same block included); a flush makes the writes before it
  durable and not those after it; a cut with no faults keeps everything; lost whole;
  torn blocks in every arrangement (new first, old first, new between old, two torn
  blocks in one write) and the `new_prefix` shape; writes larger than the log, and every
  write with no log, lost, kept or torn; two writes to one block landing in either
  order; in-flight writes fail and the device stays off; the cut at the n-th write; bit
  flips; failing ranges (one reaching past 2^64 included) and `fail_next`; a stall with
  cancellation and abandonment; a full queue; the log and the record table full;
  read-only.
- The overwrite mark (`vtr/block/testing/overwrite_mark.hpp`): only the text with zeros
  after it to 64 KiB counts, not an empty disk nor one with a byte set at the last place;
  one that cannot be read whole is none; putting it replaces what was there, survives a
  power cut and asks for no more blocks than the device takes.

The FUA write-back mutation survived until the FUA test overwrote an unflushed block.

## block_power_test

`tests/block_power_test.cpp`, on `block::memory_device`: a flush does not cover a write
that is in flight when it is asked for; a flush that failed loses some of the writes it
covered, and the next one succeeds without them, unless `failed_flush_loses` is off; with
`flush_lies` a flush and a FUA write succeed, and a cut takes what they covered;
without a volatile cache, and with FUA, a cut tears the write on its way and no completed
one. With `torn_blocks_fail()` a torn sector fails its reads, with all of its blocks,
until each is written; a later write in the cache hides that, and a cut that loses the
write shows it.

## block_simple_test, block_refused_test

`tests/block_simple_test.cpp`: `write`, `read` and `flush` over transfer limits,
alignments and odd addresses, with bytes that do not fit, each failure thrown, a full
queue, and a task destroyed on its way, whose request keeps its pages; `slice_of`;
`simulated_disk` through the contract, with 3000 requests at once and 2000 writes that
were not flushed. `tests/block_refused_test.cpp`: with one page of memory the pieces are
smaller, and without any nothing is written.

## block_cuts_test

`tests/block_cuts_test.cpp`: `at_every_cut` passes a right program and finds each flush
that is missing, a write in place and a torn block; it loses writes that were not flushed
in all eight combinations of three; and it passes on what the program throws by itself.
It says no when a program wrote less in a later run, ends one that goes on asking a dead
disk, makes a torn sector unreadable when asked, and takes no program that returns its
failures.

## block_cache_test

`tests/block_cache_test.cpp`, on `vtr/block/sector_cache.hpp`: the slot given up is unused,
clean, data or metadata, the oldest of each, and never one of the three used last; a model
of a step run again after each load gets two and four sectors from a cache of 4 or 16
dirty ones with a load for each, and five from a cache of 4 never. What a flush's answer
makes of a cache's sectors (`flush_state.hpp`): after a failure those that were sent are
dirty again, and writes are lost when file data had left the cache.

## block_image_test

`tests/block_image_test.cpp`: the guide's writer (`examples/write_image.hpp`). When it
returns, the image is on the disk after a power cut. Before that a start finds the old
system, the new one or none, and never a part of one. After a failed flush, a second flush
that succeeds does not bring the lost writes back, and a second `write_image` does. An
image that does not fit, or ends within a block, writes nothing.

## block_run_test

`tests/block_run_test.cpp`, on `vtr/block/sector_run.hpp`: a run's length at the transfer
limit, one byte short of a sector, below one sector, with 4 KiB sectors, and at an address
one alignment step off; a dirty sector at the first, the last and the first place past a
read run, two of them in either order, and none in a write's way; the cached copies after
a write that succeeded and one that failed, with the sectors just before and after it
kept; one request in each direction, and a failure of each told.

## The same contract on the drivers

The contract runs on `uring::block_file` (`uring_block_test`), on `virtio::blk_device`
over its device model (`virtio_blk_test`) and on `nvme::device` over its controller model
(`nvme_test`); `flush_durable` checks durability only on this device, the one fixture
that can cut the power.
