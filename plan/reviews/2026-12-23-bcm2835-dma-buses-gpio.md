# BCM2835 DMA, buses and GPIO: adversarial review

Index: ids `BDG-`. Subject: `hal/bcm2835`: the DMA engine, PL011 over DMA, BSC, SPI0, AUX SPI, GPIO.

Reviewed at e243dd661 by a session that wrote none of it. Nothing was fixed. The repros
are in `2026-12-23-bcm2835-dma-buses-gpio.patch` (test cases, and one switch for the DMA
model, `idle_before_landed`): each fails now and should pass once fixed. On `linux-gcc`,
`linux-clang` and `linux-asan` alike, 3 new cases fail in `bcm2835_dma_test`, 1 in
`bcm2835_bsc_test`, 2 in `bcm2835_spi_test`, 2 in `bcm2835_aux_spi_test` and 2 in
`bcm2835_gpio_test`; every older case passes, and ASan reports nothing. With the changed
model `bcm2835_pl011_dma_test` passes too (`linux-gcc` only).

"The manual" is Broadcom's BCM2835 ARM Peripherals, 6 February 2012, by page. Paths are
under `hal/bcm2835/include/vtr/bcm2835/` unless they say otherwise.

## Findings, by what they do to a user

## BDG-01 — plausible: a chained DMA transfer may complete with its last write still out

`detail/dma_impl.hpp:361` (`step()`), medium until a board settles it. Whether the window
exists depends on two sentences of the manual that can be read against each other. If it
does exist this is the worst finding here, and high.

**The text it rests on.**
- CS bit 28, WAIT_FOR_OUTSTANDING_WRITES (p. 48), which `start()` sets: "At the very end of
  the current DMA transfer it will wait until the last outstanding write response has been
  received before indicating the transfer is complete. Whilst waiting it will load the next
  CB address (but will not fetch the CB), clear the active flag (if the next CB address =
  zero), and it will defer setting the END flag or the INT flag until the last outstanding
  write response has been received."
- CS bit 1, END (p. 50): "Set when the transfer described by the current control block is
  complete. Write 1 to clear."

So during that wait ACTIVE is 0. In a chain END is already 1, set by an earlier block and
not cleared by anyone. `step()` takes END set and ACTIVE clear as done; it does not look at
WAITING_FOR_OUTSTANDING_WRITES, bit 6 of the word it has just read.

**The text against it.** TI bit 3, WAIT_RESP (p. 52): "Wait for the write response to be
received before proceeding." `write_blocks()` sets it on every block of every kind of
transfer.
- First reading: "proceeding" includes going on to the end of the block. No write is then
  out when the wait of bit 28 begins, the window never opens, and there is no fault.
- Second reading: it holds back only the next write (its stated purpose is that writes
  "cannot get stacked"). The last write is then covered by bit 28 alone, and the window is
  there.

The manual does not say how the two bits act together. Linux does not settle it: v6.12's
`bcm2835-dma.c` sets WAIT_RESP, does not set bit 28, and completes on INT; it also calls
ACTIVE "not a reliable indicator".

**Which configurations reach it.**

| Configuration | Reaches it |
|---|---|
| one control block | no: `start()` clears END, so END without ACTIVE is the real end |
| two or more blocks (from `max_block_bytes`, or over 65532 bytes on a lite channel) | yes, if the window exists |
| without WAIT_RESP | yes, by the plain text of bit 28; but the driver never runs so |
| with WAIT_RESP (always) | only in the second reading |
| `copy`, `from_peripheral` | yes: the last write is to memory |
| `to_peripheral` | the last word may not have reached the FIFO; the source was read, so its lease is safe |
| coherent or not | both; without coherence the invalidate can come before the write lands, and the CPU may then keep the stale line |
| polled | any poll in the window |
| with interrupts | only a poll made for another reason (a submission, a shared line, `next_due()`); INT itself waits for the write |
| `pl011_dma` | no: a transmission is one block, and the receive ring does not use END |

**What a caller sees.** `status` is success and `transferred` is the whole length, but the
last word (4 bytes: the driver uses 32-bit writes) can be the old one. When it lands, the
lease may have a new owner, whose memory it changes. `acknowledge()` also writes CS without
bit 28, so the engine may drop its tally of the write, and the quarantine of decision 0215
would not see it either. The window is one write response long, so it would be rare.

**What the repro shows.** `dma: a chain whose last write is out is not done, though ACTIVE
is clear` fails with the model in the second reading, and its one-block round passes. It
proves the driver against that reading, not the fault on silicon. `tests/dma_model.hpp`
today gives the first reading only (ACTIVE stays set until the write lands), without saying
that there is another. Requiring bit 6 clear as well would be right in both readings.

**For "To verify on hardware"** (decision 0215 lists WAITING_FOR_OUTSTANDING_WRITES only
after a pause): run chains of two blocks from memory to memory and read CS in a loop from
the start to the end; count the reads with END = 1, ACTIVE = 0 and
WAITING_FOR_OUTSTANDING_WRITES = 1. Do it many times on a full and on a lite channel, with
other masters loading SDRAM. Run it without WAIT_RESP as well: if that shows the state and
WAIT_RESP does not, the first reading holds and this finding is void. If neither shows it,
the reads may be too slow to see it, and nothing is settled.

