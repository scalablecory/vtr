# 0219: SDIO: what a card's functions and their bus promise

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-23)
- Date: 2026-12-23
- Phase: 13f
- Governs: `libraries/storage/sdio/`, `libraries/storage/sd/`, `hal/sdhci/`

## Context
Phase 13f asks for the SDIO bus and function protocol. Its first user is the Wi-Fi chip of
the Pi 3B and Zero 2 W (13k item 19), on the BCM2835's Arasan controller. Letters are the
sources under Evidence; "assumed" marks what no source read here says.

What the chip needs from the bus:

| Need | Source |
|---|---|
| Functions 1 (the chip's internal bus) and 2 (frames), with blocks of 64 and 512 bytes; at most 32 for function 0 | C1, for the CYW43439. That the 43438 is the same: assumed, and L3 uses the same 64 and 512 |
| Both kinds of CMD53: a fixed address for frames read from function 2, a counting one for the rest | L4 |
| Single registers by CMD52, in function 0's vendor range too (F0h to FFh) | S6, L3 |
| A wait of up to 3 s for function 2 to become ready | L3 |
| The interrupt in band, on DAT1: these boards wire no other | research 13k, 1.1 |
| 25 MHz and 4 bits (12.5 MB/s) is above what the 43438's radio can carry; 50 MHz is not needed to start | C1 for the modes; the comparison is Claude's |

What the controller gives:

| | Source |
|---|---|
| 32-bit register access only; blocks of up to 1,024 bytes | B1, B2 |
| A card interrupt flag (bit 8), with its mask and enable | B3 |
| The flag cannot be cleared by writing it. It follows the card, and clearing its status enable drops it | H1, H2 for the standard. B3 marks the bit RW: that Arasan's behaves as the standard says is assumed, and L1 treats it so |
| A block whose size is not a multiple of 4: the last word's spare bytes are ignored | H3. For the Arasan: assumed |
| A data timeout counted in SD clocks, 2^27 of them at the setting we use: 5.4 s at 25 MHz | H4, L2 |

`sd::host_controller` runs one request at a time and has no card interrupt. `hal/sdhci`
refuses a block size that is not a multiple of 4.

A card does not answer a command that came with a CRC error, nor one that is illegal; it
says so in the answer to the next command (S9). So silence has three causes that look
alike: the card is gone, the command came damaged and was not carried out, or the answer
was lost after the card had acted.

## Alternatives
- **SDIO inside `sd::card`.** Every memory-card image would carry it. Rejected for headers
  and a class of its own.
- **The card interrupt in `sd::host_controller`.** Every controller and simulated host
  would have to have it. Rejected for a second concept that refines the first.
- **A callback for each function, as Linux has.** The handler would have to start
  coroutines. Rejected for an awaitable.
- **A card that does not answer once is lost.** One disturbed bit on CMD52 would take the
  network down until a restart. Rejected for asking the card first (item 6).
- **CMD52 while a CMD53 runs, suspend and resume, read wait, interrupts between blocks.**
  Each is optional for a card (S5), and each needs a second request in the controller.
  Rejected; a transfer is at most 21 ms at 25 MHz and 4 bits (511 blocks of 512).
- **Endless transfers (a block count of 0).** S4 recommends a known count. Rejected.

## Decision
- **1. Two layers.** The arguments of CMD5, 52 and 53, the flags of R5, the CCCR, the FBR
  and the walk through a CIS are functions without I/O, tested and fuzzed alone. A bus
  over a controller and a timer comes on top, and hands out functions 1 to 7. Both are a
  component of their own, `libraries/storage/sdio`, which uses `sd`'s requests and
  controller concept.
- **2. The controller side is opt-in.** `sdhci::host` takes a compile-time option, off by
  default; an image with a memory card stays byte for byte as it is (a footprint diff
  shows it). The option adds the card interrupt, any block size from 1 to 512, and item 5.
  It is a marker around the register bus (`sdio_slot`), not a second template parameter,
  which would change the symbol names of every memory card's host.
- **3. Starting the bus:** reset the I/O side by CMD52 (CMD0 does not: S3), CMD0, CMD5
  with 0, then CMD5 with the voltage until the card is ready, for at most 1 s (S1), CMD3,
  CMD7. Then the CCCR, the bus width together with the card's pull-up on DAT3 off (needed
  before any CMD53: S5), and each function's CIS.
  - A combo card's memory is left alone. Default speed only, at most 25 MHz.
  - A card is refused as `unsupported` with no I/O function, no 3.3 V, or a mandatory
    tuple missing: CISTPL_MANFID in the card's chain, CISTPL_FUNCID and CISTPL_FUNCE in a
    function's (table 16-2). A function whose chain is empty is not there (6.12), and the
    start goes on. A card that names no clock gets that of its speed class.
  - Item 6's question needs a selected card. Before CMD7 the whole start is tried again
    instead, at most 3 times in all; a card that was left between CMD3 and CMD7 takes
    neither CMD52 nor CMD5, so it is selected first.
