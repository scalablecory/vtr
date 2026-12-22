# 0203: StorVSC: Hyper-V's disks as block devices, and when a write is done

- Status: proposed (the rules that no guest we read has, below, wait for a review)
- Date: 2026-12-22
- Phase: 13g
- Governs: `hal/hyperv/`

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
  and OpenVMM waits for just that before it answers the close.
- **7. A flush always goes to the host,** even if the disk says that it has no cache. A
  forced write uses the disk's own (FUA) if it has one, or else a flush after the write,
  within one request. Either refused is a failure of the request.
- **8. A failed flush is told once.** What it was to make durable may be lost, and a later
  flush does not cover it. The same goes for a disk that says it was reset while writes
  were in its cache: the next flush fails, and so does every other that was asked for
  before that was known.
- **9. A changed disk is the caller's to look at again.** A new size sets `changed()`;
  `open()` reads it. A disk that is gone, or may have been replaced, fails every request
  without asking the host, until `open()`.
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
- **e. A reset with unflushed writes fails the next flush** (item 8). Guests send the
  command again and hear a success. This raises a false alarm if a host reports a reset
  that lost nothing, as a migration might.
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

## Consequences

- A caller that needs its data to survive writes, flushes, and on a failed flush writes
  the same blocks again. The header of `storvsc.hpp` says so.
- One disk whose host storage hangs takes the controller's other disks with it. Disks that
  must not share that fate go on controllers of their own.
- OpenVMM says nothing when it swaps a disk, so the driver cannot tell. Nothing here
  compares identities (INQUIRY page 0x83).
- A host that completes one request twice may cost another its completion: the channel
  takes as many as were asked for. That request times out, which is safe and slow.
- An image pays only if it names the driver. Its error codes are a domain of their own.
- The driver and the simulated host come from one reading of the sources. A real host
  shows first whether rule a or b is too strict: `stats()` and `last_failure()` say what
  it answered.
- Revisit when a real host has run it, or when several cores want subchannels.

## Evidence

- The block contract suite passes on four kinds of disk (`hyperv_storvsc_test`). Its
  failed device is one with a medium error, which returns the lease (i, above).
- `hyperv_storvsc_data_test` has each loss by name: a write never completed, completed
  short, with an error, with sense data; a refused flush; a rescind with writes in flight;
  a disk that shrinks, grows or goes away. The simulated host records a violation if data
  changes or is released while a command that has it is not completed.
- `hyperv_storvsc_fuzz` runs the parsers and the whole driver against a host that says
  anything at any time: 571,346 runs in two minutes on four jobs, no finding.
- `hal/hyperv/tests/storvsc_mutations.json` breaks each rule above that the driver
  enforces, and a named test fails for it.
- The sources read, with their revisions, are in decision 0200's list.
