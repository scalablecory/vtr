# 0203: StorVSC: Hyper-V's disks as block devices, and when a write is done

- Status: auto-accepted (rules a to h, below, were reviewed and accepted by the PC's lead
  on 2026-12-22; rule i, on the block contract, waited for the owner; all of it
  implemented before the owner could accept it, 2026-12-23: rule i in `hal/hyperv`'s
  README, "Ownership, cancellation, allocation")
- Date: 2026-12-22
- Phase: 13g
- Governs: `examples/web-app/`, `hal/hyperv/`

## Context

A Generation 2 virtual machine has its disks on a synthetic SCSI controller, which is one
VMBus channel (decision 0201). Its packets carry SCSI commands and their results. SCSI is
T10's (SPC, SBC); nothing specifies the packets. The driver has to be an
`io::block_device`, which a file system or a log trusts with its data: what it calls
written must be written. The host is untrusted, and no Hyper-V host is at hand, so where
the sources differ the driver must work with each.

## Alternatives

- **Retrying what failed in the driver**, as Linux and FreeBSD do in the layers above
  theirs. A write whose completion was lost may still be carried out, after the retry and
  after a later write to the same blocks. A caller that sees the failure can decide; one
  that sees a late success cannot.
- **Waiting for ever for a completion**, as Linux does ("the host guarantees to respond").
  A wait without a bound is not allowed here.
- **Resetting the bus or the unit after a timeout.** OpenVMM answers a reset and does
  nothing, so its answer would prove nothing.
- **Copying small transfers into a bounce buffer.** No host asks for it, and every other
  guest hands over the pages.
- **Several channels** (subchannels). A single core has no use for them.

## Decision

- **1. A controller and its disks are two classes.** `storvsc` has the channel, its 64
  request slots, and `poll()`, which alone reads the channel. `storvsc_disk` is one unit
  behind it and the block device. Disks share the slots and the ring.
- **2. Nothing is copied.** A packet lists the pages of the caller's lease as one range.
  The lease stays with the controller until the host has completed the request or closed
  the channel, whatever the caller was told meanwhile.
- **3. A request succeeds only if every part of the answer says so:** the adapter's
  status is exactly 1, the disk's is 0, the packet's own is 0, and the bytes transferred
  are the bytes asked for.
- **4. The driver sends a command again only where the host said that it was not carried
  out,** a unit attention, and at most eight times. Each sending has a number of its own,
  so a completion that comes twice is not taken for the next sending's.
- **5. Everything else that fails is the caller's to repeat.** A write that failed may be
  on the disk in whole, in part or not at all. Writing the same blocks again is right
  then: it puts the same bytes in the same place, and by item 6 nothing older can land on
  top of them.
- **6. A request that times out fails the whole controller,** for every disk, until
  `stop()` has closed the channel. The host may still carry out what it has not completed,
  and OpenVMM waits for just that before it answers the close. A timeout that the host
  itself reports (adapter status 0x09 or 0x0b) is different: it fails that request alone.
  This **assumes that the host has finished with a command it reports so.** No source says
  it: FreeBSD's comment is "the backend has timed this out", and it repeats the command at
  once; Linux does nothing special. Failing the controller would not help, as `stop()`
  waits for what the host has not completed, and this it has.
- **7. A flush always goes to the host,** even if the disk says that it has no cache. A
  forced write uses the disk's own (FUA) if it has one, or else a flush after the write,
  within one request. Either refused is a failure of the request.
- **8. A flush answers only for writes it can know of, and a loss is told once.** What a
  failed flush was to make durable may be lost, and a later flush does not cover it.
  Writes completed but not yet flushed are lost as well, as far as the driver can tell,
  when it no longer knows that this is the same disk with the same cache:
  - the disk says that it was reset;
  - the disk is gone or may be another (item 9), whoever hears it, `open()` included;
  - the disk is opened in a new life of the controller, whatever ended the last one.

  An orderly `stop()` counts too. The next channel may lead to another disk, or to a host
  that has restarted, and a flush on it says nothing of the old one's cache. A caller that
  flushed first, as `stop()` asks, loses nothing by this; one that did not has to hear it.

  The next flush fails, and so does every other that was asked for before the loss was
  known. The loss counts as told only by a `flush()` that someone waited for, and that was
  asked for after the last of the lost writes was completed. A write that was sent before
  such a change and completed after it is lost too, as it may have been carried out
  before. A forced write that needs a flush fails if this happened to its own data, and
  says nothing of the others.
