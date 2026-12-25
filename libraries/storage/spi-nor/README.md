# spi-nor

Status: experimental (0.1.0). Decision 0218.

Names: target `vtr::spi-nor`, include `<vtr/spi_nor/...>`, namespace `vtr::spi_nor`.

Serial NOR flash parts as a `flash::device`: over any `spi::device`, with one data line
each way. The part says itself how large it is and how it erases, in its SFDP table; there
is no list of parts. [USAGE.md](USAGE.md) shows it in use.

- `open` finds the part, wakes it, waits while it is busy, reads its table and brings it
  to four address bytes when it is larger than 16 MiB. A part that does not answer, or
  whose table cannot be used, ends in a throw and never in a guessed size.
- Every page and every erase has its own write enable, is waited for with a bound from the
  part's table, and is checked against what the part says about it.
- A part left busy by an operation that ran out of time or was destroyed is sent only
  status reads until it is ready.
- A model of the part that does what parts do and a driver must defend against, and counts
  what a driver did wrong.

API: `vtr/spi_nor/device.hpp` (`device`, `device_config`, `device_stats`),
`vtr/spi_nor/part.hpp` (`part`, `jedec_id`), `vtr/spi_nor/sfdp.hpp` (`sfdp_reader`, with
no I/O), `vtr/spi_nor/commands.hpp` (the commands' bytes, with no I/O).

Open a part, erase, program and read:

```cpp
auto line = bus.attach({.max_hz = 50'000'000}); // the board's SPI controller, mode 0
fixed_buffer_pool<320, 2> bounce;               // spi_nor::whole_page_buffer bytes or more
spi_nor::device part(ex, *line, bounce);
(void)co_await part.open();                     // throws: no part, or one it cannot use

const flash::geometry size = part.geometry();   // bytes, program_unit, erase_unit
(void)co_await part.erase(0, size.erase_unit);  // throws if the part fails
auto wrote = co_await part.program(0, std::move(data)); // the lease comes back
wrote.buffer.clear();
auto got = co_await part.read(0, 256, std::move(wrote.buffer));
```

What is left to the caller:

- to erase before programming, and to program each `program_unit` once between erases;
- which offsets hold what, wear, and what must survive a power cut (`flash`'s README);
- to read back what must be known to be there;
- to set `device_config::program_unit` to 16 for a part that corrects errors over 16
  bytes: the table does not say so (see Known hazards);
- to call `open` again after the part alone lost its power.

Untrusted input: the part's SFDP table, fuzzed by `sfdp_fuzz`.
Footprint gate: `spi-nor_footprint`.

## Files
- `include/vtr/spi_nor/part.hpp`: what the driver knows of a part, and its identity.
- `include/vtr/spi_nor/sfdp.hpp`: the reader of the SFDP table, with no I/O.
- `include/vtr/spi_nor/detail/sfdp_impl.hpp`: its member functions.
- `include/vtr/spi_nor/commands.hpp`: opcodes, status bits, how a range is cut into
  commands, and what a status means.
- `include/vtr/spi_nor/device.hpp`: the driver.
- `include/vtr/spi_nor/detail/device_impl.hpp`: its member functions.
- `include/vtr/spi_nor/testing/model.hpp`: a part as a register model behind
  `spi::sim::controller`.
- `include/vtr/spi_nor/testing/detail/model_impl.hpp`: its member functions.
- `include/vtr/spi_nor/testing/sfdp_image.hpp`: builds the table of a part for a test.

## Ownership, cancellation, allocation
The executor, the SPI device and the buffer source must outlive the driver, and the driver
its operations. A lease is the driver's from the call until the operation completes, and
every completion brings it back.

An operation takes one buffer from `Buffers` when its first turn comes, and keeps it to
its end, also while it waits for its next turn. So the pool's size bounds how many
operations of more than one piece can be in flight. With none left the operation answers
`no_buffer_space`.

A canceled operation that still waits for its turn has changed nothing. One that runs
stops after the page or erase unit under way; its range is then unspecified until it is
erased. `open` looks at its token before it starts and between the reads of the table. An
operation whose task is destroyed may leave the part busy: the next one waits for it.
Nothing is allocated but coroutine frames: one for each operation, and up to two under a
program or an erase.

### Errors
- `open` throws `io_failure` with `not_connected` for a part that does not answer (all
  ones or all zeros) and `timed_out` for one that is busy past `open_limit`;
  `invalid_argument` (`unsupported`) when the table is missing or not usable, which
  `table()` tells apart. After a throw there is no geometry and `open` may be called
  again.
- `open` during another operation waits for the piece on its way (a page, an erase unit),
  up to `open_limit`, and resets nothing. The operation then ends with `state_conflict`
  (`closed`), also when `open` has succeeded by then: a first part of its range is done,
  and which part is not known.
- `read`, `program`, `erase` throw `invalid_argument` for a range that is empty, past the
  end or off the units, or a lease without room (nothing has changed); `state_conflict`
  with `closed` before `open` succeeded and with `read_only` for a program or an erase of
  a protected part; `io_failure` with `timed_out` for a part that is busy past the most
  its table gives, and `io_failure` for a write enable that the part did not take, for
  work it reports as failed, and for a failure of the bus.
- Values: the bytes moved, `canceled`, `no_buffer_space`.
- After a throw the lease is back in its pool and the driver takes the next operation
  (basic guarantee). A program or an erase that had begun leaves its range unspecified.
- The constructor throws `invalid_argument` for a configuration that is not `valid()` or
  buffers smaller than `min_buffer`.

## Limits and frames
- A part of up to 4 GiB. A part larger than 16 MiB needs opcodes for four address bytes or
  a mode for them.
- One data line each way. A read is as long as the buffer, a program at most a page and as
  long as the buffer.
- Buffers of at least `min_buffer` bytes; from `whole_page_buffer` bytes on, a page of 256
  bytes is one command.

**What the copy costs.** `spi::message` takes a command and its data in one lease, and the
data comes in a lease of the caller's, so every page is copied through the driver's
buffer. A page takes 42 us on the bus at 50 MHz, and the copy of 256 bytes is small beside
it; reads are cut into commands of a buffer each, about 2% more time on the bus for
buffers that hold a page. Both go away when `spi::message` can carry the command's bytes
itself.

## Known hazards
- **Parts that correct errors need 16-byte units.** Some parts keep a check code for each
  16 bytes (Infineon S25FS256T). With `program_unit` 1 there, two programs that share a
  unit either switch the correction of that unit off without a word, or the second one
  fails. Set `program_unit` to 16.
- **Success is the part's word.** A part that fails and does not say so, or that clears
  its write enable latch when it refuses a protected range, looks like one that did the
  work. Protection by individual blocks or by a complement bit is not looked for. Read
  back what must be known.
- **One protection bit makes the whole part read-only.** `read_only()` is true, and
  programs and erases throw, although only a part of the array may be protected, or none:
  bit 5 alone only says which end, on parts that use it so, and that is known here of the
  W25Q128JV alone. `protection()` gives the bits, and `device_config::protection_bits`
  says which ones count, for a program that knows its part. The driver never changes
  protection.
- **Four-byte mode stays on.** A part that has no opcodes of its own for four address
  bytes is left in that mode, and a boot ROM that reads it with three then reads the wrong
  place after a reset of the board. When the part alone loses its power it is back at
  three: call `open` again.
- **A part that goes away is not noticed by a read.** It reads as all ones, as erased
  flash does. A program or an erase finds it: the write enable is not taken, or it stays
  busy.
- **`clears_write_latch = false` removes a check.** A program or an erase that the part
  did not execute then passes for done. It is there for a part that never clears the
  latch, such as QEMU's.
- **Do not reset a part that may be busy.** The driver does not at `open`: a reset during
  a program or an erase may corrupt more than its range.

## Not supported
Two and four data lines, double data rate, erase suspend, changing the protection, the
security registers and one-time programmable areas, a chip erase, parts whose erase units
differ over the array (the driver uses the sizes that all of it has), memory-mapped reads,
more than one chip select as one device.

### What it is written from
- Data sheets read: Winbond W25Q128JV, revision I; Infineon's S25FS256T, the supplement
  002-33642.
- Not read: JEDEC JESD216, and the data sheets of Macronix, ISSI and Micron. What the SFDP
  fields mean is what Linux's `drivers/mtd/spi-nor/sfdp.c` takes them to mean, used as a
  reference for behaviour; the reader gave the right part for each of the 12 tables in
  QEMU's `hw/block/m25p80_sfdp.c`.
- The failure flags and their clearing follow Linux's `spansion.c` and `micron-st.c`.

To verify on hardware:
- that the busy bit and the latch clear in the order the driver reads them (it allows for
  the latch being the later one);
- the failure flags of an Infineon and of a Micron part, set by a real failure;
- the way into four-byte mode of a part that has no four-byte opcodes, with and without a
  write enable;
- a part met in the middle of an erase, after a reset of the board alone;
- the time a part takes to answer after it is woken.

## Verification
- `spi_nor_sfdp_test`: 24 cases. The table's reader over tables of real parts and built
  ones, each way to four address bytes, and tables that are absent, cut short,
  contradictory or endless; the commands' bytes and how a range is cut.
- `spi_nor_test`: 28 cases. `flash`'s contract suite on four kinds of part, then what a
  part may do to a driver: a write enable not taken, failures with and without a flag,
  protection with and without a bit, work past its time, a bus that fails at each
  transaction, a destroyed task. Two cases state what the driver cannot see.
- `spi_nor_open_test`: 25 cases. A deaf bus, a busy part, a sleeping part, a part with no
  table, the modes, which bits protect; and the model's own behaviour.
- `spi_nor_reopen_test`: 5 cases. An `open` between any two pieces of a program, an erase
  or a read, one that fails included.
- `rv_spi_nor_sifive_u_qemu` (`platforms/riscv32-virt`) runs it over `hal/sifive` on the
  32 MiB part of QEMU's `sifive_u`, and compares the whole array afterwards.
- `sfdp_fuzz` checks that the reader ends, stays inside the area and gives only a `part`
  that is `valid()`.
- Mutation specs: `tests/mutations.json`. Its first five entries remove what QEMU's part
  would not miss: the write enable for each page, the split at a page's end, the aligned
  erase, the look at the latch and the wait.

## Benchmarks
`spi_nor_bench` measures the driver together with the simulated bus and the model, in
virtual time, so it is the processor's share and no part's speed. With GCC 14.2 on a Ryzen
9 5950X under WSL2, not pinned, at a load of 7.9: 2.5 us to read a page, 3.4 us to program
one, 105 ns to read an SFDP table.
