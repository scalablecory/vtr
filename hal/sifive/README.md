# sifive

Status: experimental (0.1.0). Decisions 0088, 0218.

Names: target `vtr::sifive`, include `<vtr/sifive/...>`, namespace `vtr::sifive`.

Drivers for SiFive's IP blocks, header-only over any `regs::bus`: the SPI controller,
which the FU540-C000 has three of (two with a flash interface) and QEMU's `sifive_u`
models. Its use here is a flash part under `spi-nor`; it is no driver for the
memory-mapped reads that the block can do by itself. [USAGE.md](USAGE.md) shows it in use.

- All four modes, either bit order and either chip-select polarity, 8-bit frames, full
  duplex.
- Setup and hold times in clock periods, given by the block; the idle time between two
  transactions kept by the driver.
- Every transaction ends within a bound; frames that a block still held then go to no
  device, and no later transaction takes them for its own.

API: `vtr/sifive/spi.hpp` (`spi_controller`, `spi_config`, `spi_divider`).

Example: `examples/sifive_flash.cpp` (a flash part's identity read over the register
model).

Untrusted input: none (a device's bytes are handed on, not parsed).
Footprint gate: `sifive_footprint`.

## Files
- `include/vtr/sifive/spi.hpp`: the SPI controller, its registers and its configuration.
- `include/vtr/sifive/testing/spi_model.hpp`: the block as a register model, with
  `spi::sim::target` devices on its chip selects.

## Ownership, cancellation, allocation
The clock outlives the controller, and the controller its devices. A transfer owns its
lease until it completes, which returns it also after a failure. A canceled transfer that
still waits completes with nothing on the bus; one under way finishes. Destroying the task
of a transfer abandons it: the lease goes back when the block is done. Nothing is
allocated: the queue is an array of the template's depth.

### Errors
The operations return `spi::error` values, as decision 0088's controllers do: `timeout`
when the block does not finish within its bound, `fault` for a frame more than was sent,
`no_buffer_space` at a full queue, `canceled`, `invalid_argument` for a malformed message.
`attach` refuses what the block cannot do with `unsupported`. After each the controller
takes the next transaction.

## Limits and frames
- The input clock divided by 2 to 8192; at most 4 chip selects; setup and hold of at most
  255 clock periods.
- 8 frames in each of the block's queues; the driver keeps at most 8 on their way, so a
  poll that comes late costs time and no data.
- No coroutine frames of its own.

## Known hazards
- **Nothing wakes a sleeping core.** The block's interrupts are not used. A composition
  that sleeps until `next_due()` finds each transaction ended only at its bound: poll
  while `in_flight()` is not zero.
- **Say whether the block has a flash interface.** After reset such a block (QSPI 0 and 1
  of the FU540) reads the flash by itself and takes no frames. With `flash_interface`
  false there every transaction is `timeout`.
- **A timed-out transaction delays the next one.** The block's queues cannot be cleared.
  The next transaction waits, within its own bound, for the frames the last one left.

## Not supported
Frames of other sizes, two and four data lines, memory-mapped reads, the interrupts and
DMA, stopping a transaction that is under way.

## Verification
- `sifive_spi_test`: 15 cases. The SPI contract suite of `spi` over the register model,
  then the divider, setup, hold and idle times, both kinds of block, a transfer longer
  than the queues, late polls, frames that come late or never or too many, the queue, and
  when `poll()` is due after a cancel.
- `rv_spi_nor_sifive_u_qemu` (`platforms/riscv32-virt`) runs it on QEMU's model with a
  flash part; `rv_spi_nor_sim` is that image's twin.
- The model is written from the SiFive FU540-C000 Manual v1p4, chapter 16. The manual does
  not give the depth of the queues or what a full receive queue does; the clock's formula
  is a picture that was not read. For those Linux's `drivers/spi/spi-sifive.c` was the
  reference.
- To verify on hardware: that depth, the clock's rate, that a chip select in `csmode` OFF
  is at its idle level, and that late frames then reach no device.
- Mutation specs: `tests/mutations.json`.

## Benchmarks
`sifive_bench`, over registers that answer at once, so it is the processor's share without
the device's accesses. With GCC 14.2 (-Og) on a Ryzen 9 5950X under WSL2, not pinned, at a
load of 1.4: 112 ns for a transaction of 4 bytes out and 4 in, 1.19 us with 256 in.