## BDG-02 — confirmed: a destination that shares a cache line can lose received bytes

`detail/dma_impl.hpp:188` (`submit()`), medium.

- Only 4-byte alignment is checked. On a non-coherent domain the unmap is clean and
  invalidate by whole lines, so a neighbour's write to the shared line during the transfer
  puts the CPU's stale copy of the destination back over what the engine wrote. The
  transfer reports success.
- `pl011_dma` requires whole 64-byte lines for its own memory (`usable()`,
  `dma_line_bytes`). `dma.hpp`, `machine.hpp`'s `dma_domain` and the README do not state
  the need.
- The tree's buffer pools align to 64, so it takes a borrowed lease or an offset one.
- Repro: `dma: a destination that shares a cache line keeps what the engine wrote`.
- Not known before: phase 13f, decisions 0039, 0094 and 0215 and the "Known hazards" do not
  name it. Phase 13f's note that these engines "write a destination whole" is about bytes
  a lease holds already, not about its neighbours.

## BDG-03 — confirmed: a cancel does not make `poll()` due

`detail/dma_impl.hpp:148`, `bsc.hpp:255`, `spi0.hpp:228`, `aux_spi.hpp:230`, medium.

- `next_due()` ignores cancels. A composition that polls on the line and at `next_due()`
  stops a canceled or abandoned DMA transfer only at its bound (10 ms plus the bytes at
  1 MB/s by default); the engine writes on meanwhile, though the header says a cancel
  stops it.
- On the three buses it delays only a queued transfer's cancel, to the active one's end or
  bound, or to the end of a chip select's idle time. Letting a transfer already on the bus
  finish is documented, and is not part of this finding.
- `detail/pcm_impl.hpp:138` and designware's `detail/i2s.hpp:188` have the guard
  (`any_canceled()`). The existing cases poll right after the cancel, which hides it.
- Repros: `dma: a cancel and an abandoned transfer make poll() due`, and `the cancel of a
  queued transfer makes poll() due` for `bsc`, `spi0` and `aux spi`.

## BDG-04 — confirmed: a level detector left on by firmware holds the GPIO line for ever

`gpio.hpp:43-45`, `detail/gpio_impl.hpp:63` (`poll()`), medium.

- The header says a status bit nobody armed is cleared and counted, "so the level interrupt
  cannot stay raised". With GPHEN or GPLEN left on, clearing GPEDS leaves the bit set while
  the level holds (pp. 98-99), and the bank never turns off a detector it did not enable:
  an interrupt storm on the one core.
- The case `a status bit nobody armed is cleared and counted` raises only the status bit,
  so it cannot show this.
- Repro: `bcm2835 gpio: a level detector left on by an earlier owner does not hold the
  line`.

## BDG-05 — confirmed: a canceled idle wait delays another chip select's transfer

`spi0.hpp:233`, `aux_spi.hpp:233`, low.

- `idle_until_` is recomputed only in `start_next()`. When the transfer waiting out
  `cs_idle_ns` is canceled, a new one for another chip select is reported due at the old
  time (up to 4.29 s), though it could start at once.
- Repros: `spi0: a canceled wait for one chip select's idle time does not delay another's`
  and `aux spi: a canceled wait for a chip select's idle time does not delay another's`.

## BDG-06 — confirmed: a pin's next owner gets `busy` for the last owner's level wait

`libraries/platform/gpio/include/vtr/gpio/level.hpp` (`await_ready`), low.

- A pin given back while a task waits leaves the settled waiter in the list until the next
  `poll()`. A new owner's `wait_level` before that finds it and returns `busy`.
- The simulated bank uses the same list, and its case `gpio: giving a pin back ends its
  level wait with disarmed; a cancel wins` polls before the next owner waits, so it does
  not see this.
- Repro: `bcm2835 gpio: a pin given back while waited for can be waited for by its next
  owner`.

## BDG-07 — plausible: the BSC's clock-stretching defect is not in the README

`hal/bcm2835/README.md`, "Known hazards"; `bsc.hpp`. Low in the code, high for a user of a
device that stretches.

- A public write-up (Advamation, 2013-08-17, "Raspberry Pi I2C clock-stretching bug") says
  the block only masks SCL while a target stretches: the next clock can be too short, and
  data can be corrupted. The driver and its model treat a stretch inside the bound as
  costing only time.
- `bsc: clock stretching inside the bound costs only time` states the model's belief, not
  the hardware's.
- Not known before: a search of the phase files, the 13f research, decisions 0088 and 0094
  and the component's READMEs found no mention.
- One secondary source. The elinux.org errata page answered with a bot check, so it was
  not read.

## BDG-08 — plausible: errors latched in DEBUG before the driver fail its first transfer

`dma_engine.hpp`, `claim()`, low.