- **4. A transfer** is a function, an address, a fixed or counting mode and a lease.
  - The bus splits it: whole blocks, up to 511 in a command, where the card can (SMB); the
    rest in byte mode, up to 512 or the function's own largest size (S7). It moves exactly
    the bytes asked for. It never pads: reading more could empty a FIFO.
  - Counting past the function's 17-bit space is `invalid_argument`. Any other boundary,
    as the chip's 32 KiB window, is the class driver's.
  - A function's block size is set once, at most 512 and at most what its CIS says.
- **5. R5's flags are not all about this command.**
  - COM_CRC_ERROR and ILLEGAL_COMMAND report the command before (S2, clear condition B).
    They are counted and stop nothing: this command's data still comes.
  - ERROR, FUNCTION_NUMBER and OUT_OF_RANGE fail the operation. With an invalid block
    size the card sends no data (S7), so the controller must not wait for any: it stops
    the data stage as soon as it sees one of the three.
  - ERROR may be about the function's previous command (S7). So a write that succeeded
    was taken by the card without a CRC error; that the function carried it out shows in
    the next operation on that function at the earliest.
- **6. After a command without an answer, or an answer with a CRC error, the bus asks the
  card.** It resets the controller's lines and sends one CMD52, at most 3 times: a read of
  the CCCR's first register, which has no effect; after a CMD53, the write to I/O Abort for
  its function, the one CMD52 a card must take while a transfer may still run (S5), and
  harmless when none does.
  - **None answered:** the card is lost (item 9).
  - **The first is answered, with COM_CRC_ERROR:** the card had refused the command, and
    has not carried it out (S9). The bus repeats it, whatever it is, a FIFO's too: at most
    2 repeats of one command, then `io_failure`.
  - **The first is answered, with ILLEGAL_COMMAND:** not carried out either, and it would
    not be the next time: `io_failure`.
  - **Anything else:** without the flag the command may have been carried out, or may never
    have reached the card. When a later question is the first one answered, its flag speaks
    of the question before it, so it says nothing of the command. The bus repeats only what
    is safe to do twice: its own reads and writes in function 0's fixed registers and the
    CIS. An access to a function, or to the vendor range, fails as `io_failure`, its effect
    unknown; the card stays usable. **A FIFO read or write is never repeated on a guess.**
  - After a transfer that failed for any other cause (a data CRC error, no data, a data
    timeout) the lines are reset and the function is stopped by I/O Abort in the same way,
    and the operation fails; it is never repeated. The bytes of a failed operation are
    unspecified.
- **7. One operation at a time; others take turns,** in the order they asked, linked
  through their own frames, with no depth (as decision 0218 item 6). The turn ends only
  after item 6. Several operations that belong together (the chip's window, then the
  access) are the class driver's to keep together.
- **8. Cancellation.** A waiting operation ends as `canceled` with nothing sent. One in
  progress stops between commands, because a host may not stop inside a written block
  (S4). A command is bounded by item 10, so a cancellation is too.
- **9. A lost card** is one that answered none of item 6's questions. Every operation and
  every wait then throws `io_failure` (`not_connected`), until the bus is started again.
  Function objects from before throw `state_conflict` (`closed`): the new card may be
  another one.
