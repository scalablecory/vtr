# BCM2835 DMA, buses and GPIO: adversarial review

Index: ids `BDG-`. Subject: `hal/bcm2835`: the DMA engine, PL011 over DMA, BSC, SPI0, AUX SPI, GPIO.

**Work in progress**, stopped for a reboot; "Where to go on" at the end lists what is left.
Reviewed at e243dd661 by a session that wrote none of it. Nothing was fixed. The repros
are in `2026-12-23-bcm2835-dma-buses-gpio.patch` (test cases, and one switch for the DMA
model, `idle_before_landed`): each fails now and should pass once fixed. Run on
`linux-gcc` only: 3 new cases fail in `bcm2835_dma_test`, 1 in `bcm2835_bsc_test`, 2 in
`bcm2835_spi_test`, 2 in `bcm2835_aux_spi_test`, 2 in `bcm2835_gpio_test`; every older
case passes, `bcm2835_pl011_dma_test` with the changed model too.

"The manual" is Broadcom's BCM2835 ARM Peripherals, 6 February 2012, by page. Paths are
under `hal/bcm2835/include/vtr/bcm2835/` unless they say otherwise.

## Findings, by what they do to a user

## BDG-01 — confirmed: a chained DMA transfer completes with its last write still out

`detail/dma_impl.hpp:361` (`step()`), high.

- `step()` takes END set and ACTIVE clear as done. END is set as each control block
  completes and stays until written (p. 50), so in a chain an earlier block has set it.
- While the last write's response is out, the engine has already loaded NEXTCONBK and
  cleared ACTIVE; only END and INT wait for the write (p. 48, bit 28). A poll then sees
  END and no ACTIVE, unmaps and hands both leases back with a write in flight: stale last
  bytes, or a write into memory that has a new owner.
- WAITING_FOR_OUTSTANDING_WRITES says so in the same register; `step()` does not look.
- Reached by any transfer of more than one block (over 65532 bytes on a lite channel, or
  `max_block_bytes`), polled, or with interrupts when polled for another reason. One
  block is safe, so `pl011_dma` is.
- `tests/dma_model.hpp` hides it: it keeps ACTIVE set until the write lands, against the
  manual it cites.
- Limit: every block also sets WAIT_RESP (p. 51), and the manual does not say whether that
  wait comes before ACTIVE clears. The repro proves the driver against the text of bit 28,
  not against silicon.
- Repro: `dma: a chain whose last write is out is not done, though ACTIVE is clear` (its
  single-block round passes, the two-block round fails).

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
- Not checked: `plan/phase-13f-peripheral-drivers.md:73` speaks of these engines'
  destinations; this may be known already.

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
- Repros: `a canceled wait for (one|a) chip select's idle time does not delay another's`,
  in the `spi0` and `aux spi` tests.

## BDG-06 — confirmed: a pin's next owner gets `busy` for the last owner's level wait

`libraries/platform/gpio/include/vtr/gpio/level.hpp` (`await_ready`), low.

- A pin given back while a task waits leaves the settled waiter in the list until the next
  `poll()`. A new owner's `wait_level` before that finds it and returns `busy`.
- Repro: `bcm2835 gpio: a pin given back while waited for can be waited for by its next
  owner`.

## BDG-07 — plausible: the BSC's clock-stretching defect is not in the README

`hal/bcm2835/README.md`, "Known hazards"; `bsc.hpp`, low in code, high for a user of such
a device.

- A public write-up (Advamation, 2013-08-17, "Raspberry Pi I2C clock-stretching bug") says
  the block only masks SCL while a target stretches: the next clock can be too short and
  data is corrupted, without an error. The driver and its model treat a stretch inside the
  bound as costing only time.
- One secondary source. The elinux.org errata page answered with a bot check, so it was
  not read. Not searched: whether the plan or `research/` names it.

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

Single mutants, run without the patch; these survived `bcm2835_dma_test`:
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
3. **Callers repeating an old belief:** `gpio.hpp:43-45` (BDG-04); `dma_model.hpp`'s header
   on ACTIVE and END (BDG-01). Compositions not searched.
4. **Rows citing a dispatcher:** not checked.
5. **Comments found wrong:**

| path:line | says | code does |
|---|---|---|
| `gpio.hpp:45` | the level interrupt cannot stay raised | it can (BDG-04) |
| `tests/dma_model.hpp:16-34` | written from the manual | ACTIVE stays set while the last write is out, against p. 48 |
| `hal/bcm2835/README.md:91` | an abandoned transfer runs until it ends or its bound passes | true of the buses; a DMA transfer is stopped by the next `poll()` |
| `tests/dma_test.cpp:392` | abandoned, "it runs to its end" | the next `poll()` stops it |
| `pl011_dma.hpp:40` | `poll()` looks again every `pl011_wedged_recheck` | not once closed: `next_due()` is then `max()` |
| `aux_spi.hpp:38` | the chip select leads the clock by about half a clock | the manual (p. 20) gives one full bit time, so a `cs_setup_ns` between the two is refused needlessly |
| `bsc.hpp:88` | the largest divider is 32768 | CDIV has 16 bits, and Linux uses up to 0xfffe: slower rates are refused needlessly |

Checked against the manual and found correct: the DMA registers, bits and DREQ numbers
used; the BSC's registers and DEL's limit; SPI0's CS and CLK; the AUX SPI's registers (also
against Linux); GPIO's offsets, function codes and GPPUD's sequence. The quarantine paths
of decision 0215 and `pl011_dma`'s lap, sleep and settle logic were traced; no fault found.

## What was read

- **In full:** every header in scope and its `detail/` file, `libraries/platform/gpio`'s
  `gpio.hpp`, `level.hpp`, `edge.hpp`, README and contract suite; the op queue, op table
  and slot awaiter; `machine.hpp`, `barrier/dma.hpp`, `pl011.hpp`, `pl011_stream.hpp`; the
  DMA, BSC, SPI0, AUX SPI and GPIO models; `dma_test.cpp`, `gpio_test.cpp`; decisions 0088,
  0092, 0094, 0215; the component README.
- **In part:** `bcm2835_pl011_dma_test.cpp` (lines 60 to 400), `spi0_test.cpp`,
  `bsc_test.cpp`, `aux_spi_test.cpp` (fixtures, titles and some cases), decision 0039
  (lines 90 to 125).
- **Not read:** `hal/bcm2835/tests/README.md`, the PL011 model, the GPIO library's
  `sim.hpp`, `pins.hpp` and own tests, `gpio_asm_check`.

## Where to go on

1. Read `plan/phase-13f-peripheral-drivers.md` lines 60 to 82 and 200 to 216: is BDG-02
   known? Search the plan and `research/` for BDG-07.
2. The unread files above; question 4; question 3 over the compositions.
3. The three survivors into a `-mutations.json` beside this report.
4. `linux-asan` and `linux-clang` runs of the patch.
5. `tools/indexes.py write reviews`, `tools/indexes.py check`, `tools/ci.sh deps`; then
   remove the "Work in progress" paragraph and this section.
