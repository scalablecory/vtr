# 0051: Block devices and the storage model

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-17)
- Date: 2026-12-11
- Phase: 12
- Governs: `examples/storage-demo/`, `examples/web-app/`, `hal/linux/uring/`, `hal/nvme/`,
  `hal/virtio/`, `hal/windows/ioring/`, `libraries/io/async-io/`,
  `libraries/storage/block/`, `libraries/storage/exfat/`, `libraries/storage/fat/`,
  `libraries/storage/partition/`

## Context
Phase 12 adds `block`, virtio-blk, `nvme`, `partition`, `fat` and `exfat`, with power-loss
and corruption fault injection. `async-io` reserved a `block_device` concept in phase 1
(decision 0011) with only `read_blocks`, `write_blocks` and `block_size`; it said nothing
about durability, ordering, transfer limits, alignment or queue depth, which are what a
filesystem's crash behaviour rests on. CLAUDE.md requires every I/O abstraction to have a
Linux, a no-OS and a simulated implementation passing one contract suite, and strict
pay-for-use (architecture: "direct hardware without storage" carries no filesystem, driver,
queue or cache). The architecture (storage section) asks for separate `block` and `flash`
capabilities, explicit flush and ordering semantics, caller-owned buffers, bounded
caching, and power-loss tests, and warns not to claim transactional durability for a
non-journaled format.

