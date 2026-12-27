# 0232: USB mass storage as a block device

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-23)
- Date: 2026-12-23
- Phase: 13f
- Governs: `libraries/platform/usb/`, `hal/dwc2/`, `hal/xhci/`,
  `platforms/aarch64-kernel/`, `tests/freestanding/driver_options.cpp`

## Context
A USB stick is the medium a board without NVMe or SATA most often has, and a card reader
is one too. Phase 13f asks for it under `io::block_device` (decision 0051), over any
`usb::host_controller` (decision 0070). The device is not trusted: every length, tag, code
and size it sends can be wrong, and it can leave at any packet.

## Alternatives
The transport:

- USB Attached SCSI (UAS): several commands at a time, over streams on USB 3. The faster
  sticks and most disk enclosures have it, and all but a few also have the older
  transport.
- The Bulk-Only Transport: one command at a time, on every stick. QEMU's `usb-storage` is
  it.

When a command breaks off and the device's state is unknown:

- Recover at once, inside the request that failed. The caller waits longer for bad news,
  and a request the caller canceled would go on talking to the device.
- Recover first in the next request. The debt has to be kept across calls.

What happens to the disk's users when the medium changes:

- Measure the new medium and go on. A file system would write one card's tables to
  another.
- End the disk's use until its owner asks for the new medium.

Where the SCSI commands live: a library of their own, shared with Hyper-V's storage driver
(`hal/hyperv`, which has its own small set), or a header of `usb`.

## Decision
- **1. Bulk-Only Transport, one command at a time** (`queue_depth` 1), logical unit 0
  only. `info().units` says how many there are. A second request while one runs is
  `no_buffer_space`, as at any full queue.
- **2. The status decides.** A command has an outcome only if a status of 13 bytes arrived
  with the signature, this command's tag, passed or failed, and a residue no larger than
  what was asked. A read or write moved what both the data stage and the residue say it
  did, and less than all is a failure.
- **3. A halt is cleared once where the transport says so** (after the data stage, and
  once for the status), and is an error of the transport anywhere else.
- **4. The recovery is owed, and done first by the next request.** What makes the debt: a
  command that ended without a valid status, a canceled one, and one over its limit (30 s
  with data, 5 s without). What ends it: a reset recovery that succeeds, `start()`, or
  `detach()`. One that fails fails its request, within the control requests' limits, and
  the next request tries again.
- **5. A medium in use is one medium.** Its use ends with sense data that says there is
  none, that it changed, or that its capacity did. From then on requests throw
  `not_connected`, without going to the bus, until `find_medium()` succeeds. Other unit
  attentions repeat the command, at most four times. **A unit whose INQUIRY says that its
  medium is removable** ends its use for two reasons more: 29h, since a reader that had no
  power may not say that the card is another one; and a command that broke off for a fault
  or its limit, whose lost status may have said so. Before `find_medium()` has succeeded
  29h only repeats the command, so a stick that reports its own start is used at once. A
  request that its caller cancels does not count, though its status is lost too: else one
  reader of a file that stops would end the medium for all. Most sticks call themselves
  removable, and pay one `find_medium()` for a fault; a unit that does not is as before.
  To ask the medium's size and first block again instead was the alternative, and two
  cards of one kind answer the same.
- **6. Any block size from 512 to 4096 bytes, any capacity.** READ CAPACITY(16) and the
  16-byte commands are used only where the 10-byte ones do not reach, since old sticks
  fail them.
- **7. Writes are durable after `flush()`.** The stick may have a cache, and SYNCHRONIZE
  CACHE empties it. A stick that says it does not have the command is taken to have no
  cache, and that is counted (`sync_refused`). A write that fails between two flushes, or
  a medium that goes, leaves the writes since the last flush undefined, as decision 0051
  says. **The disk remembers that a write has completed since the last good flush, and the
  next flush fails, once, when the stick may have lost it.** What says so:
  - A unit attention 29h, whatever its qualifier (S4). 01h is a power-on and 02h to 04h
    are resets, but 00h is all of them in one, and a stick may send it for each. 05h to
    07h, which lose no data, do not come from a stick over this transport. A flush that
    fails without need costs writing again; one that succeeds wrongly costs the data.
  - 2Fh/01h, commands cleared by a power loss notification. The other qualifiers of 2Fh
    are about commands that had not completed.
  - A deferred error (response codes 71h and 73h): an earlier write failed after its good
    status. The command that got it was not carried out, and is repeated, as Linux does
    (S5).
  - A medium that went, or a sense that could not be read (item 5).
  - `detach()` or `start()`. The same object may serve the stick after a port reset, and
    it cannot know whether the stick kept its power, nor whether it is the same one.
  The disk's own reset recovery (item 4) does not count by itself: it ends a command, not
  the cache. On a removable medium the fault before it does, by item 5.
  A stick without the command has no cache to lose. The caching mode page is not read.
- **8. The commands are a header of `usb`** (`scsi.hpp`), with no transport in it, so that
  a second user can move it.
- **9. The disk throws, bring-up does not** (decision 0096): block operations throw as
  every block device's. `start()` and `find_medium()` return codes until the USB core is
  converted.

## Consequences
- A stick works on the Pi 3B and Zero 2 W (DWC2) and on any xHCI machine, with FAT and
  exFAT through `mass_storage_legacy.hpp`. No other image has a byte of it.
- One command at a time costs a stick about three transfers a request. Small requests are
  slow; a file system that asks for one sector at a time shows it most.
- A stick that keeps quiet holds a request for 30 s, since a slow stick can take seconds
  for a write.
- Sticks that need special handling (a wrong capacity, a START STOP UNIT to spin up, a
  configuration to switch to) are not known to the driver.
- Revisit items 1 and 8 when a disk enclosure or a second SCSI transport is wanted, and
  item 7 if a stick is found that refuses the command and loses data.

## Evidence
- S1: USB Mass Storage Class Bulk-Only Transport 1.0 (1999): 5.1 and 5.2 (wrappers), 5.3
  (stages and recovery), 6.3 (a valid and meaningful status), 6.7 (the thirteen cases).
- S2: SCSI Primary Commands 4 (INQUIRY, REQUEST SENSE, MODE SENSE, sense codes) and SCSI
  Block Commands 3 (READ, WRITE, READ CAPACITY, SYNCHRONIZE CACHE).
- S3: QEMU 11.1.4 `hw/usb/dev-storage.c`, `dev-storage-bot.c`, `hw/scsi/scsi-disk.c`.
- S4: T10's list of additional sense codes, `t10.org/lists/asc-num.txt` (2026-12-24).
- S5: Linux `drivers/scsi/scsi_error.c`, `scsi_check_sense()` (master, 2026-12-24).
- `libraries/platform/usb/tests/usb_mass_storage_test.cpp`,
  `hal/dwc2/tests/dwc2_storage_test.cpp`, `hal/xhci/tests/xhci_storage_test.cpp`; the
  `kernel_*storage*_qemu` tests of `platforms/aarch64-kernel`.