- **9. A changed disk is the caller's to look at again.** A new size sets `changed()`;
  `open()` reads it. A disk that is gone, or may have been replaced, fails every request
  without asking the host, until an `open()` succeeds. If `open()` hears of it between its
  own questions it asks them all again, eight times at most, so that no size of one disk
  goes with the cache of another.
- **10. Exhaustion is a value, at once:** no slot, no room in the ring, a disk that says
  "busy". The one exception is the flush that follows a write (item 7), which waits for
  room in the ring, as its write is already done.
- **11. What the host says of itself is checked:** versions 6.0 and 5.1, proposed in that
  order; a transfer limit of whole pages, at most 256 KiB; blocks of a power of two that
  fit in one transfer. Answers are parsed from private copies.

### Rules that no guest we read has

Each is about what the driver makes of the host's answers. What it sends is what Linux and
FreeBSD send, but for one thing: they send no flush to a disk without a cache (item 7).

- **a. The packet's own status must be a success too.** Linux only logs it. A host that
  set it beside a good result would fail every request here;
  `stats().contradictory` counts these.
- **b. An adapter status of 0 ("pending") is a failure.** Hyper-V's own firmware takes it
  for a success.
- **c. A request has a time limit,** 180 s unless configured, and at most a quarter more.
  Linux has the same number and starts again when it is reached. FreeBSD's is 60 s.
- **d. One late request fails all the controller's disks** (item 6).
- **e. A reset, a replaced disk or a new channel with unflushed writes fails the next
  flush** (item 8). After a reset, guests send the command again and hear a success. This
  raises a false alarm if a host reports a reset that lost nothing, as a migration might,
  and when the same disk comes back with its cache whole.
- **f. "Medium may have changed" and "inquiry data has changed" take the disk away** until
  `open()` (item 9). Linux goes on using it.
- **g. "Recovered error" is a failure.** Linux takes it for a success.
- **h. "Aborted command" is the caller's to repeat.** Linux sends it again itself.

One clause of the block contract holds only in part:

- **i. A lease does not always come back with the failure.** `block_device` says that a
  throw releases the lease. After a timeout, a rescind or a corrupt ring the host may
  still read or write that memory, so it stays with the controller until the completion
  comes or `stop()` has closed the channel. Handing it back would let a late read
  overwrite whatever used the memory next.

### What ends each promise

Each end is one that the simulated host brings about, in a case of `hal/hyperv`'s StorVSC
tests.

| Promise | Ended by | The case |
|---|---|---|
| A completed write is durable after the next flush | a reset | "a disk reset with writes in its cache fails the next flush, once" |
| | another disk in its place | "writes unflushed when a request hears of another disk fail the next flush" |
| | the disk taken away | "writes unflushed when the disk was taken away fail the next flush once it is back" |
| | a stop | "writes unflushed at a stop() fail the next flush, though the stop was orderly" |
| | a rescind | "writes unflushed at a rescind fail the next flush on the new channel" |
| | a request timed out | "writes unflushed at a timeout fail the next flush after the restart" |
| The size that `open()` read | a disk that shrank or grew | "a disk that shrinks fails what lies past its end, and says that it changed" |
| An open disk takes requests | the disk gone, a new life of the controller | "a disk takes requests only once it is open, and again after each start" |
| A failure gives the lease back | a host that may still have it (i, above) | "a stop gives up on what the host does not complete, and gets its data back" |

### Where hosts differ

"Hyper-V" is what the guests' code and comments say of it. The simulated host can do both.

