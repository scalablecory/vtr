# 0218: Raw flash: what a flash device promises

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-23)
- Date: 2026-12-22
- Phase: 13f
- Governs: `libraries/storage/flash/`, `libraries/storage/spi-nor/`, `hal/sifive/`

## Context
Phase 13f asks for SPI NOR flash, and then for a filesystem that survives power loss on
it. Three devices are to stand behind one contract: memory with power cuts, SPI NOR on
QEMU's emulated flash, and the RP2350's flash through its QMI. `io::block_device` does not
describe them: a block is overwritten in place, and flash must be erased first, in larger
pieces than it is programmed in.

What the three have in common, and where they differ. The letters are the sources under
Evidence; "assumed" marks what no source read here says.

| | Memory | SPI NOR | RP2350 |
|---|---|---|---|
| Program unit | set by the test | 1 byte (W1); 16 on a part with ECC (E) | 256 through the boot ROM (R1); the fitted part's through direct mode |
| One program operation | any | up to a page of 256 bytes; more wraps to the page's start and overwrites (W1) | whole pages, split by the boot ROM (R1) |
| Erase sizes | set by the test | 4, 32 and 64 KiB, and the whole part (W2); others by the SFDP table | 4 KiB, and 64 KiB where the part has it (R1) |
| Times, typical and most | set by the test | page 0.4 and 3 ms; 4 KiB 45 and 400 ms; 64 KiB 150 and 2,000 ms (W2) | the fitted part's |
| Programming a unit twice | detected | the part is specified for erased locations only (W1). With ECC it turns the unit's ECC off, or is a Program Error, by the ECC mode (E). That others clear more bits: assumed | the fitted part's |
| A read while busy | as item 6 says | ignored, but for a read of the status (W5) | a bus fault for DMA, the debugger and the other core (R2) |

This is settled when all three pass one suite. The memory device and the suite come first,
SPI NOR second; the RP2350's is an open item, so until then the record is a proposal.

## Alternatives
- **`io::block_device` with an erase before each write.** Every write costs an erase of 4
  KiB or more, and a power cut loses the neighbours of what was written. Rejected.
- **A list of erase sizes in the contract.** Each user would choose among them, and no
  user planned here needs to. The driver knows which is quickest for a range. Rejected
  for one unit (item 2).
- **Programming a unit twice allowed, with a flag that says so.** A user that relies on it
  works on some parts only (E). Rejected; a flag can be added when something needs it.
- **Verify after every program and erase in the contract.** It doubles the bus time, and a
  filesystem that checks its own data pays twice. Rejected (item 5 says what success
  means).
- **Erase suspend, so that a read need not wait.** Each part has its own limits on it, and
  a power cut while suspended may corrupt the page, sector or block (W3). Rejected for
  now; it fits behind the same contract.
- **The concept in `async-io`, beside `block_device`.** Every user of async-io would see a
  concept for a few. Rejected for a library of its own.

## Decision
- **1. A concept, `flash::device`,** in libraries/storage/flash, with `geometry()`,
  `read(offset, bytes, lease, token)`, `program(offset, lease, token)` and
  `erase(offset, bytes, token)`. Offsets and sizes are 64-bit bytes from the start of the
  device. The operations are awaitables. What drives them is the driver's to say: a task
  over an SPI controller and a timer, or an object that is polled.
- **2. The geometry is three numbers:** the capacity, the program unit and the erase unit.
  Units are powers of two, the program unit divides the erase unit, and the erase unit is
  the same over the whole device.
  - A read takes any range. A program takes a range of whole program units, an erase of
    whole erase units. Anything else is `invalid_argument` before the device sees it.
  - There is no largest transfer: a driver whose controller has one splits.
  - The driver splits a program at its part's pages, and may erase with any larger size
    the part has where the range allows it.
  - A part whose smallest erase size is not uniform is refused as `unsupported`.
  - That the SFDP tables do not say whether a part has ECC is assumed, so its larger
    program unit is the user's configuration of the driver. The driver's README names what
    happens without it: two programs that share 16 bytes turn their error correction off,
    or fail with a Program Error (E).
- **3. An erased byte reads 0xFF, and each program unit is programmed at most once between
  erases.** Programming it again leaves it unspecified. The memory device reports it, so a
  user's tests find it. Reading 0xFF does not prove that a range is erased: only a
  completed erase does (item 5).
- **4. Leases are owned until the terminal completion** (decision 0119): `read` appends to
  the lease and `program` writes its active region. Every completion returns the lease,
  but for a driver whose DMA cannot be shown to have stopped, which keeps it (decision
  0215 item 4). A program's bytes are out of the lease once the bus has moved them; it is
  still held until the part is done.
- **5. What is on the flash afterwards:**
  - A completed program or erase is durable. There is no flush.
  - One that did not complete (a power cut, a cancellation, any failure) leaves its own
    range unspecified and nothing else changed. Unspecified means any value for each byte,
    and not the same one at each read, until an erase of that range completes.
  - "Nothing else changed" is assumed. The one text found on a power cut, for a suspended
    operation, says that the whole page, sector or block may be corrupted (W3). So the
    memory device takes from the test how far a cut reaches: the operation's own range
    (the default), or the rest of each program page or erase unit that it touched. A
    filesystem in this tree must pass with the wider damage too.
  - Success means that the part reported itself done, and no failure in the ways it has to
    report one, not that the cells hold the data. A user that must know reads it back.