- DEBUG's error bits stay until written 1 (pp. 55, 63) and CS.ERROR is their OR. `claim()`
  resets but does not clear them. The manual does not say that RESET does; the model's
  reset does. If it does not, the first transfer after firmware left an error is `fault`.

## Suspicions, not proved

- `bsc.hpp`: after an error or the bound the driver writes C = CLEAR without I2CEN.
  Linux's `i2c-bcm2835.c` has a comment that a NACK and STOP then stay queued for the next
  start.
- `bsc.hpp`: a START written just as the STOP ends might show DONE without TA for a
  moment, which reads as `fault`. The model does the STOP at once, so cannot show it.
- `gpio.hpp:34` names GPU interrupts 49 and 50 only. Linux's handler and its device tree
  comment disagree about which line pins 46 and up use.

## Tests that prove nothing

Single mutants, run without the patch. These survive `bcm2835_dma_test`, and are in
`2026-12-23-bcm2835-dma-buses-gpio-mutations.json`:
- `detail/dma_impl.hpp`: no `unmap_all()` when the destination's map is refused (the
  source stays mapped).
- `dma_engine.hpp`: `start()` with `(priorities & 0)`: no case checks the two priorities.
- `detail/dma_impl.hpp`: `fits()` with no 32-bit limit: no case has an address past it.

Killed: ENABLE written without the other channels' bits (`bcm2835_dma_test`), and spi0's
`next_due()` returning `min()` while idle (`bcm2835_spi_test`).

## Close-out questions

1. **Unwritten contracts:** whole cache lines for a DMA destination (BDG-02); that a
   composition must also poll after a cancel (BDG-03).
2. **Contracts without cases:** `next_due()` after a cancel or an abandoned transfer; a
   detector enabled by an earlier owner; the priorities; an address past 32 bits. The
   shared suites were not gone through sentence by sentence.
3. **Callers repeating an old belief:** `gpio.hpp:43-45` (BDG-04). The compositions that use
   these drivers are the demos of `platforms/aarch64-kernel`; none cancels a transfer or
   sleeps to `next_due()`, so BDG-03 reaches no program of the tree today.
4. **Rows citing a dispatcher:** none: no compliance matrix cites `hal/bcm2835`.
5. **Comments found wrong:**

| path:line | says | code does |
|---|---|---|
| `gpio.hpp:45` | the level interrupt cannot stay raised | it can (BDG-04) |
| `tests/dma_model.hpp:31-34` | END and INT are deferred, per CS bit 28 | true, but it leaves out that bit 28 also clears ACTIVE meanwhile (BDG-01) |
| `hal/bcm2835/README.md:91` | an abandoned transfer runs until it ends or its bound passes | true of the buses; a DMA transfer is stopped by the next `poll()` |
| `tests/dma_test.cpp:392`, `tests/README.md` | an abandoned copy runs to its end | the next `poll()` stops it |
| `pl011_dma.hpp:40` | `poll()` looks again every `pl011_wedged_recheck` | not once closed: `next_due()` is then `max()` |
| `aux_spi.hpp:38` | the chip select leads the clock by about half a clock | the manual (p. 20) gives one full bit time, so a `cs_setup_ns` between the two is refused needlessly; the README lists the half clock as to be checked |
| `bsc.hpp:88` | the largest divider is 32768 | CDIV has 16 bits, and Linux uses up to 0xfffe: slower rates are refused needlessly |

Checked against the manual and found correct: the DMA registers, bits and DREQ numbers
used; the BSC's registers and DEL's limit; SPI0's CS and CLK; the AUX SPI's registers (also
against Linux); GPIO's offsets, function codes and GPPUD's sequence; `pins.hpp`'s BSC, SPI,
PWM, PCM and clock groups (the card slot's are not in the manual). The quarantine paths of
decision 0215 and `pl011_dma`'s lap, sleep and settle logic were traced; no fault found.

## Rows and plan items to change

- Decision 0215, "To verify on hardware": add BDG-01's check.
- The component README's "Known hazards": BDG-07, and BDG-02 if it is answered by a contract.
- Phase 13f, "BCM2837 on QEMU `raspi3b`": the items ticked for the DMA engine, BSC, SPI0, AUX
  SPI and GPIO gain these findings as open sub-items. No item was ticked or changed here.

## What was read

- **In full:** every header in scope and its `detail/` file, and `pins.hpp`;
  `libraries/platform/gpio`'s headers, README, contract suite and `gpio_test.cpp`; the op
  queue, op table and slot awaiter; `machine.hpp`, `barrier/dma.hpp`, `pl011.hpp`,
  `pl011_stream.hpp`; the DMA, BSC, SPI0, AUX SPI, GPIO and PL011 models; the tests of the
  DMA, PL011 DMA, BSC, SPI0, AUX SPI and GPIO, and `gpio_asm_check.py`; decisions 0088,
  0092, 0094, 0215; the component's README and `tests/README.md`.
- **In part:** decision 0039 (lines 90 to 125).
- **Could not be checked:** the elinux.org errata page for the manual (a bot check), and
  anything that needs silicon. The manual is the 2012 edition.
