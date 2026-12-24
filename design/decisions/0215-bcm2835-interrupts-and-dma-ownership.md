# 0215: The BCM2835's DMA and buses by interrupt, and memory the engine may still write

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-23)
- Date: 2026-12-22
- Phase: 13f
- Governs: `hal/arm/`, `hal/bcm2835/`, `platforms/aarch64-kernel/`

## Context
Decision 0094's drivers (the legacy DMA engine, the BSC, SPI0 and the auxiliary SPI
masters) were polled, and phase 13f asks for their interrupts and for the PL011's DMA
through the same engine. Two questions are not answered by adding an enable bit:

- What an interrupt means where the sources disagree. TI.INTEN on a control block that is
  not its chain's last: the manual (p. 52, "generate an interrupt when the transfer
  described by the current Control Block completes") and QEMU 11.1.4
  (`hw/dma/bcm2835_dma.c`) say that it interrupts, and Linux v6.12's cyclic chains depend
  on it; a community entry on elinux.org's errata page for the manual says that only a
  chain's last block does. No Broadcom erratum was found either way.
- What a driver may do with memory after it stopped a channel. A paused channel can have
  writes under way (CS bit 6, WAITING_FOR_OUTSTANDING_WRITES). 0094 waited for them a
  bounded time and then gave the leases back whatever the answer: the engine could write
  into memory that had a new owner.

## Alternatives
- **Interrupts always on.** Every image that names a driver pays for them, and a
  composition without a bound line has levels nobody clears. Rejected.
- **A run-time flag.** Costs a branch and a field in the polled build. Rejected for a
  template argument, off by default.
- **Free the memory after the bound** (0094). Corrupts another owner's data. Rejected.
- **Wait for the writes without a bound,** in the destructor too. A hang on one core.
  Rejected.
- **Panic when the writes do not land.** One failed peripheral takes the program with it,
  when the channel alone can be put aside. Rejected.
- **For the PL011's receive: a chain with INTEN per block,** as Linux does. It depends on
  the disputed reading, and an interrupt per block says nothing of a character that
  arrives when the block is part full. Rejected for item 5.

## Decision
- **1. Interrupts are a static choice.** `bsc`, `spi0`, `aux_spi`, `dma_channel` and
  `pl011_dma` take `bool Interrupts` as their last template argument, false by default.
  The polled instantiation has the code and fields it would have without the option. The
  composition binds the line, polls the driver when it fires, re-arms it, and disables it
  before it destroys the driver.
- **2. An interrupt is for promptness, the bound stays.** `next_due()` is what it was. With
  its interrupts lost, a DMA chain, or a bus transfer that the FIFO holds, completes whole
  at the bound. A longer bus transfer has nobody to move its bytes: it ends there as
  `timeout`, its buffer returned and the controller usable.
- **3. INTEN goes on a chain's last block only,** which every source agrees interrupts. No
  driver counts on an interrupt from an earlier block, or on its absence.