| What | Hyper-V | OpenVMM |
|---|---|---|
| Version 6.2 | accepted (Linux) | refused; 6.0 is its newest |
| Bytes transferred, of a command that failed | not to be relied on (Linux) | 0 |
| MODE SENSE | fails for some pages (Linux) | answers the caching page |
| A size that changed | unit attention | unit attention, once |
| A disk that was swapped | unit attention (Linux handles several) | nothing |
| Requests in flight at a close | not known | waited for |

### On a real host

Windows build 26300, a Ryzen 9 5950X, a Generation 2 VM with one core, 2026-12-22, by
`hyperv_devices_demo`:

- Version 6.0, at most 262144 bytes to a request. The boot disk (a VHDX) and one added
  later (64 MiB, fixed) have blocks of 512 bytes, a cache, and no forced writes of their
  own.
- A flush with nothing written succeeds. On the added disk a write, a forced write, a
  flush and a read back succeed. Rules a and b refused nothing there.
- The driver matches completions by our transaction id. The host repeats it for the
  set-up's steps, for reads, writes and flushes, and for the questions asked of a disk.
- A disk added and removed shows in the list of units. A command to the one removed fails
  with host status 0xc0000001, adapter status 0x20 and disk status 0, and the disk is
  then `not_connected`. The other disk is not affected.
- A disk made larger while it was attached (64 to 128 MiB): the host sends no word of its
  own, and answers the next command with a unit attention, 6/2A/09, "capacity data has
  changed" (host status 0xc0000001, adapter status 0x84, disk status 2). The driver sent
  the read again and set `changed()`, within a second of the change as the demo reads once
  a second, and `open()` found the new size (2026-12-23). A disk that nobody uses says
  nothing: a user that must know of it reads a block now and then.
- A DVD drive without a disc is listed with the disks, and `open()` refuses it by name.
- Hyper-V refused to change the file of an attached disk, and to attach a file marked
  read-only. So a disk is replaced there by removing it and adding another, which `open()`
  takes, and a write-protected disk was not seen.
- Not seen: a disk that is swapped in place, a failing one, one without a cache, a
  migration, adapter status 0x09 or 0x0b.

## Consequences

- A caller that needs its data to survive writes, flushes, and on a failed flush writes
  the same blocks again. The header of `storvsc.hpp` says so.
- One disk whose host storage hangs takes the controller's other disks with it. Disks that
  must not share that fate go on controllers of their own.
- OpenVMM says nothing when it swaps a disk, so the driver cannot tell, and a flush then
  answers for writes on the old one. A host that says only "reported LUNs data has
  changed" (3F/0E) sets `changed()` and no more, as adding another disk may say the same.
  Nothing here compares identities (INQUIRY page 0x83). For the same reason `open()` does
  not say that the disk is another when it heard so: only unflushed writes are told of.
- A host that completes one request twice may cost another its completion: the channel
  takes as many as were asked for. That request times out, which is safe and slow.
- An image pays only if it names the driver. Its error codes are a domain of their own.
- The driver and the simulated host come from one reading of the sources. Where a real
  host differs, `stats()` and `last_failure()` say what it answered. One that refuses the
  flush of a disk without a cache (item 7) would fail every flush there.
- Revisit when a real host shows what is listed above as not seen, or when several cores
  want subchannels.

## Evidence

- The block contract suite passes on four kinds of disk (`hyperv_storvsc_test`). Its
  failed device is one with a medium error, which returns the lease (i, above).
- `hyperv_storvsc_data_test` has each loss by name: a write never completed, completed
  short, with an error, with sense data; a refused flush; a rescind with writes in flight;
  a disk that shrinks, grows or goes away. The simulated host records a violation if data
  changes or is released while a command that has it is not completed.
- `hyperv_storvsc_loss_test` has each way to lose unflushed writes, and each way that the
  report of it could be lost (item 8).
- `hyperv_storvsc_fuzz` runs the parsers and the whole driver against a host that says
  anything at any time, and swaps disks. While the host has not lied, a flush that answers
  for a write of another disk or another life is a finding: 681,680 runs in two and a half
  minutes on four jobs, none.
- `hal/hyperv/tests/storvsc_mutations.json` breaks each rule above that the driver
  enforces, and a named test fails for it.
- The sources read, with their revisions, are in decision 0200's list.