- **10. Every wait has a bound:**

  | Wait | Bound | Then |
  |---|---|---|
  | CMD5 ready | 1 s (S1) | start fails |
  | A command without data | the controller's 64 clocks (H5), and 1 s of ours | item 6 |
  | A transfer command | 1 s for the card's access time (S5), plus its bytes at the bus clock | item 6 |
  | Item 6 | 3 questions, 2 repeats | the card is lost, or `io_failure` |
  | A function's ready bit | its CIS, in steps of 10 ms (S8), at least 1 s; or the caller's | the function is disabled again; `timed_out` |
  | The same bit to clear, before a function is enabled again (table 6-2, IOEx) | the same | it stays disabled; `timed_out` |
  | A CIS walk | the end of the CIS space, and 64 tuples | the CIS is refused |
  | An interrupt | none: it is an event. Cancellation and items 9 and 11 end it | |

- **11. Interrupts are a level, waited for by a mask of functions.** There is one waiter
  at a time, a second is `state_conflict`; it gets the functions that are pending.
  - Waiting enables exactly the mask's functions in the card (IENx), then the controller's
    flag. When the flag rises, `poll()` disables it before it returns, so that a level the
    card still holds cannot keep the interrupt line up.
  - The bus then reads the card's pending bits. If none of the mask's is set it counts
    that, and waits again after 1 ms, not at once: a card that holds the line for no
    function must not take the core.
  - The user clears the cause in the function, then waits again. If the cause is still
    there the next wait completes at once. So nothing is lost between two waits, and
    nothing has to be remembered.
  - In 4-bit mode the interrupt needs the SD clock, unless the card has the optional
    asynchronous form (S5). The controller's clock is therefore never stopped while the
    bus runs. Between the blocks of a transfer there is none; it is seen after.
- **12. Leases, values and throws** follow decisions 0119 and 0096, as in `sd::card`. A
  write to function 0 is allowed in the vendor range only: the rest is the bus's.
- **13. The bus owns the retries and their count.** The controller and the class drivers
  never repeat a command. The bus's `stats()` has a counter for each thing item 6 can see:
  commands without an answer, answers with a CRC error, questions asked, commands the card
  said it refused, repeats, operations whose effect is unknown, aborts, data errors, cards
  lost; and interrupts for no function. A flaky card is one whose first five rise while
  every operation succeeds: the composition reports them.

## What each promise is, what ends it, and its test
| Promise | Ended by | Test |
|---|---|---|
| A lease is the bus's | the completion | every operation, failed and canceled ones too |
| The turn | the operation's end, its questions and abort included | a second operation queued behind one that fails: the abort comes first |
| A function is enabled | disable, a start, a lost card | an access to one that is not enabled |
| A function is one `enable`'s to set up | its end, a start | a second one meanwhile; a start meanwhile; one that failed, then another function's |
| The interrupt mask is what the bus last wrote | a write that failed: it is not known then | the old mask waited for again |
| The controller's flag is armed | its rise, the waiter's end, shutdown | a flag raised before, during and after each |
| A card holds its interrupt | the user's access that clears it | one that never clears; one for no function; one raised between two waits |
| A card is lost | a start | each operation and a waiter, before and after |
| A function object is valid | a start | one used after |

## The models
From the sources named, none from Linux's code.

- **The card** (beside `sim_card`): the state machine of CMD0, 3, 5, 7, 52 and 53; the
  CCCR and FBR with their read-only bits, reset values and RES; CIS chains the test can
  damage; functions with registers, RAM and a FIFO at a fixed address; the interrupt as a
  level from IENM, IENx and the function's cause.
  - It can: be ready late or never (card or function); refuse with each R5 flag; report
    ERROR one command late; send no data, or stop in the middle; refuse the abort; hold its
    interrupt with no function pending; be removed.
  - On the wire, one test for each: a command dropped (the card never sees it); a command
    corrupted (no answer, COM_CRC_ERROR in the next one); an answer dropped after the card
    has acted; an answer corrupted after the card has acted. Each on a register read, on a
    register write that counts how often it was done, and on a FIFO.
  - It reports as a violation: CMD53 before DAT3's pull-up is off, block mode without SMB,
    a block size over the CIS's, a disabled function, a width other than the host's, an
    abort inside a written block that the host was not forced into.
- **The controller** (`sim_sdhci`) gains block sizes other than 512 with the last word's
  spare bytes undefined, and the card interrupt as H1 and H2 have it: not cleared by a
  write, dropped by its status enable, sampled in 4-bit mode only with the clock on and no
  data on the lines.