What the three backends actually promise:
- **io_uring on a file or block device** (Linux): `IORING_OP_READ`/`WRITE` at an offset,
  `RWF_DSYNC` per write (Linux's FUA), `IORING_OP_FSYNC` with `IORING_FSYNC_DATASYNC`.
  Without `O_DIRECT` the page cache absorbs writes; with it, buffers, offsets and lengths
  must be aligned (`STATX_DIOALIGN`). A short transfer is possible and means an error.
  The kernel can cancel a request, after which a write's range is unspecified.
- **virtio-blk** (VIRTIO 1.2 5.2): requests of a header, data and a status byte; sectors
  are always 512 bytes in the header and in `capacity`, whatever `blk_size` says;
  `VIRTIO_BLK_F_FLUSH` means a volatile write cache and a flush command, its absence a
  write-through device; there is no FUA bit and no abort of a submitted request;
  completions may come in any order.
- **NVMe**: FUA per command, Flush, AWUPF atomicity, Abort that may fail; completions in
  any order.
- None orders two writes in flight, and none guarantees an unflushed write survives power
  loss, whole or at all, before or after another unflushed write.

## Alternatives
1. **Byte-addressed stream** (`pread`/`pwrite` style, any offset and length). Hides
   alignment by copying through bounce buffers in every backend; read-modify-write of a
   partial block is a hidden torn-write hazard. Rejected.
2. **Block concept with count and lease, explicit flush and FUA, explicit limits in a
   geometry, and no ordering** (what the hardware offers). The filesystem orders by
   awaiting completions and issuing flushes. Chosen.
3. **Ordered writes or barriers in the contract** (Linux's old barrier model). Every
   backend would have to drain its queue around each barrier; the cost falls on every
   user, including ones that need no order. Rejected: a caller that needs order awaits.
4. **Scatter/gather requests** (several leases per request). virtio and NVMe can take
   them; the lease model makes a request own one buffer. Deferred: one lease per request,
   `max_transfer_blocks` bounds it; a later `read_blocks_gather` can be added as a
   refinement concept as `gather_write_stream` was.

Where the pieces live:
- A. Concept and contract suite in `async-io` (`vtr/io/concepts.hpp`,
  `vtr/io/testing/block_contract.hpp`), beside the stream, datagram and packet ones, so
  backends depend only on `async-io`; the simulated device, the partition view and the
  helpers in a new portable `block` library. Chosen.
- B. Everything in `block`. uring and virtio would depend on a storage library to
  implement a contract; the reserved concept would move out of `async-io`. Rejected.

Area: the storage libraries (`block`, `partition`, `fat`, later `exfat`) form a new area
`libraries/storage/` (decision 0024's pattern), rather than going into `io/` (the generic
I/O contracts and executor) or a filesystem-specific area. Drivers stay in `hal/`:
virtio-blk in `hal/virtio` beside virtio-net (one virtio component, its transport shared;
a separate header that a composition not using it never includes, so it costs nothing),
NVMe in `hal/nvme`, the Linux file backend in `hal/linux/uring` (it is ring operations).

## Decision
**The concept** (`io::block_device`, async-io):
- **1.** `geometry()` returns `block_geometry`: `block_size` (a power of two, at least 512),
  `block_count`, `max_transfer_blocks` (at least 1), `buffer_alignment` (a power of two:
  the address the data must start at), `queue_depth` (operations that can be in flight
  at once), `read_only`, `volatile_cache` (whether completed writes can be lost before a
  flush), `native_fua` (whether FUA costs a flush or not).
- **2.** `read_blocks(lba, count, lease, token)`: appends `count * block_size` bytes to the
  lease's active region. `write_blocks(lba, lease, token, option)`: writes the active
  region, a whole number of blocks. Status is the byte count, all or nothing: a short
  transfer is `io_failure`. Range, size, count, alignment and transfer-limit violations
  fail with `invalid_argument` before anything reaches the device, the lease returned
  unchanged; a write to a read-only device fails with `unsupported`; a full queue with
  `no_buffer_space` (at once, as `op_table` does: callers that issue one request at a
  time never see it); a device or media error with `io_failure`.
- **3.** `flush(token)`: every write that completed before the flush was issued is durable when
  it completes. `block_write::fua`: this write is durable when it completes (a backend
  without native FUA issues the write and then a flush, which is stronger).
- **4.** Ordering: none between operations in flight. A read issued after a write completed
  returns that write's data, flushed or not. Overlapping operations in flight at once
  have an unspecified outcome.
- **5.** Durability: after power loss, a completed write that was neither flushed nor FUA may be
  absent, present, or present in part (whole blocks of it, in any subset), and a block
  being written may be torn (part old, part new); unflushed writes may land in any
  order. Flushed and FUA writes are present. Atomicity below a block is not promised.
- **6.** Cancellation: best effort. A cancelled operation completes with `canceled` or with its
  real result; a cancelled write leaves its range unspecified, as a failed one does. A
  backend that cannot abort (virtio-blk) completes the operation when the device does.
  The operation owns the lease until terminal completion (decision 0011), so abandoning
  an awaiter never frees memory the device still writes.
- **7.** Ownership of buffers by the in-flight operation (op_table slots), completions from
  `poll()` of the backend or its event source, never inline from the starting call.

**8. Contract suite** `vtr/io/testing/block_contract.hpp`, run on the simulated device
(`block::memory_device`), the Linux file backend (`uring::block_file`, buffered and
`O_DIRECT`), virtio-blk against its simulated device and on QEMU, and NVMe when it lands.

**9. Simulated device and fault injection** (`block::memory_device`): RAM over caller
storage, completions from `poll()`, a modelled volatile cache of bounded unflushed writes
(each with its data), and injection of: power loss with a seeded choice per unflushed
write of kept, lost or torn (a prefix of whole blocks, and optionally one block cut
mid-way), landing in a shuffled order; a power cut at the n-th write; bit flips in the
media; read and write errors on chosen ranges; a device that stops completing. The
outcome model is the durability rule above, so a filesystem tested against it is tested
against what the contract allows, not against a friendlier device.

Amended after the storage review (P12S-33, 2026-12-11): the model as first built was a
subset of the rule (a torn block was always new bytes before old, at most one a write,
and a write larger than the log went straight to the media, so it could not be lost).
Now a torn write lands block by block, each block old, new, or part of each with the new
bytes before, after or between old ones, in any number of its blocks; every unflushed
write can be kept, lost or torn whatever its size. The narrower tear survives as an
option (`tear_shape::new_prefix`).

**10. Storage libraries are generic over the concept, sans-heap and bounded**: partition
tables parse from byte spans with an async reader over the concept; FAT keeps a fixed
sector cache in caller memory and orders its writes with completions and flushes (its
README states what survives power loss; FAT has no journal and no transactional claim is
made).

## Consequences
- Filesystems carry their own ordering (awaits and flushes); the contract never pays for
  barriers.
- A torn block is a legal outcome on every backend; FAT and exFAT must tolerate one in
  any unflushed write. NVMe's AWUPF could narrow this later for NVMe-only consumers.
- One lease per request: large transfers are split by the caller at
  `max_transfer_blocks`. Revisit with scatter/gather when NVMe's PRP lists land.
- The reserved two-argument `read_blocks` changed shape; it had no implementation.
- Written as 0050 and renumbered 0051 at the merge with main, where 0046 to 0050 were
  taken (0050: the kernel-image platform).

## Amendment: the NVMe driver (2026-12-11)

Proposed; decided by Claude under the delegation. `hal/nvme` drives one namespace over
one polled I/O queue pair, reaching the controller through a small `nvme::registers`
concept (32-bit register access and turning the controller's bus mastering on and off)
so a simulated controller can stand in for BAR0.
- **Stopping a controller that will not stop.** virtio-blk panics when the device does
  not reset, since its buffers may still be written. NVMe's disable (CC.EN 0, CSTS.RDY
  0) can likewise never finish; instead of a panic the driver then turns off the
  function's bus mastering (`stop_dma`), which the PCI fabric enforces whatever the
  controller does, and only after that returns the buffers in flight. It does so on
  every stop, not only after a timeout, so a controller that reports RDY 0 falsely
  cannot write a returned buffer either. Rejected: panicking (a dead disk would take the
  image down), or keeping the buffers forever (a leak per stuck request).
- **Completions are matched by tag and generation** in the 16-bit command identifier,
  as `op_table` matches its slots, so a repeated or forged completion cannot complete a
  later command that reused the tag; the submission-queue head pointer is taken only
  when it lies between the old head and the tail.
- **One queue pair, polled, no Abort** for now: the contract needs no more, and the
  per-core pairs, MSI-X and Abort are recorded in the README as not supported. Native
  FUA (bit 30) is used, so `native_fua` is true; without a volatile write cache a flush
  completes without a command.
- On QEMU the driver runs inside `storage_demo_uefi` on x86-64 (KVM) and AArch64 (TCG,
  `virt` has PCI), beside virtio-blk.

## Amendment (2026-12-11): exFAT

Proposed; decided by Claude under the delegation. `exfat` follows `fat`'s model (a fixed
sector cache in caller memory, writes in three flushed groups: data, then allocation, then
directories), with these choices where exFAT differs:
- **The allocation bitmap is the allocation state**, written in the allocation group with
  the FAT; freeing (remove, shrinking truncate) waits for the directory change to be
  durable, as FAT's does. FAT entries of freed clusters are left as they are (the bitmap
  decides; a chain is only followed as far as its data length).
