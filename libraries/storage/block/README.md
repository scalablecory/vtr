# block

Status: experimental (0.1.0). Decision 0051.

Names: target `vtr::block`, include `<vtr/block/...>`, namespace `vtr::block`.

Block devices for the storage area: the simulated device that the block contract, the
file systems and the crash tests run on, with power-loss and corruption injection, and a
window onto part of a device (a partition). The `io::block_device` concept itself, its
geometry and its argument checks are in `async-io` (`vtr/io/block.hpp`,
`vtr/io/concepts.hpp`), and the shared contract suite is
`vtr/io/testing/block_contract.hpp`, so a driver (virtio-blk, the Linux file backend)
does not depend on this library. [USAGE.md](USAGE.md) shows it in use.

Untrusted input: none (the device model holds the test's own data).
Footprint gate: `block_footprint`, `m1_footprint_uefi`.

## Files

- `include/vtr/block/read_write.hpp`: `write(disk, block, bytes)`, `read(disk, block,
  bytes)` and `flush(disk)` for a program that has bytes and any disk: they throw every
  failure, and the disk never has the caller's memory.
- `include/vtr/block/simulated_disk.hpp`: `simulated_disk disk({.blocks = 8})`, the
  simulated device with memory of its own, and no limit on requests or unflushed writes.
- `include/vtr/block/at_every_cut.hpp`: `at_every_cut(before, write, look)`, a program that
  writes to a disk tried against a power cut at each of its writes.
- `include/vtr/block/memory_device.hpp`:
  `block::memory_device<QueueDepth = 8, MaxPending = 64>` over caller memory: the media,
  an optional volatile cache of the same size (reads see it; flush writes it back) and a
  log of unflushed writes. Options: block size, transfer limit, buffer alignment,
  write-back or write-through, read-only, shuffled completions, cancellation that aborts.
  Completions are delivered by `poll()` (an `io::event_source`), never from the call that
  starts an operation.
- `include/vtr/block/slice.hpp`: `block::slice<D>(inner, first, count)`, blocks
  `[first, first + count)` of a device renumbered from 0. A request that leaves the
  window fails as the inner device fails one past its end (`invalid_argument`).
  `slice_of(disk, first, count)` makes one, and throws where the disk is too small.
- `include/vtr/block/sector_cache.hpp`: for a file system's cache of a few sectors, a
  slot's state (`cached_sector`) and which slot to give up for another sector
  (`slot_to_reuse`), so that a step which needs up to four sectors at the same time gets
  them; the places of the sectors that no flush has covered (`take_unflushed`).
- `include/vtr/block/sector_run.hpp`: for a file system with such a cache, `run_sectors`
  (how many sectors one request may move past that cache: the device's limit and
  alignment, a dirty sector in a read's way), `transfer` (the request), `run_written`
  (what a write makes of the cached copies).
- `include/vtr/block/flush_state.hpp`: for a file system with such a cache, what a flush's
  answer means (`flush_state`): after a failure the sectors that were sent wait to be
  written again, or the writes are lost because the cache no longer has them all.
- `include/vtr/block/legacy.hpp`: `block::legacy::memory_device`, the device in the old
  form (every failure a code) for the file systems' tests until 13j's E9.
- `include/vtr/block/testing/overwrite_mark.hpp`: for demos and tests, the text by which
  the owner of a disk says that a demo or a test may overwrite it (`overwrite_mark`),
  looked for with `has_overwrite_mark` and put back with `put_overwrite_mark`. An empty
  disk has no mark, nor has one that was put to use after it was marked. Used by the USB
  stick demos and `examples/storage-demo`.
- `include/vtr/block/testing/fenced_device.hpp`: `fenced_device<D>`, a device that counts
  the requests reaching past a volume's last sector, for a file system's tests and fuzz
  target.
- `include/vtr/block/testing/kept_files.hpp`: for a file system's repair tests, whether
  each file that a damage did not touch survived (`lost_file`), decided from the sound and
  the damaged image and the bytes each file rests on (`kept_file`).
- `include/vtr/block/testing/torn_writes.hpp`: for a file system's tests, power cuts that
  leave a sector part old and part new: during each write of a workload in turn
  (`cut_each_write`), or during its last ones, many times (`tear_writes`).

- `include/vtr/block/testing/failed_flush.hpp`: for a file system's tests, a device whose
  n-th write or flush fails (`failing_device`), and sweeps over the changes that a program
  makes (`saved_is_on_the_disk`, `power_cut_in_the_next_try`, `unmount_fails`,
  `mount_fails`).

### Fault injection

At a power cut (`power_cut(faults)`, or `cut_power_after_writes(n, faults)`: the n-th
write from now is accepted and then power fails while it is in flight) each unflushed
write, completed or in flight, is independently kept whole (`keep`), lost whole
(`lose`), or torn (`tear`); with `reorder` the survivors land in a shuffled order, so a
later write to a block may be overwritten by an earlier one. A torn write lands block by
block, each block old, new or (with `torn_blocks`) part of each: the new bytes before the
old, after them or between them, at any byte, in any number of its blocks
(`tear_shape::any`, the default: the whole of what decision 0051 allows). A narrower
model, at most one block cut a write and new bytes before old
(`tear_shape::new_prefix`), is available. Every choice comes from
the fault's seed. `lose_every_unflushed_write` loses them all, for checking that flushed
data is durable. Writes that a flush covered and FUA writes that completed are never
touched; every other write can be lost or torn, one larger than the log included. Every
operation not yet completed then fails with `io_failure`, and every request fails so until
`power_on()`.

The device promises no more than `io::block_device` does. A flush makes safe the writes
that had completed when it was asked for, not those in flight. A FUA write, or a write
without a volatile cache, is safe once it completes, so a cut can tear the one on its way.
And a flush that fails (`fail_next`) loses some of the writes that it covered, chosen by
`options::seed`: a cut may take them although a later flush succeeds, and until then reads
show them, as with Linux's `fsync`. `options::failed_flush_loses = false` makes a failed
flush one that can be repeated. `options::flush_lies` is a disk that says yes to a flush
and to a FUA write and keeps both in its cache, which no contract allows.

Other faults: `flip_bit(lba, bit)` (silent corruption, in the media and what reads see),
`fail_reads`/`fail_writes(first, count)` (requests touching a range fail; a failed write
changes nothing; a range whose end is past 2^64 reaches the end), `fail_next(n)`, `stall`
(no completions until cleared). `stats()` counts writes kept, lost and torn, destages,
injected failures and cancellations.

## Ownership, cancellation, allocation

The device works on caller memory it does not own (media, cache, log), which must
outlive it. A lease given to an operation is owned by it until terminal completion and
returned in the completion (`io::slot_awaiter`; decision 0011). A request is applied when
it is submitted and completed at a later `poll()`; an awaiter destroyed before that
abandons its slot and the lease is released at completion. Cancellation (with
`cancel_aborts`) completes the operation as `canceled` at the next poll; a canceled
write has still been applied, which the contract allows.

`block::write`, `read` and `flush` never give the disk the caller's memory. The bytes go
through pages of `alloc::pages` that belong to the request until the disk is done, so a
task that is destroyed on its way leaves the disk nothing that has gone.

### Errors

- `write`, `read`: `invalid_argument` for bytes that are no whole blocks of the disk, with
  nothing written; `io_failure` (`not_connected`) for a disk without a block, as a slot is
  before a card was looked for; `out_of_space` (`no_buffer_space`) without memory for one
  block, or when the disk's queue is full; `state_conflict` (`unsupported`) for a disk
  that wants buffers at multiples of more than a page; and what the disk throws. After a
  throw any of the blocks may be written, and one or more in part.
- `flush`: what the disk throws. Any write since the last good flush may then be lost.
- `slice_of`: `invalid_argument` (`out_of_range`).
- `simulated_disk`: `invalid_argument` for a size that is none, `std::bad_alloc`. Its
  requests end with the value `no_buffer_space` when memory is gone.
- `at_every_cut`: what the program throws while the power is there, what the look throws,
  `invalid_argument` for no tries. A cut's own failures stay inside. It panics when one of
  them waits for anything else than the disk. A program that returns its failures in place
  of throwing them does not compile.

## Limits and frames

- `write` and `read`: one request at a time, of at most 64 KiB and what the disk takes;
  one buffer for the call, no larger than the bytes. Without memory it is halved, down to
  a block. A frame for each call.
- `simulated_disk` grows with its requests and its unflushed writes, and never writes back
  by itself. The device below it has fixed sizes:
- `QueueDepth` operations in flight (`no_buffer_space` past it).
- `MaxPending` unflushed writes recorded, and the log's size in blocks: when either is
  full the device writes every unflushed write back first, as a cache may at any time.
  A write larger than the whole log (any write, with no log) stays unflushed with the
  cache holding its data; a later write over it writes it back first, with the older ones
  that share a block with it.
- No allocation; no coroutine frames of its own, but one for each `transfer`
  (`sector_run.hpp`), which the caller's frame may hold.

## Not supported

Discard (TRIM), write zeroes, zoned devices, multiple queues, latency models (every
request takes one `poll()`), and media errors that appear by themselves (only the faults
the test injects).

## Verification

- `block_test`: the block contract suite (`vtr/io/testing/block_contract.hpp`) and every
  fault of the device. The same contract runs on the file, virtio, NVMe and SD drivers.
- `block_simple_test` (13 cases): the calls in one line, `slice_of`, `simulated_disk`.
- `block_cuts_test` (11 cases): `at_every_cut` passes a right program and finds each flush
  that is missing, a write in place and a torn block, and says when it tried nothing.
- `block_refused_test` (1 case): the calls in one line with one page of memory, and none.
- `block_power_test` (6 cases): what the contract does not promise is not kept.
- `block_cache_test` and `block_run_test`: the parts for a file system's cache.
- `block_image_test` (3 cases): the guide's writer of a system image.
- Per-test evidence: `tests/README.md`; mutation specs, each killed by the test it names:
  `tests/mutations.json`.

## Benchmarks

`block_bench`: a 4 KiB read and an unflushed 4 KiB write (with its log copy) through
submit, `poll()` and resume; a power cut replaying 64 unflushed writes. No numbers are
recorded yet; they go here, with the machine and its load, when `block_bench` is first
run on a quiet machine.

`block::write` against a request with a lease of the same bytes, on the simulated device,
in instructions (`tools/perf/insn.py build/linux-clang/vtr/block/block_bench`, which no
load changes):

| | with a lease | `block::write` |
|---|---|---|
| 4 KiB | 1057 | 1836 |
| 64 KiB | 6817 | 13356 |

At 64 KiB all but 370 of the difference is the copy.
