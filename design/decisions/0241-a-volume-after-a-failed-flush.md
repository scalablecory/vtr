# 0241: After a failed flush, a volume writes again what it still holds, or says it is lost

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-24)
- Date: 2026-12-24
- Phase: 12m (a defect its guides for `fat` and `exfat` found)
- Governs: `libraries/storage/fat/`, `libraries/storage/exfat/`, `libraries/storage/block/`,
  `libraries/storage/drive/`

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
  every byte in question: a line of a log goes through its cache. It would send the
  program to mount, repair and write again for what one more `sync()` does. **It is also
  less safe**, because a device can go on showing what it lost until its power goes (a
  file in Linux's page cache does). After a rename whose first flush failed, a repair sees
  both names, deletes the old one, and does not write the new one again, because it reads
  as right. A power cut then leaves neither name, for a file that was synced long before.
  The volume that still holds the new name's sector writes it.
- **Say which files are lost.** Needs a list of what each write since the last flush
  belonged to, without a bound. The program knows what it wrote since then.
- **Read back and compare.** The device may show from its cache what it has lost.

## Decision

- **1. What the volume holds, it writes again.** A sector sent to the device stays marked
  "not flushed" until a flush has succeeded, and does not lose its slot before that unless
  it is file data. When a flush fails, those sectors wait to be written again. The call
  fails with `error::io`, and the next `sync()` is a full try, whose success is true. It
  starts with the data again, also when the flush that failed was a later one: a FAT or
  directory sector never goes out before what it names is safe. With the smallest cache
  (four sectors) a long run of failures fills it, and every change then fails with `io`.
  Nothing has to be freed: each change that needs a slot is a try to sync, so the first
  that comes after the device has recovered goes through.
- **2. What it no longer holds is lost, and that stays.** File data leaves the cache
  early: whole sectors go straight from the caller's memory, and old ones give up their
  slot. When a flush fails after that, the call fails with `error::writes_lost`, and so
  does every later `sync`, `unmount`, `write`, `truncate`, `mkdir`, `remove`, `rename`,
  `check`, `repair`, and `open` that would create or truncate, until the volume is mounted
  again. Nothing more is written, so the disk is as a power cut at that moment leaves it,
  which mount and repair are built for. FAT, bitmap and directories are never lost this
  way: `sync()` flushes the data before it sends any of them. A device that says it
  forgets no completed write (`volatile_cache` false) has nothing to lose, and gives `io`.
- **3. Reading goes on** through handles opened before too. A read that needs a slot when
  only unwritten FAT or directory sectors are left fails with `writes_lost`; it never
  drops one and shows the older state.
- **4. A failed write is no loss.** A sector from the cache stays there and is tried again
  (`io`). A run from the caller's memory fails the `write` that asked for it: nobody was
  told that it was saved. Neither file system uses FUA.
- **5. A flush whose answer never came** (an exception or a dropped operation after it was
  asked for) counts as failed at the next `sync()`. One that was never asked for, because
  its first frame was refused, does not.
- **6. The way out is `abandon()`**, `noexcept`: it ends the mount and writes nothing,
  whatever failed. The volume is still marked dirty on the disk, so the next mount asks
  for a repair; only after an `unmount()` that failed at its last step (item 7) may the
  disk call it clean, and then rightly. Then the program writes again all that it wrote
  since its last good `sync()`, from its own memory. It does not read to find out what is
  missing. `unmount()` still leaves the volume mounted when it fails.
- **7. While a volume takes writes, "dirty" is known to be on the disk.** `unmount()`
  clears the mark last. From the moment it starts to, changes and `repair` fail with
  `read_only`, whether that step then succeeds or not: everything else is safe, and the
  program unmounts again or abandons. `mount()` sets the mark. When the flush of that
  fails, so does the mount, but the device may show the mark that it lost, and the next
  mount then reads "dirty". So a repair writes and flushes the mark itself before it
  changes anything, unless this mount has done so.
- **8. A handle belongs to its mount.** After `abandon()` or `unmount()`, also when the
  same volume is mounted again, `read`, `write`, `truncate` and `next` with an old one
  fail with `invalid_argument`: its clusters may be another file's by then. The number
  that tells has two bytes, so after 65,536 mounts of one volume object a handle fits
  again. `sync` and every change on a volume that is not mounted fail with
  `invalid_argument` too.
- **9. A device shared by several volumes** (slices of one disk) flushes for all of them,
  and only the volume that asked hears of a failure. The program tells the others:
  `other_flush_failed()` does to a volume what its own failed flush does. A slice could
  pass it on by itself: not now. A slice knows its device and not the other slices, so the
  device would need a count of its failed flushes that each volume compares (Linux's
  `errseq_t`), in every device or in a wrapper that every shared one goes through.
- **10. A volume mounted read-only** writes and flushes nothing, and has none of this. One
  whose first block is lost is only ever mounted so, by the copy of that block, and
  `repair_from_copies()` refuses it: nothing on a disk proves that it is still this
  volume's.
- **11. Who abandons after `io` can still save the metadata.** The volume names the
  sectors that it sent and that no flush covered (`take_unsafe()`), until its next mount.
  When it is mounted again, `write_again()` reads each and makes it one to be written, and
  `sync()` writes them: from then on the disk holds what it shows, and the repair rests on
  that. It is `sync()` and no loop of the caller's, since the order counts here too: one
  that wrote a FAT sector and its twin without a flush between lost both to one cut, and
  with them a file that nobody had touched (2 of 4,320 tries). `drive` keeps the list, not
  the volume, until it was sent, a format begins or the medium is another one: a mount for
  reading in between would forget it. Only a call that writes sends it, and only over a
  device that knows its medium. The search over power cuts had found the reason for all of
  this: a removed file came back, since the second try read that it was gone. The
  alternative, `sync()` on the old volume, would send sectors from memory to a card that
  may have been exchanged since. So would a list over a device that cannot tell.

## Consequences

- A program that met one bad moment of a disk while it wrote large pieces must now mount
  again, where today it went on and was mostly right. That is the point: nothing told it
  in which runs it was wrong.
- A volume is 8 bytes larger on a 64-bit target. A cached sector and a handle keep their
  sizes: what they gained was padding. No operation needs more frames than before but
  `mount` of `exfat` (128 bytes) and `unmount` of `fat` (32), with Clang. An image grows by
  3,360 bytes of `.text` with `fat` on three devices (`storage_demo_uefi`, x86-64), and by
  4,096 with both file systems (`kernel_xhci_storage_demo`, aarch64).
- **After a failed flush, anything that is read may be gone, file contents included, until
  the device is reopened or loses its power.** The device may show what it lost. So a
  repair after `abandon()` believes a directory sector that is not there; and a program
  that keeps two copies and takes the newer one at its start may take the lost one, and
  write over the only good one. There is no cure in a volume that did not write those
  bytes: it cannot tell, and neither can a program that keeps such copies in files. A
  program that owns its blocks can write what it read once more to the same block
  (`block`'s guide). What cures it for a program's own data is to write again what it
  holds, or what it has read, before it relies on it. The guides' hazards say so.
- `flash` has no flush, and the writes of `sd` and `spi-nor` are durable when they
  complete. `block` has no cache of its own.

## Evidence

- Linux: `Documentation/filesystems/vfs.rst` ("Handling errors during writeback"),
  `lib/errseq.c`, `fs/buffer.c`, `fs/exfat/misc.c` and `fs/exfat/file.c`,
  `Documentation/admin-guide/ext4.rst`, all of the master branch.
- PostgreSQL: `data_sync_retry` in its manual ("Error Handling"), and its wiki's "Fsync
  Errors".