- **4. Memory goes back when the engine is done with it.** Every stop (an error, a bound,
  a cancel) pauses the channel and waits for the launched writes a bounded time
  (`dma_max_polls`). If they do not land the channel is wedged:
  - its transfer completes as `fault` without its leases, which the driver keeps, mapped;
  - `wedged()` says so, and transfers queued or submitted meanwhile complete as `fault`
    with theirs;
  - `poll()` looks again, due every `dma_wedged_recheck`; once the writes have landed the
    channel is reset, the leases released and transfers run again. Nobody has to ask.
  - Destroying the driver while it is wedged neither frees nor waits: it leaks the leases,
    never calling their release, and leaves the channel paused.
  - The control blocks may be reused after that. The engine only reads them, and a paused
    channel fetches none until ACTIVE is set again.
  - A new driver on that channel finds the writes outstanding, refuses (`fault` from
    `init()`; `stuck` from `pl011_dma`'s constructor) and leaves it paused, until they
    have landed; then it resets the channel and works.
  - What a leaked lease came from must live as long as the program. A
    `paged_buffer_pool` or `fixed_buffer_pool` never lends the buffer again, and its
    destructor panics with one out: destroying the pool would reuse memory the engine may
    write. The pools of the compositions are static.
- **5. The PL011's DMA is a device under the same port.** `arm::pl011::port` takes the
  device that moves its bytes as its last template argument (`uart<B>` by default), so the
  byte stream, BREAK and cancellation are the port's in both.
  - Receive is a ring written by one control block that names itself as the next, with no
    INTEN. Its progress is read from the memory: the driver fills each word with a value
    DR cannot hold and puts it back a cache line at a time. While characters arrive
    `poll()` is due every `poll_every` (1 ms); when the line is quiet the UART's own
    receive interrupts wake it, and nothing is polled.
  - A ring that fills is one overrun, and starts afresh. `service_slack()` is how late
    `poll()` may be: at 115200 baud a ring of 256 characters allows 18.4 ms.
  - Transmit is a one-shot chain of one block from words the driver owns.

## What each promise is, what ends it, and its test
The tests are `bcm2835_dma_test` (D), `bcm2835_pl011_dma_test` (U), `bcm2835_bsc_test`
(B), `bcm2835_spi_test` (S) and `bcm2835_aux_spi_test` (A).

| Promise | Ended by | Test |
|---|---|---|
| A transfer's leases are the engine's | END, or a stop whose writes landed | D "a cancel stops the transfer in flight", "no END by the bound" |
| The same, writes not landing | the writes landing, seen by `poll()` | D "a stop whose writes do not drain", "a wedged channel looks again by itself" |
| The same, driver destroyed | nothing: leaked | D "destroying a wedged driver", "a pool with leaked buffers" |
| The control blocks are the engine's | a pause, or END | D "destroying a wedged driver" (overwritten, never read) |
| The channel's line is high | the poll that ends the transfer | D "the driver releases the line", "a stopped transfer leaves the line low" |
| A bus transaction's line is high | the poll that moves bytes or ends it | B, S, A "interrupt-driven, it passes the ... contract and releases its line" |
| An operation waits for its interrupt | the interrupt, or the bound | D "a lost interrupt"; B, S, A "its interrupts lost" |
| The PL011's ring is written | `stop()`, an error or a lap, writes landed | U "stop pauses both channels", "a stopped ring whose writes are out" |
| The PL011's staging words are read | END, or a stop | U "a transmission whose write is out keeps its words" |
| Both, device destroyed wedged | the ring leaked; the rest released | U "destroying it wedged" |
| A line with DMA off wakes the driver | the next character | U "a quiet line is not polled" |

## Consequences
- An operation can complete with `fault` and no lease. The caller has lost the buffer for
  as long as the writes are out, and must not count on every buffer coming back.
- A wedged channel that never drains costs its buffers for the life of the program and one
  register read a millisecond.
- The PL011's receive has up to `poll_every` of delay per batch of characters, and takes
  four bytes of memory a character.
- `io::completion`-style results: `dma_channel`'s operations and `init()`, `bsc`, `spi0`
  and `aux_spi` still return failures as values (they are older than decision 0096's
  conversion). Phase 13j's E9 converts them; `pl011_dma`'s constructor throws already, and
  its `noexcept` members are the device interface that `arm::pl011::port` calls.

## To verify on hardware
QEMU's engine runs a whole chain at the write of CS, has no DREQ and no pause, and wires
nothing to its PL011, so these rest on the manual and the register models:
- INTEN on a block that is not its chain's last (nothing depends on it).
- WAITING_FOR_OUTSTANDING_WRITES after a pause: that it is set while a write is out and
  clears when the last has landed.
- The same bit at a chain's end. The manual (p. 48, CS bit 28) lets the engine clear ACTIVE
  before the last write's response, and END is already set by an earlier block; whether
  WAIT_RESP on every block closes that window is not said. The driver takes a chain as done
  only with the bit clear, which is right either way. To see which it is: run chains of two
  blocks from memory to memory, on a full and a lite channel with other masters loading
  SDRAM, and count the reads of CS with END = 1, ACTIVE = 0 and the bit set, with WAIT_RESP
  and without. Only a count above 0 settles anything.
- What the BSC does when C is written CLEAR without I2CEN after an error (Linux does the
  same, and its comment says that a refused START then stays queued for the next start), and
  whether S shows DONE without TA when START is written as the STOP ends.
- That an engine error raises the line of a block with INTEN. If not, the bound finds it.
- The BSC: that TXW stays low once a segment's bytes are all queued; that the middle of
  the last byte's time is early enough to queue a repeated START (about 4.5 SCL clocks). A
  miss is counted (`missed_restarts()`), not lost.
- The PL011's requests as the engine takes them: one word a request, on UART0's DREQ 12
  and 14. The model gives the single request of DDI 0183 2.4.3.

## Evidence
- Register models: `vtr/bcm2835/testing/dma_model.hpp` (stuck writes, lost interrupts, both
  readings of INTEN), `vtr/arm/testing/pl011_model.hpp` (DMACR's requests).
- QEMU raspi3b: `kernel_bus_irq_raspi3b_qemu` shows the BSC's and a DMA channel's lines
  reaching their drivers and going low when polled. QEMU ends each operation inside the
  register access that starts it, so an operation waited for by its interrupt is shown on
  the models only, and SPI0's line not at all.
- `kernel_bus_demo` against the merge base (`footprint.py diff --symbols`,
  `qemu-aarch64-kernel`): .text +0, .data +0, .bss +0, .rodata +16; by symbol +40 bytes,
  item 4's and a load barrier before the CPU reads what the engine wrote.