- **Fuzzed from the start:** CIS chains with CCCR images, and R4 and R5 words, through the
  whole start. QEMU cannot test this: its SD card treats CMD5, 52 and 53 as commands it
  does not have, and its controller never raises the card interrupt (Q).

## Consequences
- An image with both the SD card and Wi-Fi puts the card on SDHOST (`hal/bcm2835`), because
  the Arasan serves the chip.
- An interrupt costs a CMD52 for the pending bits, also with one function. That is about
  4 us at 25 MHz for the 96 bits alone, and can be left out later with one function.
- A received frame waits for a transmit command in progress, up to 21 ms if a driver sends
  that much at once. A class driver sends frames of 2 KiB at most.
- A class driver must expect an `io_failure` whose effect is unknown, and bring its own
  protocol back into step (the chip's frames carry a sequence number).
- High speed (50 MHz), 1.8 V modes and DMA stay with their own items in 13f.

## To verify on hardware
- The Arasan: the card interrupt in band; that its status enable drops it; blocks that are
  not a multiple of 4; what a line reset inside a written block does to the card.
- The chip: its CIS, its largest block sizes, the time function 2 needs, that it takes
  I/O Abort after an error and when no transfer runs, and that it reports COM_CRC_ERROR.
- Item 11's wait of 1 ms at a real interrupt rate: how often the pending bits are clear
  after the flag rose, and what that adds to a frame's delay.
- GPIO 34 to 39 as ALT3. The manual lists that function as reserved (B4); it is from
  Raspberry Pi's device tree (L5).

## Evidence
Read on 2026-12-23. Sections and pages as printed.
- **S**, SDIO Simplified Specification 3.00, 2011-02-25. **S1:** 3.2, 3.3 and the flow
  charts, pages 9 to 14. **S2:** 5.1 to 5.3, table 5-1, pages 25 to 29. **S3:** 4.4, page
  20. **S4:** 4.9, page 21. **S5:** 6.2 to 6.6 and tables 6-1 and 6-2, pages 30 to 42: one
  second for a register access; DAT3's pull-up; SDC, S4MI, SAI; the CMD52 a card accepts
  after an error in a transfer. **S6:** table 6-2, page 42. **S7:** 5.3, 6.12, 6.13 and
  16.7.4. **S8:** 16.7.4, TPLFE_ENABLE_TIMEOUT_VAL. **S9:** 4.10.8, page 23: "the card shall
  not respond to an Illegal Command or a command with a CRC error. The indication of those
  two error cases shall be given by the card in the following command's response." The
  simplified text leaves out the interrupt period's timing (8.1.3 to 8.1.6), the
  asynchronous interrupt (8.2) and parts of the abort (4.9): what is said on them here is
  from the CCCR's bits only.
- **H**, SD Host Controller Simplified Specification 3.00, 2011-02-25 (the tree's driver
  cites 4.20, which `research/drivers-13f.md` could not fetch). **H1:** 2.2.17, Normal
  Interrupt Status, bit 8. **H2:** 2.2.19, its status enable, bit 8. **H3:** 1.7.1 (3).
  **H4:** Timeout Control. **H5:** 2.2.18, Command Timeout Error.
- **B**, BCM2835 ARM Peripherals, 2012-02-06. **B1:** page 66. **B2:** page 68. **B3:**
  the INTERRUPT, IRPT_MASK and IRPT_EN registers, bit 8, from page 75. **B4:** table 6-31,
  page 102.
- **C**, Infineon CYW43439, 002-30348 revision B. **C1:** 4.1, page 16. The CYW43438's own
  datasheet could not be fetched.
- **L**, Linux, read as a reference for behaviour. **L1:** raspberrypi/linux rpi-6.12.y,
  `drivers/mmc/host/bcm2835-mmc.c`: masks the flag in the handler and enables it again
  after the function was served. **L2:** `sdhci-iproc.c`: the BCM2835's data timeout uses
  the SD clock. **L3:** brcmfmac `bcmsdh.c`: 64 and 512, 3,000 ms, the vendor registers.
  **L4:** the same file, its reads and writes. **L5:** `bcm2710-rpi-3-b.dts`.
- **Q**, QEMU 11.1.4, `hw/sd/sd.c` and `hw/sd/sdhci.c`.
- `research/drivers-13f.md`, "SDIO bus and function protocol";
  `research/hardware-ready-13k-wireless.md`, 1.1 and 1.2.
