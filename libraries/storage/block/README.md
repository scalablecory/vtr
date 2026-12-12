# block

Status: experimental (0.1.0). Decision 0051 (proposed).

Block devices for the storage area: the simulated device that the block contract, the
file systems and the crash tests run on, with power-loss and corruption injection, and a
window onto part of a device (a partition). The `io::block_device` concept itself, its
geometry and its argument checks are in `async-io` (`vtr/io/block.hpp`,
`vtr/io/concepts.hpp`), and the shared contract suite is
`vtr/io/testing/block_contract.hpp`, so a driver (virtio-blk, the Linux file backend)
does not depend on this library.

- `vtr/block/memory_device.hpp`: `block::memory_device<QueueDepth = 8, MaxPending = 64>`
  over caller memory: the media, an optional volatile cache of the same size (reads see
  it; flush writes it back) and a log of unflushed writes. Options: block size, transfer
  limit, buffer alignment, write-back or write-through, read-only, shuffled completions,
  cancellation that aborts. Completions are delivered by `poll()` (an
  `io::event_source`), never from the call that starts an operation.
- `vtr/block/slice.hpp`: `block::slice<D>(inner, first, count)`, blocks
  `[first, first + count)` of a device renumbered from 0. A request that leaves the
  window fails as the inner device fails one past its end (`invalid_argument`).

Example: `examples/block_example.cpp` (a flushed block survives a power cut; an
unflushed one is whatever the fault chose).

Untrusted input: none (the device model holds the test's own data)
Footprint gate: `block_footprint`, `m1_footprint_uefi`

## Fault injection

At a power cut (`power_cut(faults)`, or `cut_power_after_writes(n, faults)`: the n-th
write from now is accepted and then power fails while it is in flight) each unflushed
write, completed or in flight, is independently kept whole (`keep`), lost whole
(`lose`), or torn (`tear`); with `reorder` the survivors land in a shuffled order, so a
later write to a block may be overwritten by an earlier one. A torn write lands block by
block, each block old, new or (with `torn_blocks`) part of each: the new bytes before the
old, after them or between them, at any byte, in any number of its blocks
(`tear_shape::any`, the default: the whole of what decision 0051 allows). The narrower
model this device had before the storage review, at most one block cut a write and new
bytes before old (`tear_shape::new_prefix`), stays available. Every choice comes from
the fault's seed. `lose_every_unflushed_write` loses them all, for checking that flushed
data is durable. Flushed writes and FUA writes are never touched; every unflushed write
can be lost or torn, one larger than the log included. Every operation not yet
completed then fails with `io_failure`, and every request fails so until `power_on()`.

Other faults: `flip_bit(lba, bit)` (silent corruption, in the media and what reads see),
`fail_reads`/`fail_writes(first, count)` (requests touching a range fail; a failed write
changes nothing; a range whose end is past 2^64 reaches the end), `fail_next(n)`, `stall` (no completions until cleared). `stats()`
counts writes kept, lost and torn, destages, injected failures and cancellations.

## Ownership and lifetime

The device works on caller memory it does not own (media, cache, log), which must
outlive it. A lease given to an operation is owned by it until terminal completion and
returned in the completion (`io::slot_awaiter`; decision 0011). A request is applied when
it is submitted and completed at a later `poll()`; an awaiter destroyed before that
abandons its slot and the lease is released at completion. Cancellation (with
`cancel_aborts`) completes the operation as `canceled` at the next poll; a canceled
write has still been applied, which the contract allows.

## Limits and frames

- `QueueDepth` operations in flight (`no_buffer_space` past it).
- `MaxPending` unflushed writes recorded, and the log's size in blocks: when either is
  full the device writes every unflushed write back first, as a cache may at any time.
  A write larger than the whole log (any write, with no log) stays unflushed with the
  cache holding its data; a later write over it writes the unflushed writes back first.
- No allocation; no coroutine frames of its own.

## Not supported

Discard (TRIM), write zeroes, zoned devices, multiple queues, latency models (every
request takes one `poll()`), and media errors that appear by themselves (only the faults
the test injects).

## Verification

- `block_test`: the contract suite (`vtr/io/testing/block_contract.hpp`: geometry,
  write then read, multi-block transfers, reads appending to a lease, writes from a
  lease whose data starts 4 KiB into its storage, every invalid request refused with the
  lease returned, flush, FUA, flushed and FUA data surviving a cut that loses every
  unflushed write, concurrent operations, cancellation before and in flight) on
  write-back and write-through devices, 4096-byte blocks with alignment and a 3-block
  transfer limit, shuffled completions, a device whose cancel does not abort, and a
  slice. Faults: flushed and FUA writes survive power cuts over 64 seeds (a FUA write
  over an unflushed write to the same block included); a flush makes the writes before
  it durable and not those after it; a cut with no faults keeps everything; lost whole;
  torn blocks in every arrangement (new first, old first, new between old, two torn
  blocks in one write) and the `new_prefix` shape; writes larger than the log, and every
  write with no log, lost, kept or torn; two writes to one block landing in either
  order; in-flight writes fail and the device stays off; the cut at the n-th write; bit
  flips; failing ranges (one reaching past 2^64 included) and `fail_next`; a stall with
  cancellation and abandonment; a full queue; the log and the record table full;
  read-only.
- The same contract runs on `uring::block_file` (`uring_block_test`), on
  `virtio::blk_device` over its device model (`virtio_blk_test`) and on `nvme::device`
  over its controller model (`nvme_test`); `flush_durable` checks durability only on
  this device, the one fixture that can cut the power.
- Mutations (`tools/mutate.py`): dropping the write-back of unflushed writes before a
  FUA write is killed (it survived until the FUA test overwrote an unflushed block).
  After the storage review (P12S-7, P12S-8, P12S-9, P12S-33), each killed: a flush
  without the write-back, a write from `storage()` instead of `bytes()`, a failing range
  computed as `first + count`, a write larger than the log written through, a later
  write over such a write without the write-back first, and every torn block cut
  new-first.

## Benchmarks

`block_bench`: a 4 KiB read and an unflushed 4 KiB write (with its log copy) through
submit, `poll()` and resume; a power cut replaying 64 unflushed writes. Not yet measured (the machine was shared with other sessions' builds).