- **NoFatChain first.** A file whose clusters are consecutive has no chain; it becomes one
  (its FAT entries written in the allocation group, before the set drops the flag) when
  it cannot grow in place. Alternative rejected: always chaining (every file pays FAT
  writes and a walk per access).
- **Entry sets never cross a sector boundary when they fit in one**, so an update is one
  sector write. A torn sector still invalidates the set being changed (its checksum), so
  the README states that loss for the file being changed; it is not avoidable without
  copying sets (a sync per update), rejected as too costly.
- **rename writes the new set, syncs, then deletes the old (and syncs)**: a cut leaves
  one name or both (reported as duplicates), never neither. The alternative order can lose
  the file.
- **A growing directory's set is copied, not updated in place** (new copy synced, old
  deleted and synced): in place, a torn sector would lose the directory and its subtree,
  which the crash sweep showed (a synced file vanished). Two syncs per directory growth.
- **The up-case table is held as the list of characters it changes**, in caller memory
  (874 for mkfs.exfat's table; `upcase_room` 2,048, 8 KiB), not as a 128 KiB array. A
  table that does not fit fails the mount with `unsupported`. `format` writes a small
  table (ASCII and Latin-1).
- **Growing truncate moves only the data length**; the bytes past the valid data length
  read as zeros, so no clusters are written.

## Evidence
- VIRTIO 1.2 (2022-07-01) section 5.2: request layout, `capacity` in 512-byte sectors,
  `VIRTIO_BLK_F_FLUSH` and the cache mode (5.2.5: "the cache will be in writeback mode
  after reset if and only if VIRTIO_BLK_F_FLUSH is negotiated"), no FUA.
- NVM Express Base 2.0: FUA, Flush, AWUN/AWUPF.
- io_uring_enter(2) and statx(2) (`STATX_DIOALIGN`, Linux 6.1), RWF_DSYNC (pwritev2(2)).
- Microsoft FAT specification (2005-08-30): no journal; the volume dirty flag in FAT[1].
- Microsoft exFAT File System Specification (2019): VolumeFlags and PercentInUse outside
  the boot checksum (3.4), the allocation bitmap (7.1), the compressed up-case table
  (7.2.5), SetChecksum (6.3.3), NoFatChain (7.6.2), ValidDataLength (7.6.5).
