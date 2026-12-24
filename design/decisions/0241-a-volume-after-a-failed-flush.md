# 0241: After a failed flush, a volume writes again what it still holds, or says it is lost

- Status: proposed
- Date: 2026-12-24
- Phase: 12m (a defect its guides for `fat` and `exfat` found)
- Governs: `libraries/storage/fat/`, `libraries/storage/exfat/`, `libraries/storage/block/`

## Context

A disk may keep completed writes in a cache of its own until a flush. When a flush fails,
nobody knows which of them it kept, and it may have forgotten the rest: the next flush can
succeed without them. `sync()` of `fat` and `exfat` counted a sector as written once the
device took it, so after a failed flush the next `sync()` asked for a flush alone, and
said "saved" for a file that was lost: 102 of 640 runs of `fat`, 72 of 448 of `exfat`.

What others do (read 2026-12-24):

- Linux reports a failed write-back once to each open file; the next `fsync` succeeds
  unless something new failed. The buffer is clean after the failure, so nothing writes it
  again.
- ext4 (`errors=remount-ro`) and exfat (by default) stop all changes after an error they
  notice; exfat's `fsync` then goes on failing until the volume is unmounted.
- PostgreSQL ends itself when `fsync` fails and starts again from its log, because "the
  second attempt may be reported as successful, when in fact the data has been lost".

## Alternatives

- **Every failure stays until the next mount.** One flag. But the volume often still holds
  every byte in question: a line of a log goes through its cache. It would send the program
  to mount, repair and write again for what one more `sync()` does. It is also less safe.
  A device can go on showing what it lost until its power goes (a file in Linux's page
  cache does). A repair that reads a directory sector there finds it right, and does not
  write it again; after a power cut it is gone. The volume that holds the sector writes it.
- **Say which files are lost.** Needs a list of what each write since the last flush
  belonged to, without a bound. The program knows what it wrote since then.
- **Read back and compare.** The device may show from its cache what it has lost.

## Decision

- **1. What the volume holds, it writes again.** A sector sent to the device stays marked
  "not flushed" until a flush has succeeded, and does not lose its slot before that unless
  it is file data. When a flush fails, those sectors wait to be written again. The call
  fails with `error::io`, and the next `sync()` is a full try, whose success is true.
- **2. What it no longer holds is lost, and that stays.** File data leaves the cache early:
  whole sectors go straight from the caller's memory, and old ones give up their slot. When
  a flush fails after that, the call fails with `error::writes_lost`, and so does every
  later `sync`, `unmount`, `write`, `truncate`, `mkdir`, `remove`, `rename`, `check`,
  `repair`, and `open` that would create or truncate, until the volume is mounted again. Nothing more is
  written, so the disk is as a power cut at that moment leaves it, which mount and repair
  are built for. FAT, bitmap and directories are never lost this way: `sync()` flushes the
  data before it sends any of them.
- **3. Reading goes on** through handles opened before too. A read that needs a slot when
  only unwritten FAT or directory sectors are left fails with `writes_lost`; it never drops
  one and shows the older state.
- **4. A failed write is no loss.** A sector from the cache stays there and is tried again
  (`io`). A run from the caller's memory fails the `write` that asked for it: nobody was
  told that it was saved. Neither file system uses FUA.
- **5. A flush whose answer never came** (an exception or a dropped operation after it was
  asked for) counts as failed at the next `sync()`. One that was never asked for, because
  its first frame was refused, does not.
- **6. The way out is `abandon()`**, `noexcept`: it ends the mount and writes nothing,
  whatever failed. The volume stays marked dirty on the disk, so the next mount asks for a
  repair. Then the program writes again all that it wrote since its last good `sync()`,
  from its own memory. It does not read to find out what is missing. `unmount()` still
  leaves the volume mounted when it fails.
- **7. A handle belongs to its mount.** After `abandon()` or `unmount()` and a new mount of
  the same volume, `read`, `write`, `truncate` and `list` with an old one fail with
  `invalid_argument`: its clusters may be another file's by then.
- **8. A device shared by several volumes** (slices of one disk) flushes for all of them,
  and only the volume that asked hears of a failure. The program tells the others:
  `other_flush_failed()` does to a volume what its own failed flush does.
- **9. A volume mounted read-only** writes and flushes nothing, and has none of this.

## Consequences

- A program that met one bad moment of a disk while it wrote large pieces must now mount
  again, where today it went on and was mostly right. That is the point: nothing told it in
  which runs it was wrong.
- Two more bools in the volume and one in each cached sector, in padding; two bytes in a
  handle, in padding.
- A flush that failed on FAT or directory sectors, and then `abandon()` instead of a
  `sync()` that succeeds, on a device that shows what it lost: the repair believes what it
  reads. Only a device that is reopened or loses its power tells the truth. The READMEs'
  hazards say so.
- `flash` has no flush, and the writes of `sd` and `spi-nor` are durable when they
  complete. `block` has no cache of its own.

## Evidence

- Linux: `Documentation/filesystems/vfs.rst` ("Handling errors during writeback"),
  `lib/errseq.c`, `fs/buffer.c`, `fs/exfat/misc.c` and `fs/exfat/file.c`,
  `Documentation/admin-guide/ext4.rst`, all of the master branch.
- PostgreSQL: `data_sync_retry` in its manual ("Error Handling"), and its wiki's "Fsync
  Errors".