- **6. One operation at a time on the part.** Operations in flight have no order between
  them, so some must not be in flight together:
  - an erase, with anything that touches its erase units: it changes all of them;
  - a program, with a read or a program that overlaps its byte range. A log can so be read
    while its next page is written.

  A piece is one page or one erase command. Operations take turns by the piece, in the
  order they asked, so a read submitted during a program or an erase waits for the pieces
  asked for before it. Any number may wait: they are linked through their own frames, and
  no queue has a depth (decision 0124).
  - Where the image runs from the same flash, no instruction may be fetched from it from
    the command until the part is done (R2). That is the driver's business and not the
    contract's: its code for that time runs from RAM, with the other core parked and
    interrupts held off or served from RAM. It then holds its core for up to one piece,
    and the driver's README states the time.
- **7. Every wait has a bound,** from the times the part's SFDP table gives, or a default
  that the driver documents. When it expires the operation throws `io_failure`
  (`timed_out`) and its range is unspecified. The part may still be working, so:
  - the driver sends it no other command than a status read, and operations submitted or
    queued meanwhile throw the same;
  - once the part is ready again, the driver works again, with nothing asked of its user;
  - a new driver on a part that is busy waits for it within a bound, then refuses. It does
    not reset the part: a reset during a program or an erase may corrupt data (W4).
- **8. Cancellation** completes a waiting operation as `canceled` with nothing sent. One in
  progress stops between pieces: the piece the part is working on is waited for, and the
  range is unspecified, even where all of it was done. For a read, the lease comes back
  with what it held. An operation whose awaiter is destroyed is abandoned: its range is
  unspecified, and the next operation first waits for the part.
- **9. Values and throws** follow decision 0096 as `io::block_device` does. Values: the
  bytes moved, `canceled`, and `no_buffer_space` for memory that ran out, at once. Throws:
  `invalid_argument` for misuse, `io_failure` for the device, `state_conflict`
  (`read_only`) for a part or range that is protected against writing. A driver looks for
  that protection when it opens the part, because a protected part does not execute a
  program or an erase (W1, W2). W names no flag that would say so; Micron's parts have one
  (L1), and a driver reports it as the same `read_only`.
- **10. A driver is two layers.** What a part's tables say, which bytes a command is, how a
  range is split and what a status means are functions without I/O, tested and fuzzed
  alone. The driver that joins them to a bus comes on top.

## What each promise is, what ends it, and its test
| Promise | Ended by | Test |
|---|---|---|
| A lease is the driver's | the terminal completion | suite, over every operation, failed and canceled ones too |
| A unit may be programmed | its first program, complete or not | suite; the memory device reports a second |
| A range is erased | the first program in it, or an erase that is cut | suite, with power cuts |
| A range is unspecified | a completed erase | suite: reads differ until then |
| The part is busy | its status, or the bound | spi-nor on its model: late, and never |
| A part past its bound gets no command | its status turning ready | spi-nor on its model |
| Completed work survives a cut | an erase or a program of that range; in the wider mode, a cut one in the same page or erase unit | suite, a cut at every step, in the default mode; the memory device's own tests for the wider mode |

A suite case that needs a cut or a stalled part asks the fixture for it, so a device that
cannot do it (QEMU's never reports busy) is reported as not tested there, not as passed.

## Consequences
- A filesystem written on this works on any of the three without knowing the part.
- One erase unit hides that 64 KiB erases are quicker for each byte (W2: 150 ms, against
  16 times 45 ms). A user that erases whole ranges still gets them, through item 2.
- A read may wait for a sector erase, up to 400 ms on W's part. A user that cannot wait
  needs erase suspend, or a second part.
- A filesystem keeps what it has completed out of a page it programs again, to survive the
  wider damage. The geometry does not name the page; it is a fourth number if a filesystem
  needs it.
- The concept may move beside `io::block_device` later, if the owners of async-io want it
  there.

## To verify on hardware
- How far a cut erase or program reaches (item 5).
- The RP2350's times, and that its second core and its interrupts keep out of the flash.

## Evidence
Sections and pages as printed.
- **W**, Winbond W25Q128JV, revision I, 2021-08-23. **W1:** 8.2.13, Page Program, page 36.
  **W2:** Sector Erase, page 38, and the AC characteristics, page 65. **W3:** Erase/Program
  Suspend, page 42: "The data within the page, sector or block that was being suspended may
  become corrupted". **W4:** Enable Reset and Reset Device, page 59. **W5:** chapter 8,
  Instructions, page 21.
- **E**, Infineon's S25FS256T supplement, 002-33642, 2021-07-22, pages 2 and 3: ECC over
  16-byte units; a second program without an erase turns it off, or with 2-bit detection
  results in a Program Error.
- **R**, RP2350 datasheet, release 9. **R1:** 5.4.8.9, `flash_op`: 4,096-byte erases,
  256-byte programs, D8h where `FLASH_DEVINFO` allows it. **R2:** `flash_range_erase`,
  5.4.8.10: an access to the flash during the operation returns a bus fault.
- **L**, Linux's `drivers/mtd/spi-nor/`, read on 2026-12-22 as a reference for behaviour.
  **L1:** `micron_st_nor_ready`: the flag status register's program, erase and protection
  bits, sticky until cleared, with the write enable latch still set.
- `research/drivers-13f.md`, "SPI NOR flash (JEDEC SFDP) on QEMU's emulated flash".
- `platforms/rp2350-gpsdo-hat/link.ld`: that image is executed in place.
- Not read: Macronix's and ISSI's datasheets, and the full SEMPER one.
